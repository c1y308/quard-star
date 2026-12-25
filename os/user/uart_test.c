#include <timeros/os.h>
#include <timeros/io.h>

int main(void)
{
    char buf[100];
    int fd = open("/dev/uart1", O_RDWR);
    if (fd < 0) goto fail;
    printf("UART_READ_READY\n");
    long n = read(fd, buf, sizeof(buf));
    if (n <= 0 || write(fd, buf, n) != n || close(fd)) goto fail;
    printf("UART_TEST_PASS bytes=%d\n", (int)n);
    sys_exit(0);
fail:
    printf("UART_TEST_FAIL\n");
    sys_exit(1);
    return 1;
}
