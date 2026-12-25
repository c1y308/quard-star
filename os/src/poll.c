#include <timeros/os.h>

// 事件订阅 + 等待队列 + 超时管理

// 	单个文件描述符的监听节点（链表式挂在设备上，由驱动操作）
typedef struct {
    struct list_head link;  // 将当前监听节点挂入设备的订阅节点

    WaitQueue *wait;        // 指向等待队列

    OpenFile  *file;        // 被监听的文件对象（找到文件操作函数表）
    unsigned events;        // 允许监听的事件
} PollEntry;


// 一次 poll 调用的完整上下文
struct poll_table {
    // 等待队列
    WaitQueue        wait;

    // 定时器
    struct list_head timer;
    u64              deadline;

    // 监听节点
    PollEntry       *current;
    PollEntry        entries[MAX_FD];
};

static struct list_head timers = { &timers, &timers };


void poll_wait(PollSource *source, PollTable *table)
{
    if (!table) return;
    PollEntry *entry = table->current;
    if (entry->events && !list_linked(&entry->link))
        list_add_tail(&entry->link, source);
}

// 设备事件是否唤醒线程
void poll_notify(PollSource *source, unsigned events)
{
    assert(!intr_get());

    // 遍历设备的单项链表
    for (struct list_head *e = source->next; e != source; e = e->next) {
        PollEntry *entry = list_entry(e, PollEntry, link);
        if (events & (entry->events | POLLERR))
            wake_one(entry->wait);
    }
}


void poll_tick(void)
{
    if (list_empty(&timers)) return;
    u64 now = r_mtime();
    struct list_head *e = timers.next;
    while (e != &timers) {
        PollTable *table = list_entry(e, PollTable, timer);
        e = e->next;
        if (now >= table->deadline) {
            list_del_init(&table->timer);
            wake_one(&table->wait);
        }
    }
}


int file_poll(struct pollfd *fds, unsigned count, int ms)
{
    if (count > MAX_FD) return -1;

    //申请 PollTable，按照 MAX_FD 分配
    PollTable *table = kzalloc(sizeof(*table));
    if (!table) return -1;

    // 初始化等待队列
    init_wait_queue(&table->wait);
    // 注册超时定时器
    list_init(&table->timer);

    // 初始化每个 PollEntry
    for (unsigned i = 0; i < count; ++i) {
        PollEntry *entry = &table->entries[i];  // 监听节点
        list_init(&entry->link);

        entry->wait = &table->wait;             // 等待队列

        entry->file = fd_get(proc_current(), fds[i].fd);    // 关联当前进程对应的文件对象
        if (!entry->file) continue;

        // 将用户输入的 events 转换为内核实际监听的 entry->events
        unsigned mode = entry->file->flags & O_ACCMODE;
        entry->events = fds[i].events & ((mode != O_RDONLY ? POLLOUT : 0) |
                                         (mode != O_WRONLY ? POLLIN  : 0));
    }

    // 注册超时管理
    reg_t sie = irq_save(); // 保存当前中断状态并关闭中断（避免丢失唤醒）

    if (ms > 0) {
        table->deadline = deadline_after_ms(ms);
        list_add_tail(&table->timer, &timers);
    }

    // 遍历文件并检查事件
    int ready;
    for (;;) {
        ready = 0;
        
        for (unsigned i = 0; i < count; ++i) {
            PollEntry *entry = &table->entries[i];
            OpenFile *file   = entry->file;

            table->current = entry;

            if (fds[i].fd < 0)              // 忽略
                fds[i].revents = 0;
            else if (!file)                 // 文件描述符无效
                fds[i].revents = POLLNVAL; 
            else if (!file->fops->poll)     // 文件没有实现 poll 回调
                fds[i].revents = POLLERR;
            else                            // 调用 poll 回调
                fds[i].revents = file->fops->poll(file, ms ? table : NULL) & (entry->events | POLLERR);

            if (fds[i].revents) ++ready;
        }

        if (ready || !ms || (ms > 0 && r_mtime() >= table->deadline))
            break;
        if (sleep_on_interruptible(&table->wait) < 0) {
            ready = -1;
            break;
        }
    }

    // 释放内存
    list_del_init(&table->timer);
    for (unsigned i = 0; i < count; ++i)
        list_del_init(&table->entries[i].link);

    irq_restore(sie);   // 恢复中断

    for (unsigned i = 0; i < count; ++i){
        if (table->entries[i].file)
            file_put(table->entries[i].file);
    }

    kzfree(table);
    return ready;
}

// 公开接口函数
int syscall_poll(u64 user, size_t count, int ms)
{
    // 复制用户态的 pollfd 数组数据到内核态
    struct pollfd fds[MAX_FD];
    if (count > MAX_FD) return -1;

    size_t bytes = count * sizeof(*fds);
    if (bytes && (access_ok(user, bytes, 1) || copy_from_user(fds, user, bytes))) 
        return -1;

    // 调用 file_poll 执行监听
    int ready = file_poll(fds, count, ms);

    if (ready >= 0 && copy_to_user(user, fds, bytes)) return -1;

    return ready;
}
