#include <timeros/syscall.h>
#include <timeros/fs.h>
#include <timeros/stdio.h>

static volatile unsigned long progress;
static volatile int stop;
static char source[2048], target[2048];

/* No yielding or I/O: returning to the main thread requires user timer
 * preemption. Only the main thread accesses the unsynchronized filesystem. */
static int compute(u64 unused)
{
    (void)unused;
    while (!stop) ++progress;
    return 17;
}

int main(void)
{
    int tid = sys_thread_create(compute, 0);
    if (tid <= 0) goto fail;
    while (!progress) { } /* Main -> compute -> main, both via timer IRQs. */
    for (int round = 0; round < 8; ++round) {
        char input[8];
        if (sys_read(0, input, 0) != 0) goto fail;
        printf("IO_USER_INPUT_READY round=%d\n", round);
        if (sys_read(0, input, sizeof(input)) != 1 || input[0] != 'a' + round) goto fail;
        for (unsigned j = 0; j < sizeof(source); ++j) source[j] = (char)(j + round * 19);
        int fd = sys_open("ioblocking", FS_CREATE | FS_RDWR);
        if (fd < 3 || sys_write(fd, source, sizeof(source)) != sizeof(source) || sys_close(fd) < 0)
            goto fail;
        fd = sys_open("ioblocking", FS_RDONLY);
        if (fd < 3 || sys_read(fd, target, sizeof(target)) != sizeof(target) || sys_close(fd) < 0)
            goto fail;
        for (unsigned j = 0; j < sizeof(source); ++j)
            if (source[j] != target[j]) goto fail;
    }
    stop = 1;
    int code;
    while ((code = sys_waittid(tid)) == -2) sys_yield();
    if (code != 17 || !progress) goto fail;
    printf("IO_USER_PASS rounds=8 timer_progress=%ld\n", progress);
    sys_exit(0);
fail:
    printf("IO_USER_FAIL\n");
    sys_exit(1);
    return 1;
}
