#if !defined(__riscv)
/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : syscalls.c
Description : newlib 系统调用重定向。
              - 标准输出/错误：PL011 串口
              - 文件：ARM semihosting，直接读写宿主机文件（用来喂测试矢量）
              - 堆：_sbrk，范围 [end, _heap_end)
History:
***************************************************************************/

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "console.h"
#include "semihost.h"

/* 0/1/2 固定给 stdin/stdout/stderr；3 起映射到 semihosting 句柄，-1 表示空闲 */
#define HOST_FD_BASE        3
#define HOST_FD_COUNT       16

/* 调试文件读写：make CFLAGS_EXTRA=-DSEMIHOST_DEBUG 会打印每次系统调用的返回值 */
#ifdef SEMIHOST_DEBUG
#define SYSCALL_LOG(fmt, ...)        printf("[syscall] " fmt "\r\n", ##__VA_ARGS__)
#else
#define SYSCALL_LOG(fmt, ...)
#endif

/* -nostartfiles 下没有构造函数，表直接放在 .data 里初始化 */
static long s_host_fd[HOST_FD_COUNT] = {
    [0 ... HOST_FD_COUNT - 1] = -1
};
static long s_host_pos[HOST_FD_COUNT];

static int fd_to_slot(int fd)
{
    if ((fd < HOST_FD_BASE) || (fd >= HOST_FD_BASE + HOST_FD_COUNT) || (s_host_fd[fd - HOST_FD_BASE] < 0))
    {
        return -1;
    }
    return fd - HOST_FD_BASE;
}

int _write(int fd, const char *buf, int len)
{
    struct
    {
        long handle;
        const void *buf;
        long len;
    } block;
    int i;
    int slot;
    long left;

    if (fd < HOST_FD_BASE)
    {
        for (i = 0; i < len; i++)
        {
            if (buf[i] == '\n')
            {
                console_putc('\r');
            }
            console_putc(buf[i]);
        }
        return len;
    }

    slot = fd_to_slot(fd);
    if (slot < 0)
    {
        errno = EBADF;
        return -1;
    }
    block.handle = s_host_fd[slot];
    block.buf = buf;
    block.len = len;
    left = semihost_call(SEMIHOST_SYS_WRITE, &block);
    if (left < 0)
    {
        errno = EIO;
        return -1;
    }
    /* 返回值是没写出去的字节数 */
    s_host_pos[slot] += len - left;
    return (int)(len - left);
}

int _read(int fd, char *buf, int len)
{
    struct
    {
        long handle;
        void *buf;
        long len;
    } block;
    int slot;
    long left;

    if (fd < HOST_FD_BASE)
    {
        return 0;
    }

    slot = fd_to_slot(fd);
    if (slot < 0)
    {
        errno = EBADF;
        return -1;
    }
    block.handle = s_host_fd[slot];
    block.buf = buf;
    block.len = len;
    left = semihost_call(SEMIHOST_SYS_READ, &block);
    if (left < 0)
    {
        errno = EIO;
        return -1;
    }
    /* 返回值是没读到的字节数 */
    s_host_pos[slot] += len - left;
    SYSCALL_LOG("_read(%d, %d) = %d", fd, len, (int)(len - left));
    return (int)(len - left);
}

int _open(const char *path, int flags, int mode)
{
    struct
    {
        const char *path;
        long mode;
        long path_len;
    } block;
    /* SYS_OPEN 参数块第 2 个字段是模式索引，不是字符串指针：
     * 0 "r"  1 "rb"  2 "r+"  3 "r+b"  4 "w"  5 "wb"  6 "w+"  7 "w+b"  8 "a"  9 "ab"  10 "a+"  11 "a+b" */
#ifdef SEMIHOST_DEBUG
    static const char mode_idx[12][4] = {"r", "rb", "r+", "r+b", "w", "wb", "w+", "w+b", "a", "ab", "a+", "a+b"};
#endif
    int semi_mode;
    int slot;
    long handle;

    (void)mode;

    /* 一律用二进制模式 */
    switch (flags & 3)
    {
    case O_RDONLY:
        semi_mode = 1;                                      /* rb */
        break;
    case O_WRONLY:
        semi_mode = (flags & O_APPEND) ? 9 : (((flags & O_TRUNC) != 0) ? 5 : 3);
        break;
    default:
        semi_mode = (flags & O_APPEND) ? 11 : (((flags & (O_TRUNC | O_CREAT)) != 0) ? 7 : 3);
        break;
    }

    for (slot = 0; slot < HOST_FD_COUNT; slot++)
    {
        if (s_host_fd[slot] < 0)
        {
            break;
        }
    }
    if (slot >= HOST_FD_COUNT)
    {
        errno = EMFILE;
        return -1;
    }

    block.path = path;
    block.mode = semi_mode;
    block.path_len = (long)strlen(path);
    handle = semihost_call(SEMIHOST_SYS_OPEN, &block);
    SYSCALL_LOG("_open(%s, %s) = %ld", path, mode_idx[semi_mode], handle);
    if (handle < 0)
    {
        errno = ENOENT;
        return -1;
    }
    s_host_fd[slot] = handle;
    s_host_pos[slot] = 0;

    return HOST_FD_BASE + slot;
}

