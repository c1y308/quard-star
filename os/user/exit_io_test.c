#include <timeros/syscall.h>
#include <timeros/stdio.h>

static volatile unsigned long progress;
static volatile int reader_started;

static int compute(u64 unused)
{
    (void)unused;
    for (;;) ++progress; /* Must exit through the user interrupt return path. */
    return 1;
}

static int reader(u64 unused)
{
    (void)unused;
    char byte;
    reader_started = 1;
    sys_read(0, &byte, 1); /* Host intentionally sends no input. */
    printf("EXIT_IO_FAIL reader returned to user\n");
    return 1;
}

int main(void)
{
    if (sys_thread_create(compute, 0) <= 0 || sys_thread_create(reader, 0) <= 0) {
        printf("EXIT_IO_FAIL create\n");
        sys_exit(1);
    }
    while (!reader_started || !progress) { }
    printf("EXIT_IO_REQUEST\n");
    sys_exit(55);
    return 1;
}
