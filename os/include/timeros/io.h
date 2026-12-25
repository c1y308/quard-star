#ifndef TIMEROS_IO_H
#define TIMEROS_IO_H
#include <timeros/fs.h>
#include <timeros/syscall.h>

/* Userspace convenience wrappers. Negative errors are returned directly. */
static inline int open(const char *path, unsigned flags) { return sys_open(path, flags); }
static inline int close(int fd) { return sys_close(fd); }
static inline long read(int fd, void *buf, size_t n) { return sys_read(fd, buf, n); }
static inline long write(int fd, const void *buf, size_t n) { return sys_write(fd, buf, n); }
static inline int poll(struct pollfd *fds, unsigned count, int timeout_ms)
{
    return sys_poll(fds, count, timeout_ms);
}
#endif
