#include <timeros/os.h>
#include <timeros/io.h>

int main(void)
{
    int fd = open("/dev/uart1", O_RDWR | O_NONBLOCK);
    struct pollfd fds[] = {{0, POLLIN, 0}, {fd, POLLIN | POLLOUT, 0}};
    if (fd < 0 || poll(fds, 2, 0) != 1 || fds[1].revents != POLLOUT) goto fail;
    fds[1].events = POLLIN;
    if (poll(fds, 2, 30) != 0) goto fail;
    printf("POLL_READY uart0 or uart1\n");
    if (poll(fds, 2, -1) < 1) goto fail;
    for (int i = 0; i < 2; ++i) {
        if (!(fds[i].revents & POLLIN)) continue;
        char ch;
        if (read(fds[i].fd, &ch, 1) != 1) goto fail;
        printf("POLLIN fd=%d byte=%c\n", fds[i].fd, ch);
    }
    close(fd);
    printf("POLL_TEST_PASS\n");
    sys_exit(0);
fail:
    printf("POLL_TEST_FAIL\n");
    sys_exit(1);
    return 1;
}
