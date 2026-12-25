#include <timeros/syscall.h>
#include <timeros/fs.h>
#include <timeros/stdio.h>

int main(void)
{
    int pid = sys_getpid();
    int fd = sys_open("/dev/console", O_RDONLY);
    if (fd < 3 || sys_exec("does-not-exist") != -1 ||
        sys_getpid() != pid || sys_close(fd)) goto fail;
    printf("EXEC_ROLLBACK_PASS old_image_alive\n");
    sys_exit(0);
fail:
    printf("EXEC_ROLLBACK_FAIL\n");
    sys_exit(1);
    return 1;
}
