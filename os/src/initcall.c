#include <timeros/platform.h>

extern InitCall __driver_init_start[], __driver_init_end[];
extern InitCall __probe_init_start[], __probe_init_end[];

static int run(InitCall *first, InitCall *end);

/* 启动时先注册驱动，再执行设备探测。 */
int initcall_run_drivers(void)
{
    return run(__driver_init_start, __driver_init_end);
}

int initcall_run_probes(void)
{
    return run(__probe_init_start, __probe_init_end);
}

static int run(InitCall *first, InitCall *end)
{
    for (; first < end; ++first) {
        int error = (*first)();
        if (error) return error;
    }
    return 0;
}
