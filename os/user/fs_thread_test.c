#include <timeros/syscall.h>
#include <timeros/fs.h>
#include <timeros/stdio.h>

static int shared_fd;
static char data[4][1536], result[6144], private_read[4][1536];
static const char *names[] = {"userfs0", "userfs1", "userfs2", "userfs3"};

static int write_shared(u64 id)
{
    return sys_write(shared_fd, data[id], sizeof(data[id])) == sizeof(data[id]) ? 0 : 1;
}

static int write_private(u64 id)
{
    for (int cycle = 0; cycle < 4; ++cycle) {
        int fd = sys_open(names[id], FS_CREATE | FS_RDWR);
        if (fd < 3 || sys_write(fd, data[id], sizeof(data[id])) != sizeof(data[id]) || sys_close(fd) < 0)
            return 1;
        fd = sys_open(names[id], FS_RDONLY);
        if (fd < 3 || sys_read(fd, private_read[id], sizeof(private_read[id])) != sizeof(private_read[id]) ||
            sys_close(fd) < 0) return 2;
        for (unsigned i = 0; i < sizeof(data[id]); ++i)
            if (private_read[id][i] != data[id][i]) return 3;
    }
    return 0;
}

static int run(int (*entry)(u64))
{
    int tids[4];
    for (int i = 0; i < 4; ++i) if ((tids[i] = sys_thread_create(entry, i)) <= 0) return -1;
    for (int i = 0; i < 4; ++i) {
        int code;
        while ((code = sys_waittid(tids[i])) == -2) sys_yield();
        if (code != 0) return -1;
    }
    return 0;
}

int main(void)
{
    for (int id = 0; id < 4; ++id)
        for (unsigned j = 0; j < sizeof(data[id]); ++j) data[id][j] = 'a' + id;
    shared_fd = sys_open("userfsshared", FS_CREATE | FS_RDWR);
    if (shared_fd < 3 || run(write_shared) < 0 || sys_close(shared_fd) < 0) goto fail;
    int fd = sys_open("userfsshared", FS_RDONLY);
    if (fd < 3 || sys_read(fd, result, sizeof(result)) != sizeof(result) || sys_close(fd) < 0) goto fail;
    unsigned seen = 0;
    for (unsigned group = 0; group < 4; ++group) {
        int ch = result[group * 1536];
        if (ch < 'a' || ch > 'd' || (seen & (1U << (ch - 'a')))) goto fail;
        seen |= 1U << (ch - 'a');
        for (unsigned j = 0; j < 1536; ++j) if (result[group * 1536 + j] != ch) goto fail;
    }
    if (seen != 15 || run(write_private) < 0) goto fail;
    printf("FS_THREAD_PASS whole_syscall=1536 workers=4\n");
    sys_exit(0);
fail:
    printf("FS_THREAD_FAIL\n");
    sys_exit(1);
    return 1;
}
