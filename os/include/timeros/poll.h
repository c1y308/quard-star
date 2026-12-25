#ifndef TIMEROS_POLL_H
#define TIMEROS_POLL_H
#include <timeros/types.h>
#include <timeros/list.h>

#define POLLIN   0x01   // 文件可读
#define POLLOUT  0x04   // 文件可写
#define POLLERR  0x08   // 文件发生错误

#define POLLNVAL 0x20   // 文件描述符无效

// 传入的监听信息
struct pollfd {
    int     fd;         // 需要监听的文件描述符
    short   events;     // 希望监听的事件（掩码形式） 
    short   revents;    // 实际发生的事件（掩码形式）
};


typedef struct poll_table PollTable;
typedef struct list_head  PollSource;

void poll_wait(PollSource *, PollTable *);
void poll_notify(PollSource *, unsigned events);
void poll_tick(void);
u64 deadline_after_ms(unsigned ms);
int file_poll(struct pollfd *, unsigned, int);
int syscall_poll(u64, size_t, int);
#endif
