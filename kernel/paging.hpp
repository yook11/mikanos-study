#pragma once
#include <cstddef>
#include <cstdint>
#include "error.hpp"

const size_t kPageDirectoryCount = 64;

void SetupIdentityPageTable();

void InitializePaging();
void ResetCR3();
Error HandlePageFault(uint64_t error_code, uint64_t causal_addr);

union PageMapEntry {
    uint64_t data;

    struct {
        uint64_t present : 1;
        uint64_t writable : 1;
        uint64_t user : 1;
        uint64_t write_through : 1;
        uint64_t cache_disable : 1;
        uint64_t accessed : 1;
        uint64_t dirty : 1;
        uint64_t huge_page : 1;
        uint64_t global : 1;
        uint64_t : 3;

        uint64_t addr : 40;
        uint64_t : 12;
    } __attribute__((packed)) bits;

    //　コンパイラが１２ビットシフトするのでそれを相殺する
    // 一つ下の階層のテーブルのアドレスを読みだす
    PageMapEntry* Pointer() const {
        return reinterpret_cast<PageMapEntry*>(bits.addr << 12);
    }

    // 一つ下のテーブルのアドレスをセットする
    void SetPointer(PageMapEntry* p) {
        bits.addr = reinterpret_cast<uint64_t>(p) >> 12;
    }
};

union LinearAddress4Level {
    uint64_t value;

    struct {
        uint64_t offset : 12;
        uint64_t page : 9;
        uint64_t dir : 9;
        uint64_t pdp : 9;
        uint64_t pml4 : 9;
        uint64_t : 16;
    } __attribute__((packed)) parts;

    // 仮想アドレスから、指定した階層のデータ（そのテーブルの行番号が格納されてる）を取り出す。
    int Part(int page_map_level) const {
        switch (page_map_level) {
            case 0: return parts.offset;
            case 1: return parts.page;
            case 2: return parts.dir;
            case 3: return parts.pdp;
            case 4: return parts.pml4;
            default: return 0;
        }
    }

    // 仮想アドレスの中の、指定した階層テーブルのエントリ（行番号）を変更する。
    void SetPart(int page_map_level, int value) {
        switch (page_map_level) {
            case 0: parts.offset = value; break;
            case 1: parts.page = value; break;
            case 2: parts.dir = value; break;
            case 3: parts.pdp = value; break;
            case 4: parts.pml4 = value; break;
        }
    }
};

WithError<PageMapEntry*> NewPageMap();
Error SetupPageMaps(LinearAddress4Level addr, size_t num_4kpages, bool writable = true);
Error CleanPageMap(PageMapEntry* page_map, int page_map_level, int start);
Error CleanPageMaps(LinearAddress4Level addr);