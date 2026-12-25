#ifndef TOS_STRING_H__
#define TOS_STRING_H__

#include <timeros/types.h>
size_t strlen(const char *str);
int strcmp(const char *lhs, const char *rhs);
void strncat(char *dest, const char *src, int n);
void* memcpy(void *dest, const void *src, size_t count);
void* memset(void *dest, int ch, size_t count);

#endif