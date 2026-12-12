#include <timeros/string.h>
//计算字符串的长度 
size_t strlen(const char *str)
{
    char *ptr = (char *)str;
    while (*ptr != EOS)
    {
        ptr++;
    }
    return ptr - str;
}

//把 lhs 所指向的字符串和 rhs 所指向的字符串进行比较
int strcmp(const char *lhs, const char *rhs)
{
    while (*lhs == *rhs && *lhs != EOS && *rhs != EOS)
    {
        lhs++;
        rhs++;
    }
    return *lhs < *rhs ? -1 : *lhs > *rhs;
}

//将 src 的前 n 个字符拼接到 dest 末尾, 并以 '\0' 结尾
void strncat(char *dest, const char *src, int n)
{
    while (*dest)
    {
        dest++;
    }
    while (n > 0 && *src)
    {
        *dest++ = *src++;
        n--;
    }
    *dest = '\0';
}

// 从存储区 src 复制 n 个字节到存储区 dest。
void* memcpy(void *dest, const void *src, size_t count)
{
    char *ptr = dest;
    while (count--)
    {
        *ptr++ = *((char *)(src++));
    }
    return dest;
}


//复制字符 ch（一个无符号字符）到参数 dest 所指向的字符串的前 n 个字符。
void* memset(void *dest, int ch, size_t count)
{
    char *ptr = dest;
    while (count--)
    {
        *ptr++ = ch;
    }
    return dest;
}
/* Freestanding read-only libfdt support. */
size_t strnlen(const char *s, size_t n) { size_t i=0; while(i<n && s[i]) ++i; return i; }
int memcmp(const void *a, const void *b, size_t n) { const unsigned char *x=a,*y=b; for(size_t i=0;i<n;++i) if(x[i]!=y[i]) return x[i]<y[i]?-1:1; return 0; }
void *memchr(const void *s,int c,size_t n) { const unsigned char *p=s; for(size_t i=0;i<n;++i) if(p[i]==(unsigned char)c) return (void *)(p+i); return 0; }
void *memmove(void *d,const void *s,size_t n) { unsigned char *to=d; const unsigned char *from=s; if((uintptr_t)to<(uintptr_t)from) { for(size_t i=0;i<n;++i) to[i]=from[i]; } else { while(n) { --n; to[n]=from[n]; } } return d; }
char *strrchr(const char *s,int c) { const char *last=0; do { if(*s==(char)c) last=s; } while(*s++); return (char *)last; }
