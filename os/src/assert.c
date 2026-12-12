#include <timeros/assert.h>
#include <timeros/types.h>
#include <timeros/stdio.h>
#ifdef TIMEROS_SCHED_SELFTEST
#include <selftest.h>
#endif

// 强制阻塞
static void spin(char *name)
{
    printk("spinning in %s ...\n", name);
    while (true)
        ;
}


//提示报错信息
void assertion_failure(char *exp, char *file, char *base, int line)
{
#ifdef TIMEROS_SCHED_SELFTEST
    if (test_assert_action) test_assert_action();
#endif
    printk(
        "\n--> assert(%s) failed!!!\n"
        "--> file: %s \n"
        "--> base: %s \n"
        "--> line: %d \n",
        exp, file, base, line);

    spin("assertion_failure()");
}
