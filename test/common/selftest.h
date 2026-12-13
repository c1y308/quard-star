#ifndef TIMEROS_SELFTEST_H
#define TIMEROS_SELFTEST_H

#include <timeros/os.h>

#ifndef SELFTEST_CASE
#define SELFTEST_CASE 0
#endif

#define CHECK(condition) do { \
    if (!(condition)) { \
        printk("SELFTEST_FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        panic("selftest failed"); \
    } \
} while (0)

static inline Device *test_device(const char *name) { Device *d; CHECK(device_find(name,&d)==0); return d; }
extern void (*test_tick_action)(void);
extern void (*test_idle_action)(void);
extern void (*test_assert_action)(void);
extern unsigned test_irq_count;
extern unsigned test_idle_count;
extern void (*test_fs_chunk_action)(void);
extern int (*test_exec_precommit_action)(void);
extern void (*test_exec_read_action)(void);
extern void (*test_exec_stack_action)(void);
extern void (*test_wait_before_sleep_action)(void);
extern void (*test_reparent_action)(void);
extern int test_alloc_fail_after, test_map_fail_after;
extern unsigned test_alloc_failure_count, test_map_failure_count;
extern void (*test_disk_submit_action)(void);
extern void (*test_disk_boot_wait_action)(void);

typedef struct {
    int active_head;
    bool pending;
    void *data;
    unsigned free_desc, submissions, completions;
} SelftestDiskState;
SelftestDiskState selftest_disk_state(void);
SleepMutex *selftest_fs_mutex(void);
unsigned selftest_fs_open_refs(void);
unsigned selftest_cache_refs(void);
WaitQueue *selftest_disk_queue(void);
SleepMutex *selftest_disk_mutex(void);
void selftest_uart_receive_at(unsigned, u8);
WaitQueue *selftest_uart_queue_at(unsigned);
unsigned selftest_uart_buffered_at(unsigned);
extern const char *test_device_fail_name;
extern void (*test_irq_complete_action)(unsigned);
extern bool test_disk_status_error, test_disk_invalid_id;
bool selftest_irq_enabled(unsigned);
void selftest_irq_drop_handler(unsigned);
#ifdef TIMEROS_DEVICE_SELFTEST
void selftest_device_setup(void);
#endif
void selftest_irq_claim(unsigned);
void selftest_disk_empty_irq(void);
bool selftest_disk_pending(void);
void selftest_uart_receive(unsigned char);
WaitQueue *selftest_uart_queue(void);
unsigned selftest_uart_buffered(void);

void selftest_request_exit(ProcessControlBlock *, int code);
void selftest_boot(void) __attribute__((noreturn));
void selftest_timer_irq(void);
void selftest_before_wfi(void);
TaskControlBlock *selftest_thread(ProcessControlBlock *, int (*)(u64), u64);
TaskControlBlock *selftest_thread_priority(ProcessControlBlock *, int (*)(u64), u64, unsigned);
int selftest_scheduler_consistent(void);
u64 selftest_free_pages(void);
ProcessControlBlock *test_process(void);
void test_reap(ProcessControlBlock *);
void suite_early(void);
int suite_main(u64);

#endif