int _close(int fd)
{
    struct
    {
        long handle;
    } block;
    int slot;
    long ret;

    if (fd < HOST_FD_BASE)
    {
        return 0;
    }

    slot = fd_to_slot(fd);
    if (slot < 0)
    {
        errno = EBADF;
        return -1;
    }
    block.handle = s_host_fd[slot];
    s_host_fd[slot] = -1;

    ret = semihost_call(SEMIHOST_SYS_CLOSE, &block);
    SYSCALL_LOG("_close(%d) = %ld", fd, ret);

    return (ret == 0) ? 0 : -1;
}

_off_t _lseek(int fd, _off_t off, int whence)
{
    struct
    {
        long handle;
        long pos;
    } block;
    int slot;
    long pos;

    if (fd < HOST_FD_BASE)
    {
        return 0;
    }

    slot = fd_to_slot(fd);
    if (slot < 0)
    {
        errno = EBADF;
        return -1;
    }
    block.handle = s_host_fd[slot];

    switch (whence)
    {
    case SEEK_SET:
        pos = off;
        break;
    case SEEK_CUR:
        pos = s_host_pos[slot] + off;
        break;
    default:
        block.pos = 0;
        pos = semihost_call(SEMIHOST_SYS_FLEN, &block) + off;
        break;
    }
    if (pos < 0)
    {
        errno = EINVAL;
        return -1;
    }

    block.pos = pos;
    if (semihost_call(SEMIHOST_SYS_SEEK, &block) != 0)
    {
        errno = EIO;
        return -1;
    }
    s_host_pos[slot] = pos;
    SYSCALL_LOG("_lseek(%d, %ld, %d) = %ld", fd, (long)off, whence, pos);

    return pos;
}

int _fstat(int fd, struct stat *st)
{
    struct
    {
        long handle;
    } block;
    int slot;

    memset(st, 0, sizeof(*st));
    st->st_blksize = 1024;

    if (fd < HOST_FD_BASE)
    {
        st->st_mode = S_IFCHR;
        return 0;
    }

    slot = fd_to_slot(fd);
    if (slot < 0)
    {
        errno = EBADF;
        return -1;
    }
    block.handle = s_host_fd[slot];
    st->st_size = semihost_call(SEMIHOST_SYS_FLEN, &block);
    st->st_mode = S_IFREG;
    SYSCALL_LOG("_fstat(%d) size=%ld", fd, (long)st->st_size);

    return 0;
}

int _isatty(int fd)
{
    return (fd < HOST_FD_BASE) ? 1 : 0;
}

/* 堆：链接脚本里 end 到 _heap_end 之间（各模式栈的底下） */
extern char end[];
extern char _heap_end[];

void *_sbrk(ptrdiff_t incr)
{
    static char *s_heap;
    char *prev;
    char *next;

    if (s_heap == NULL)
    {
        s_heap = end;
    }
    prev = s_heap;
    next = (char *)(((uintptr_t)s_heap + (uintptr_t)incr + 7u) & ~(uintptr_t)7u);
    if ((next < end) || (next > _heap_end))
    {
        errno = ENOMEM;
        return (void *)-1;
    }
    s_heap = next;

    return prev;
}

int _kill(int pid, int sig)
{
    (void)pid;
    (void)sig;
    errno = EINVAL;

    return -1;
}

pid_t _getpid(void)
{
    return 1;
}

int _gettimeofday(struct timeval *tv, void *tz)
{
    long ms = semihost_clock_ms();

    (void)tz;
    tv->tv_sec = (time_t)(ms / 1000);
    tv->tv_usec = (suseconds_t)((ms % 1000) * 1000);

    return 0;
}

void _exit(int code)
{
    /* run-qemu.sh 靠这一行取 guest 退出码（32 位 semihosting 的退出码不保证透传） */
    printf("\nEXITCODE=%d\n", code);
    fflush(stdout);
    semihost_exit(code);
}

#endif
