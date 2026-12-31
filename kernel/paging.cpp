#include "paging.hpp"

#include <cstdint>
#include <array>
#include <cstring>
#include "memory_manager.hpp"
#include "asmfunc.h"
#include "task.hpp"

namespace {
    const uint64_t kPageSize4K = 4096;
    const uint64_t kPageSize2M = 512 * kPageSize4K;
    const uint64_t kPageSize1G = 512 * kPageSize2M;

    alignas(kPageSize4K) std::array<uint64_t, 512> pml4_table;
    alignas(kPageSize4K) std::array<uint64_t, 512> pdp_table;
    alignas(kPageSize4K) 
        std::array<std::array<uint64_t, 512>, kPageDirectoryCount> page_directory;
}

void SetupIdentityPageTable() {
    pml4_table[0] = reinterpret_cast<uint64_t>(&pdp_table[0]) | 0x003;
    for (int i_pdpt = 0; i_pdpt < page_directory.size(); ++i_pdpt) {
        pdp_table[i_pdpt] = reinterpret_cast<uint64_t>(&page_directory[i_pdpt]) | 0x003;
        for (int i_pd = 0; i_pd < 512; ++i_pd) {
            page_directory[i_pdpt][i_pd] = i_pdpt * kPageSize1G + i_pd * kPageSize2M | 0x083;
        }
    }
    SetCR3(reinterpret_cast<uint64_t>(&pml4_table[0]));
}

void InitializePaging() {
    SetupIdentityPageTable();
}

void ResetCR3() {
    SetCR3(reinterpret_cast<uint64_t>(&pml4_table[0]));
}

WithError<PageMapEntry*> NewPageMap() {
    auto frame = memory_manager->Allocate(1);
    if (frame.error) {
        return { nullptr, frame.error };
    }

    // 物理メモリを4KiB割り当ててその先頭アドレスを返す
    // 前のデータが残っていることがあるのですべてのビットを０にする
    auto e = reinterpret_cast<PageMapEntry*>(frame.value.Frame());
    memset(e, 0, sizeof(uint64_t) * 512);
    return { e, MAKE_ERROR(Error::kSuccess) };
}

WithError<PageMapEntry*> SetNewPageMapIfNotPresent(PageMapEntry& entry) {
    // entryの指す先(下の階層のテーブル)のメモリアドレスを返す。まだない場合は作成する
    // ページテーブル（レベル 1）の行では、テーブルではなくデータ用の 4KiB ページになる。
    if (entry.bits.present) {
        return { entry.Pointer(), MAKE_ERROR(Error::kSuccess) };
    }

    // 今回のentryの範囲にまだテーブルが作られていなかったので作成する
    auto [ child_map, err ] = NewPageMap();
    if (err) {
        return { nullptr, err };
    }
    // 、このメモリ範囲にデータがあることを示すフラグを立てる
    entry.SetPointer(child_map);
    entry.bits.present = 1;

    return { child_map, MAKE_ERROR(Error::kSuccess) };
}

WithError<size_t> SetupPageMap(
        PageMapEntry* page_map, int page_map_level, LinearAddress4Level addr, size_t num_4kpages) {
    while (num_4kpages > 0) {
        // 仮想アドレスから今の階層テーブルで使用するエントリ行番号を取り出す
        const auto entry_index = addr.Part(page_map_level);
        // 指定したページマップから次のエントリを取り出す。
        auto [ child_map, err ] = SetNewPageMapIfNotPresent(page_map[entry_index]);
        if (err) {
            return { num_4kpages, err };
        }
        
        // このメモリに書き込んでよいことを示すフラグを立てる
        page_map[entry_index].bits.writable = 1;
        // アプリの領域がOSの領域を読み書きできないようにする
        page_map[entry_index].bits.user = 1;

        // 一番下のPTにたどり着いたとき、物理アドレスを割り当てることができる
        if (page_map_level == 1) {
            --num_4kpages;
        // PTでないときは
        } else {
            auto [ num_remain_pages, err ] =
                SetupPageMap(child_map, page_map_level - 1, addr, num_4kpages);
            if (err) {
                return { num_4kpages, err };
            }
            num_4kpages = num_remain_pages;
        }
        
        // 指定したページマップのエントリを使い切ったとき処理を抜ける
        if (entry_index == 511) {
            break;
        }

        // 1ページ分処理が終わったので、次のページを指す仮想アドレスに書き換えて処理を進める
        addr.SetPart(page_map_level, entry_index + 1);
        for (int level = page_map_level - 1; level >= 1; --level) {
            addr.SetPart(level, 0);
        }
    }

    return { num_4kpages, MAKE_ERROR(Error::kSuccess) };
}

Error SetupPageMaps(LinearAddress4Level addr, size_t num_4kpages) {
    auto pml4_table = reinterpret_cast<PageMapEntry*>(GetCR3());
    return SetupPageMap(pml4_table, 4, addr, num_4kpages).error;
}

const FileMapping* FindFileMapping(const std::vector<FileMapping>& fmaps, uint64_t causal_vaddr) {
    for (const FileMapping& m : fmaps) {
        if (m.vaddr_begin <= causal_vaddr && causal_vaddr < m.vaddr_end) {
            return &m;
        }
    }
    return nullptr;
}

Error PreparePageCache(FileDescriptor& fd, const FileMapping& m, uint64_t causal_vaddr) {
    // ページフォルトが起きたページの先頭の仮想アドレス
    LinearAddress4Level page_vaddr{causal_vaddr};
    page_vaddr.parts.offset = 0;
    if (auto err = SetupPageMaps(page_vaddr, 1)) {
        return err;
    }

    const long file_offset = page_vaddr.value - m.vaddr_begin;
    void* page_cache = reinterpret_cast<void*>(page_vaddr.value);
    fd.Load(page_cache, 4096, file_offset);
    return MAKE_ERROR(Error::kSuccess);
}

Error HandlePageFault(uint64_t error_code, uint64_t causal_addr) {
    auto& task = task_manager->CurrentTask();
    if (error_code & 1) { // P=1 かつページレベルの権限違反により例外が起きた
        return MAKE_ERROR(Error::kAlreadyAllocated);
    }
    if (task.DPagingBegin() <= causal_addr && causal_addr < task.DPagingEnd()) {
        return SetupPageMaps(LinearAddress4Level{causal_addr}, 1);
    }
    if (auto m = FindFileMapping(task.FileMaps(), causal_addr)) {
        return PreparePageCache(*task.Files()[m->fd], *m, causal_addr);
    }
    return MAKE_ERROR(Error::kIndexOutOfRange);
}
