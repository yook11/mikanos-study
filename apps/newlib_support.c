#include <errno.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <stdint.h>
#include <signal.h>

#include "syscall.h"

ssize_t write(int fd, const void* buf, size_t count) {
    struct SyscallResult res = SyscallPutString(fd, buf, count);
    if (res.error == 0) {
        return res.value;
    }
    errno = res.error;
    return -1;
}

int close(int fd) {
    errno = EBADF;
    return -1;
}

int fstat(int fd, struct stat* buf) {
    errno = EBADF;
    return -1;
}

// getpid と kill は、異常終了するときの abort() から使われる
// MikanOS にはシグナルがないので、形だけ用意する
pid_t getpid(void) {
    return 0;
}

int kill(pid_t pid, int sig) {
    errno = EPERM;
    return -1;
}

int isatty(int fd) {
    errno = EBADF;
    return -1;
}

off_t lseek(int fd, off_t offset, int whence) {
    errno = EBADF;
    return -1;
}

ssize_t read(int fd, void* buf, size_t count) {
    errno = EBADF;
    return -1;
}

caddr_t sbrk(int incr) {
    errno = ENOMEM;
    return (caddr_t)-1;
}

// exit() が後始末をしたあと、最後に呼ぶ関数
void _exit(int status) {
    SyscallExit(status);
}
