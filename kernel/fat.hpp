#pragma once

#include <cstdint>
#include <cstddef>
#include <utility>

#include "error.hpp"
#include "file.hpp"

namespace fat {

struct BPB {
    uint8_t jump_boot[3];
    char oem_name[8];
    uint16_t bytes_per_sector;
    uint8_t sectors_per_cluster;
    uint16_t reserved_sector_count;
    uint8_t num_fats;
    uint16_t root_entry_count;
    uint16_t total_sectors_16;
    uint8_t media;
    uint16_t fat_size_16;
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    uint32_t fat_size_32;
    uint16_t ext_flags;
    uint16_t fs_version;
    uint32_t root_cluster;
    uint16_t fs_info;
    uint16_t backup_boot_sector;
    uint8_t reserved[12];
    uint8_t drive_number;
    uint8_t reserved1;
    uint8_t boot_signature;
    uint32_t volume_id;
    char volume_label[11];
    char fs_type[8];
} __attribute__((packed));

static_assert(sizeof(BPB) == 90);

enum class Attribute : uint8_t {
  kReadOnly  = 0x01,
  kHidden    = 0x02,
  kSystem    = 0x04,
  kVolumeID  = 0x08,
  kDirectory = 0x10,
  kArchive   = 0x20,
  kLongName  = 0x0f,
};

struct DirectoryEntry {
    char name[11];
    Attribute attr;
    uint8_t ntres;
    uint8_t create_time_tenth;
    uint16_t create_time;
    uint16_t create_date;
    uint16_t last_access_date;
    uint16_t first_cluster_high;
    uint16_t write_time;
    uint16_t write_date;
    uint16_t first_cluster_low;
    uint32_t file_size;

    uint32_t FirstCluster() const {
        return first_cluster_low | (static_cast<uint32_t>(first_cluster_high) << 16);
    }
    bool IsEnd() const {
        return name[0] == 0x00;
    }
    bool IsDeleted() const {
        return static_cast<uint8_t>(name[0]) == 0xe5;
    }
    bool IsFree() const {
        return IsEnd() || IsDeleted();
    }
} __attribute__((packed));

static_assert(sizeof(DirectoryEntry) == 32);

// ---- ボリューム全体の情報 ----

// ブートローダから渡されたボリューム（FAT32 のバイト列）の先頭
extern BPB* boot_volume_image;
extern unsigned long bytes_per_cluster;
extern unsigned long max_cluster; // 使えるクラスタ番号の最大値
static constexpr unsigned long kEndOfClusterchain = 0x0ffffff8ul;

void Initialize(void* volume_image);

// ---- クラスタと FAT ----

/** @brief FAT（次のクラスタ番号を記録した表）の先頭を返す */
uint32_t* GetFAT();

bool IsEndOfClusterchain(unsigned long cluster);

/** @brief クラスタ番号 cluster のクラスタが置かれているメモリアドレスを返す */
uintptr_t GetClusterAddr(unsigned long cluster);

/** @brief クラスタ番号 cluster のクラスタを T の配列として読めるポインタを返す */
template <class T>
T* GetSectorByCluster(unsigned long cluster) {
    return reinterpret_cast<T*>(GetClusterAddr(cluster));
}

/** @brief current_cluster の次のクラスタ番号を返す。なければ kEndOfClusterchain */
unsigned long NextCluster(unsigned long current_cluster);

/** @brief チェーンの最後に num_clusters_to_add 個のクラスタを追加し、新しい最後の番号を返す */
unsigned long ExtendCluster(unsigned long last_cluster, size_t num_clusters_to_add);

// ---- ファイル名（8.3 形式） ----

/** @brief 8.3 形式の名前を、空白を取り除いた名前（base）と拡張子（ext）に分ける
 *
 * base は 9 バイト以上、ext は 4 バイト以上の配列を渡す。
 */
void ReadName(const DirectoryEntry& entry, char* base, char* ext);

/** @brief エントリの名前を "base.ext" の形で dest に書く。dest は 13 バイト以上の配列を渡す */
void FormatName(const DirectoryEntry& entry, char* dest);

/** @brief エントリの名前が name と同じかどうかを返す */
bool NameIsEqual(const DirectoryEntry& entry, const char* name);

/** @brief name を 8.3 形式に変えて、エントリの名前として書き込む */
void SetFileName(DirectoryEntry& entry, const char* name);

// ---- ファイルの検索、作成、読み込み ----

/** @brief path の先頭の 1 要素を path_elem に書き、残りのパスと、直後に / があったかを返す */
std::pair<const char*, bool> NextPathElement(const char* path, char* path_elem);

/** @brief path のエントリ（なければ nullptr）と、名前の直後に / があったかを返す */
std::pair<DirectoryEntry*, bool> FindFile(const char* path, unsigned long directory_cluster = 0);

/** @brief dir_cluster のディレクトリから空きエントリを探す。なければクラスタを追加する */
DirectoryEntry* AllocateEntry(unsigned long dir_cluster);

/** @brief path に空のファイルを作り、そのエントリを返す */
WithError<DirectoryEntry*> CreateFile(const char* path);

/** @brief ファイルの中身を最大 len バイト buf に読み込み、読んだバイト数を返す */
size_t LoadFile(void* buf, size_t len, const DirectoryEntry& entry);

// ---- 開いているファイル ----

class FileDescriptor : public ::FileDescriptor{
    public:
        explicit FileDescriptor(DirectoryEntry& fat_entry);
        size_t Read(void* buf, size_t len) override;
        size_t Write(const void* buf, size_t len) override;
        void SeekToEnd();
        size_t Load(void* buf, size_t len, size_t offset) override;
        size_t Size() const override { return fat_entry_.file_size; };

    private:
        DirectoryEntry& fat_entry_; // このファイルディスクプリタが指すファイルへの参照
        size_t rd_off_ = 0; // ファイルの先頭からの読み込みオフセット
        unsigned long rd_cluster_ = 0; // rd_off_が指す位置に対応するクラスタ番号
        size_t rd_cluster_off_ = 0; // クラスタ先頭からのオフセット
        size_t wr_off_ = 0;
        unsigned long wr_cluster_ = 0;
        size_t wr_cluster_off_ = 0;
};

} // namespace fat
