#include <cstdio>
#include <cstdlib>

#include "../syscall.h"

// ファイルの中に、指定した文字が何個あるかを数える
//   dpage <ファイル名> <文字コード>
// ファイルサイズを先に調べず、4KiB 読むごとにページを 1 つずつ増やしていく
extern "C" void main(int argc, char** argv) {
    const char* filename = "/memmap";
    int ch = '\n';
    if (argc >= 3) {
        filename = argv[1];
        ch = atoi(argv[2]);
    }

    FILE* fp = fopen(filename, "r");
    if (fp == nullptr) {
        printf("failed to open %s\n", filename);
        exit(1);
    }

    // ここではアドレスの範囲が予約されるだけで、物理メモリはまだ割り当てられない
    SyscallResult res = SyscallDemandPages(1, 0);
    if (res.error != 0) {
        printf("demand paging error: %d\n", res.error);
        exit(1);
    }
    char* buf = reinterpret_cast<char*>(res.value);
    char* buf0 = buf;

    size_t total = 0;
    size_t n;
    // buf に初めて書き込んだときにページフォルトが起き、物理メモリが割り当てられる
    while ((n = fread(buf, 1, 4096, fp)) == 4096) {
        total += n;
        if (res = SyscallDemandPages(1, 0); res.error != 0) {
            printf("demand paging error: %d\n", res.error);
            exit(1);
        }
        buf += 4096;
    }
    total += n;
    printf("size of %s = %lu bytes\n", filename, total);

    size_t num = 0;
    for (size_t i = 0; i < total; ++i) {
        if (buf0[i] == ch) {
            ++num;
        }
    }
    printf("the number of '%c' (0x%02x) = %lu\n", ch, ch, num);
    exit(0);
}
