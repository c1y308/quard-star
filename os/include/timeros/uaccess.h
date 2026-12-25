#ifndef TIMEROS_UACCESS_H
#define TIMEROS_UACCESS_H
#include <timeros/types.h>
int access_ok(u64 addr, size_t len, int write);
int copy_to_user(u64 dst, const void *src, size_t len);
int copy_from_user(void *dst, u64 src, size_t len);
int copy_string_from_user(char *dst, u64 src, size_t limit);
#endif
