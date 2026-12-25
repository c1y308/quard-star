#include <timeros/os.h>
#include <timeros/io.h>

int main(void)
{
    static char data[1024];
    int fd = open("/dev/uart1", O_RDWR | O_NONBLOCK);
    if (fd < 0 || read(fd, data, 1) != -EAGAIN) goto fail;
    for (unsigned i = 0; i < sizeof(data); ++i) data[i] = i;
    long written = write(fd, data, sizeof(data));
    if (written <= 0 || written >= sizeof(data) || close(fd)) goto fail;
    printf("NONBLOCK_TEST_PASS read=-EAGAIN short_write=%d\n", (int)written);
    sys_exit(0);
fail:
    printf("NONBLOCK_TEST_FAIL\n");
    sys_exit(1);
    return 1;
}
