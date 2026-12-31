#include "fat.hpp"
#include "error.hpp"

#include <cstring>
#include <cctype>
#include <algorithm>

namespace fat {

BPB* boot_volume_image;
unsigned long bytes_per_cluster;
unsigned long max_cluster;

void Initialize(void* volume_image) {
    boot_volume_image = reinterpret_cast<BPB*>(volume_image);
    bytes_per_cluster =
        static_cast<unsigned long>(boot_volume_image->bytes_per_sector) *
        boot_volume_image->sectors_per_cluster;
    
    const unsigned long loaded_sector = 
        16ul * 1024 * 1024 / boot_volume_image->bytes_per_sector;

    const unsigned long total_sectors = 
        std::min<unsigned long>(boot_volume_image->total_sectors_32, loaded_sector);

    const unsigned long data_start =
        boot_volume_image->reserved_sector_count +
        boot_volume_image->num_fats * boot_volume_image->fat_size_32;
    
    const unsigned long num_clusters =
        (total_sectors - data_start) / boot_volume_image->sectors_per_cluster;
    
    max_cluster = num_clusters + 1;
}

uintptr_t GetClusterAddr(unsigned long cluster) {
    unsigned long sector_num =
        boot_volume_image->reserved_sector_count + 
        boot_volume_image->num_fats * boot_volume_image->fat_size_32 +
        (cluster - 2) * boot_volume_image->sectors_per_cluster;
    uintptr_t offset = sector_num * boot_volume_image->bytes_per_sector;
    return reinterpret_cast<uintptr_t>(boot_volume_image) + offset;
}

void ReadName(const DirectoryEntry& entry, char* base, char* ext) {
    memcpy(base, &entry.name[0], 8);
    base[8] = 0;
    for (int i = 7; i >= 0 && base[i] == 0x20; --i) {
        base[i] = 0;
    }
    memcpy(ext, &entry.name[8], 3);
    ext[3] = 0;
    for (int i = 2; i >= 0 && ext[i] == 0x20; --i) {
        ext[i] = 0;
    }
}

uint32_t* GetFAT() {
    uintptr_t fat_offset =
        boot_volume_image->reserved_sector_count * boot_volume_image->bytes_per_sector;
    
    return reinterpret_cast<uint32_t*>(
        reinterpret_cast<uintptr_t>(boot_volume_image) + fat_offset
    );
}

bool IsEndOfClusterchain(unsigned long cluster) {
    return cluster >= 0x0ffffff8ul; 
}

unsigned long NextCluster(unsigned long current_cluster) {
    uint32_t next = GetFAT()[current_cluster];
    // このクラスタでデータが終わっているか確認
    if (next >= 0x0ffffff8ul) {
        return kEndOfClusterchain;
    }
    return next;
}

bool NameIsEqual(const DirectoryEntry& entry, const char* name) {
    // 8+3形式の文字列
    unsigned char name83[11];
    memset(name83, 0x20, sizeof(name83));

    int i = 0;
    int i83 = 0;
    for(; name[i] != 0 && i83 < sizeof(name83); ++i, ++i83) {
        if (name[i] == '.') {
            i83 = 7;
            continue;
        }
        name83[i83] = toupper(name[i]);
    }

    // 最後に8+3形式の文字列とディレクトリエントリの文字列が等しいか比較する
    return memcmp(entry.name, name83, sizeof(name83)) == 0;
}

void FormatName(const DirectoryEntry& entry, char* dest) {
    char base[9], ext[4];
    ReadName(entry, base, ext);
    strcpy(dest, base);

    if (ext[0] != '\0') {
        strcat(dest, ".");
        strcat(dest, ext);  
    }
}

std::pair<const char*, bool>
NextPathElement(const char* path, char* path_elem) {
    const char* next_slash = strchr(path, '/');
    if (next_slash == nullptr) {
        if (strlen(path) > 12) {
            path_elem[0] = '\0';
        } else {
            strcpy(path_elem, path);
        }
        return { nullptr, false };
    }

    // /より後ろの要素を除いて処理する
    const auto elem_len = next_slash - path;
    if (elem_len > 12) {
        path_elem[0] = '\0';
    } else {
        strncpy(path_elem, path, elem_len);
        path_elem[elem_len] = '\0';
    }
    return { &next_slash[1], true };
}

std::pair<DirectoryEntry*, bool>
FindFile(const char* path, unsigned long directory_cluster) {
    if (path[0] == '/') {
        directory_cluster = boot_volume_image->root_cluster;
        ++path;
    } else if (directory_cluster == 0) {
        directory_cluster = boot_volume_image->root_cluster;
    }

    char path_elem[128];
    const auto [ next_path, post_slash ] = NextPathElement(path, path_elem);
    const bool path_last = next_path == nullptr || next_path[0] == '\0';

    while (directory_cluster != kEndOfClusterchain) {
        auto dir = GetSectorByCluster<DirectoryEntry>(directory_cluster);
        for (int i = 0; i < bytes_per_cluster / sizeof(DirectoryEntry); ++i) {
            if (dir[i].name[0] == 0x00) {
                goto not_found;
            } else if (!NameIsEqual(dir[i], path_elem)) {
                continue;
            }

            if (dir[i].attr == Attribute::kDirectory && !path_last) {
                return FindFile(next_path, dir[i].FirstCluster());
            } else {
                // dir[i] がディレクトリではないか、パスの末尾に来てしまったので探索をやめる
                return { &dir[i], post_slash };
            }
        }
        directory_cluster = NextCluster(directory_cluster);
    }

not_found:
    return { nullptr, post_slash };
}

size_t LoadFile(void* buf, size_t len, const DirectoryEntry& entry) {
    auto is_valid_cluster = [](uint32_t c) {
        return c != 0 && c != fat::kEndOfClusterchain;
    };
    auto cluster = entry.FirstCluster();

    const auto buf_uint8 = reinterpret_cast<uint8_t*>(buf);
    const auto buf_end = buf_uint8 + len;
    auto p = buf_uint8;

    while (is_valid_cluster(cluster)) {
        if (bytes_per_cluster >= buf_end - p) {
            memcpy(p, GetSectorByCluster<uint8_t>(cluster), buf_end - p);
            return len;
        }
        memcpy(p, GetSectorByCluster<uint8_t>(cluster), bytes_per_cluster);
        p += bytes_per_cluster;
        cluster = NextCluster(cluster);
    }
    
    return p - buf_uint8;
}


FileDescriptor::FileDescriptor(DirectoryEntry& fat_entry)
    : fat_entry_{fat_entry} {}

size_t FileDescriptor::Read(void* buf, size_t requested_bytes) {
    // クラスタ０は先頭をクラスタを指している
    if (rd_cluster_ == 0) {
        rd_cluster_ = fat_entry_.FirstCluster();
    }
    uint8_t* buf8 = reinterpret_cast<uint8_t*>(buf);
    const size_t remaining_bytes = fat_entry_.file_size - rd_off_;
    const size_t bytes_to_read = std::min(requested_bytes, remaining_bytes);

    size_t total = 0;
    while (total < bytes_to_read) {
        uint8_t* cluster_data = GetSectorByCluster<uint8_t>(rd_cluster_);
        size_t chunk_size = std::min(bytes_to_read - total, bytes_per_cluster - rd_cluster_off_);
        memcpy(&buf8[total], &cluster_data[rd_cluster_off_], chunk_size);
        total += chunk_size;

        rd_cluster_off_ += chunk_size;
        // クラスタを最後まで読み終わったら次のクラスタに進み、先頭から読めるようにする
        if (rd_cluster_off_ == bytes_per_cluster) {
            rd_cluster_ = NextCluster(rd_cluster_);
            rd_cluster_off_ = 0;
        }
    }

    rd_off_ += total;
    return total;
}

unsigned long AllocateClusterChain(size_t n) {
    uint32_t* fat = GetFAT();
    unsigned long first_cluster;
    for (first_cluster = 2; ; ++first_cluster) {
        if (fat[first_cluster] == 0) {
            fat[first_cluster] = kEndOfClusterchain;
            break;
        }
    }

    if (n > 1) {
        ExtendCluster(first_cluster, n - 1) ;
    }
    return first_cluster;
}

size_t FileDescriptor::Write(const void* buf, size_t len) {
    auto num_cluster = [](size_t bytes) {
        return (bytes + bytes_per_cluster - 1) / bytes_per_cluster;
    };

    // 書き込み先のクラスタを決める
    // すでに書き込まれているとき != 0の時は先頭を書き込み先に設定する
    // まだ一度も書き込まれていないとき(else)新しくクラスタを確保してエントリに記録する
    if (wr_cluster_ == 0) {
        if (fat_entry_.FirstCluster() != 0) {
            wr_cluster_ = fat_entry_.FirstCluster();
        } else {
            wr_cluster_ = AllocateClusterChain(num_cluster(len));
            fat_entry_.first_cluster_low = wr_cluster_ & 0xffff;
            fat_entry_.first_cluster_high = (wr_cluster_ >> 16) & 0xffff;
        }
    }

    const uint8_t* buf8 = reinterpret_cast<const uint8_t*>(buf);

    size_t total = 0;
    while (total < len) {
        // クラスタを最後まで書き込んだとき
        if (wr_cluster_off_ == bytes_per_cluster) {
            const auto next_cluster = NextCluster(wr_cluster_);
            // クラスタが足りないとき今回必要な容量を確保する
            if (next_cluster == kEndOfClusterchain) {
                wr_cluster_ = ExtendCluster(wr_cluster_, num_cluster(len - total));
            } else {
                wr_cluster_ = next_cluster;
            }
            // 新しいクラスタのオフセットが先頭になるように
            wr_cluster_off_ = 0;
        }

        uint8_t* sec = GetSectorByCluster<uint8_t>(wr_cluster_);
        size_t n = std::min(len - total, bytes_per_cluster - wr_cluster_off_);
        memcpy(&sec[wr_cluster_off_], &buf8[total], n);
        total += n;

        wr_cluster_off_ += n;
    }

    wr_off_ += total;
    fat_entry_.file_size = wr_off_;
    return total;
}

void FileDescriptor::SeekToEnd() {
    if (fat_entry_.FirstCluster() == 0) {
        return;
    }
    wr_off_ = fat_entry_.file_size;
    wr_cluster_ = fat_entry_.FirstCluster();

    size_t remaining = fat_entry_.file_size;
    while (remaining > bytes_per_cluster) {
        wr_cluster_ = NextCluster(wr_cluster_);
        remaining -= bytes_per_cluster;
    }

    wr_cluster_off_ = remaining;
}

size_t FileDescriptor::Load(void* buf, size_t len, size_t offset) {
    FileDescriptor fd{fat_entry_};
    fd.rd_off_ = offset;

    unsigned long cluster = fat_entry_.FirstCluster();
    while (offset >= bytes_per_cluster) {
        offset -= bytes_per_cluster;
        cluster = NextCluster(cluster);
    }

    fd.rd_cluster_ = cluster;
    fd.rd_cluster_off_ = offset;
    return fd.Read(buf, len);
}

void SetFileName(DirectoryEntry& entry, const char* name) {
    const char* dot_pos = strrchr(name, '.');
    // ファイル名の１１バイトを空白で埋める
    memset(entry.name, ' ', 8 + 3);
    if (dot_pos) {
        for (int i = 0; i < 8 && i < dot_pos - name; i++) {
            entry.name[i] = toupper(name[i]);
        }
        for (int i = 0; i < 3 && dot_pos[i + 1]; ++i) {
            entry.name[8 + i] = toupper(dot_pos[i + 1]);
        }
    } else {
        for (int i = 0; i < 8 && name[i]; i++) {
            entry.name[i] = toupper(name[i]);
        }
    }
}

unsigned long ExtendCluster(unsigned long last_cluster, size_t num_clusters_to_add) {
    uint32_t* fat = GetFAT();
    // 引数が最後のクラスタでない場合も最後のクラスタを指すようにする
    while (!IsEndOfClusterchain(fat[last_cluster])) {
        last_cluster = fat[last_cluster];
    }

    size_t num_allocated = 0;
    auto current = last_cluster;

    for (unsigned long candidate = 2; 
         candidate <= max_cluster && num_allocated < num_clusters_to_add; 
         candidate++) {
        if (fat[candidate] != 0) {
            continue;
        }
        fat[current] = candidate;
        current = candidate;
        ++num_allocated;
    }
    fat[current] = kEndOfClusterchain;
    return current;
}

DirectoryEntry* AllocateEntry(unsigned long dir_cluster) {
    while (true) {
        auto dir = GetSectorByCluster<DirectoryEntry>(dir_cluster);
        const size_t entries_per_cluster = bytes_per_cluster / sizeof(DirectoryEntry);

        for (int i = 0; i < entries_per_cluster; ++i) {
            if (dir[i].IsFree()) {
                return &dir[i];
            }
        }
        auto next = NextCluster(dir_cluster);
        if (next == kEndOfClusterchain) {
            break;
        }
        dir_cluster = next;
    }

    dir_cluster = ExtendCluster(dir_cluster, 1);
    auto dir = GetSectorByCluster<DirectoryEntry>(dir_cluster);
    memset(dir, 0, bytes_per_cluster);
    return &dir[0];
}

WithError<DirectoryEntry*> CreateFile(const char* path) {
    auto parent_dir_cluster = fat::boot_volume_image->root_cluster;
    const char* filename = path;

    if (const char* slash_pos = strrchr(path, '/')) {
        filename = &slash_pos[1];
        if (slash_pos[1] == '\0') {
            return { nullptr, MAKE_ERROR(Error::kIsDirectory)};
        }

        // pathから親のディレクトリ部分を切り出して文字列にする
        char parent_dir_name[slash_pos - path + 1];
        strncpy(parent_dir_name, path, slash_pos - path);
        parent_dir_name[slash_pos - path] = '\0';

        if (parent_dir_name[0] != '\0') {
            auto [ parent_dir, post_slash2 ] = fat::FindFile(parent_dir_name);
            if (parent_dir == nullptr || parent_dir->attr != fat::Attribute::kDirectory) {
                return { nullptr, MAKE_ERROR(Error::kNoSuchEntry) };
            }
            parent_dir_cluster = parent_dir->FirstCluster();
        }
    }

    auto dir = fat::AllocateEntry(parent_dir_cluster);
    if (dir == nullptr) {
        return { nullptr, MAKE_ERROR(Error::kNoEnoughMemory) };
    }
    fat::SetFileName(*dir, filename);
    dir->file_size = 0;
    return { dir, MAKE_ERROR(Error::kSuccess) };
}


} // namespace fat

