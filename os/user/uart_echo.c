#include <timeros/os.h>
#include <timeros/io.h>

/* Console input stops the service. Only subscribe to POLLOUT with pending data. */
int main(void)
{
    int fd = open("/dev/uart1", O_RDWR | O_NONBLOCK);
    if (fd < 0) goto fail;
    char buf[256];
    size_t offset = 0, pending = 0;
    struct pollfd fds[] = {{0, POLLIN, 0}, {fd, POLLIN, 0}};
    printf("UART_ECHO_READY (press any console key to stop)\n");
    for (;;) {
        fds[1].events = pending ? POLLOUT : POLLIN;
        if (poll(fds, 2, -1) < 0 || (fds[1].revents & (POLLERR | POLLNVAL))) goto fail;
        if (fds[0].revents & POLLIN) { getchar(); break; }
        if (fds[1].revents & POLLIN) {
            long n = read(fd, buf, sizeof(buf));
            if (n == -EAGAIN) continue;
            if (n <= 0) goto fail;
            offset = 0;
            pending = n;
        }
        if (fds[1].revents & POLLOUT) {
            long n = write(fd, buf + offset, pending);
            if (n == -EAGAIN) continue;
            if (n <= 0) goto fail;
            offset += n;
            pending -= n;
        }
    }
    close(fd);
    printf("UART_ECHO_PASS\n");
    sys_exit(0);
fail:
    printf("UART_ECHO_FAIL\n");
    sys_exit(1);
    return 1;
}
