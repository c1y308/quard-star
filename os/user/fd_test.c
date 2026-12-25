#include <timeros/os.h>
#include <timeros/io.h>

static char pages[8192] __attribute__((aligned(4096)));
int main(void)
{
    int fd = open("/dev/console", O_RDONLY | O_NONBLOCK);
    if (fd != 3 || open("initproc", O_RDONLY) != -1 ||
        open("/dev/none", O_RDONLY) != -1 ||
        open((char *)0x40000000, 0) != -1 ||
        read(fd, (void *)0x40000000, 1) != -1 ||
        read(fd, (void *)main, 1) != -1 ||
        read(fd, pages + 4095, 2) != -EAGAIN ||
        write(fd, "x", 1) != -1) goto fail;
    /* Exercise copy_from_user and copy_to_user across a real page boundary. */
    struct pollfd *items = (struct pollfd *)(pages + 4092);
    *items = (struct pollfd){fd, POLLIN, 123};
    if (poll(items, 1, 0) || items->revents ||
        poll((struct pollfd *)main, 1, 0) != -1 ||
        poll(items, 33, 0) != -1 ||
        write(1, (void *)0x40000000, 1) != -1) goto fail;
    int child = sys_fork();
    if (!child) {
        if (!close(fd)) printf("FD_CHILD_PASS\n");
        sys_exit(0);
    }
    if (child < 0 || sys_waitpid() != child || close(fd) || close(fd) != -1) goto fail;
    if (open("/dev/console", O_RDONLY) != fd || close(fd)) goto fail;
    printf("FD_TEST_PASS\n");
    sys_exit(0);
fail:
    printf("FD_TEST_FAIL\n");
    sys_exit(1);
    return 1;
}
