/* SPDX-License-Identifier: BSD-2-Clause
 * quard-star freestanding adaptation; byte conversion follows libfdt_env.h
 * Copyright (C) 2006 David Gibson, IBM Corporation.
 */
#ifndef LIBFDT_ENV_H
#define LIBFDT_ENV_H
#include <timeros/types.h>
#include <limits.h>
typedef int int32_t;
#define INT32_MAX 2147483647
#define FDT_FORCE
#define FDT_BITWISE
typedef uint16_t fdt16_t;
typedef uint32_t fdt32_t;
typedef uint64_t fdt64_t;
static inline uint16_t fdt16_to_cpu(fdt16_t v) { const u8 *b=(const u8 *)&v; return ((u16)b[0]<<8)|b[1]; }
static inline uint32_t fdt32_to_cpu(fdt32_t v) { const u8 *b=(const u8 *)&v; return ((u32)b[0]<<24)|((u32)b[1]<<16)|((u32)b[2]<<8)|b[3]; }
static inline uint64_t fdt64_to_cpu(fdt64_t v) { const u8 *b=(const u8 *)&v; u64 n=0; for(unsigned i=0;i<8;++i)n=(n<<8)|b[i]; return n; }
static inline fdt16_t cpu_to_fdt16(uint16_t v) { return __builtin_bswap16(v); }
static inline fdt32_t cpu_to_fdt32(uint32_t v) { return __builtin_bswap32(v); }
static inline fdt64_t cpu_to_fdt64(uint64_t v) { return __builtin_bswap64(v); }
void *memcpy(void *, const void *, size_t);
size_t strlen(const char *);
size_t strnlen(const char *, size_t);
int memcmp(const void *, const void *, size_t);
void *memchr(const void *, int, size_t);
void *memmove(void *, const void *, size_t);
char *strrchr(const char *, int);
#endif
