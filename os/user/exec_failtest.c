#include <timeros/syscall.h>
#include <timeros/fs.h>
#include <timeros/stdio.h>

int main(void)
{
    int pid = sys_getpid();
    char data[3] = {0};
    if (sys_exec("does-not-exist") != -1 || sys_exec("badelf") != -1 || sys_getpid() != pid) goto fail;
    int fd = sys_open("execstillalive", FS_CREATE | FS_RDWR);
    if (fd < 3 || sys_write(fd, "ok", 2) != 2 || sys_close(fd) < 0) goto fail;
    fd = sys_open("execstillalive", FS_RDONLY);
    if (fd < 3 || sys_read(fd, data, 2) != 2 || data[0] != 'o' || data[1] != 'k' || sys_close(fd) < 0)
        goto fail;
    printf("EXEC_ROLLBACK_PASS old_image_alive\n");
    sys_exit(0);
fail:
    printf("EXEC_ROLLBACK_FAIL\n");
    sys_exit(1);
    return 1;
}
