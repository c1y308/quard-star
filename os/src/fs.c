#include <timeros/os.h>

#define OPEN_FILES 64
static OpenFile files[OPEN_FILES];
static OpenFile standard_in, standard_out;

static long console_write(OpenFile *file, const void *buf, size_t len)
{
    const u8 *bytes = buf;
    for (size_t i = 0; i < len; ++i) sbi_console_putchar(bytes[i]);
    return len;
}

static unsigned console_poll(OpenFile *file, PollTable *table)
{
    return POLLOUT;
}

static const FileOperations console_ops = {
    .write = console_write, .poll = console_poll
};

void fs_init(void)
{
    /* Permanent references. The board already owns the console open. */
    standard_in = (OpenFile){1, O_RDONLY, &chrdev_ops, board_console()};
    standard_out = (OpenFile){1, O_WRONLY, &console_ops, NULL};
}

void fs_fd_init(ProcessControlBlock *p)
{
    reg_t sie = irq_save();
    p->fds[0] = &standard_in;
    p->fds[1] = p->fds[2] = &standard_out;
    ++standard_in.refs;
    standard_out.refs += 2;
    irq_restore(sie);
}

OpenFile *fd_get(ProcessControlBlock *p, int fd)
{
    if (!p || fd < 0 || fd >= MAX_FD) return NULL;
    reg_t sie = irq_save();
    OpenFile *file = p->exiting ? NULL : p->fds[fd];
    if (file) ++file->refs;
    irq_restore(sie);
    return file;
}

/* Keep the slot reserved via fops until release completes. */
void file_put(OpenFile *file)
{
    reg_t sie = irq_save();
    assert(file->refs);
    bool last = --file->refs == 0;
    irq_restore(sie);
    if (!last) return;
    if (file->fops->release) file->fops->release(file);
    sie = irq_save();
    *file = (OpenFile){0};
    irq_restore(sie);
}

void fs_fd_close_all(ProcessControlBlock *p)
{
    for (int i = 0; i < MAX_FD; ++i) {
        OpenFile *file = p->fds[i];
        p->fds[i] = NULL;
        if (file) file_put(file);
    }
}

void fs_fd_clone(ProcessControlBlock *dst, ProcessControlBlock *src)
{
    fs_fd_close_all(dst); /* Drop the unpublished child's default streams. */
    reg_t sie = irq_save();
    for (int i = 0; i < MAX_FD; ++i) {
        dst->fds[i] = src->fds[i];
        if (dst->fds[i]) ++dst->fds[i]->refs;
    }
    irq_restore(sie);
}

int fs_open(ProcessControlBlock *p, const char *path, unsigned flags)
{
    if (!p || p->exiting || !path || (flags & O_ACCMODE) == O_ACCMODE ||
        (flags & ~(O_ACCMODE | O_NONBLOCK))) return -1;
    const char *prefix = "/dev/";
    while (*prefix) if (*path++ != *prefix++) return -1;
    if (!*path) return -1;
    for (const char *c = path; *c; ++c) if (*c == '/') return -1;

    OpenFile *file = NULL;
    reg_t sie = irq_save();
    for (unsigned i = 0; i < OPEN_FILES; ++i) {
        if (files[i].fops) continue;
        file = &files[i];
        *file = (OpenFile){1, flags, &chrdev_ops, NULL};
        break;
    }
    irq_restore(sie);
    if (!file) return -1;
    int fd = -1;
    if (!file->fops->open(file, path)) {
        sie = irq_save();
        for (int i = 3; !p->exiting && i < MAX_FD; ++i) {
            if (p->fds[i]) continue;
            p->fds[i] = file;
            fd = i;
            break;
        }
        irq_restore(sie);
    }
    if (fd < 0) file_put(file);
    return fd;
}

int fs_close(ProcessControlBlock *p, int fd)
{
    if (!p || p->exiting || fd < 0 || fd >= MAX_FD) return -1;
    reg_t sie = irq_save();
    OpenFile *file = p->fds[fd];
    p->fds[fd] = NULL;
    irq_restore(sie);
    if (!file) return -1;
    file_put(file);
    return 0;
}

long file_read(OpenFile *file, void *buf, size_t len)
{
    if ((file->flags & O_ACCMODE) == O_WRONLY || !file->fops->read) return -1;
    return len ? file->fops->read(file, buf, len) : 0;
}

long file_write(OpenFile *file, const void *buf, size_t len)
{
    if ((file->flags & O_ACCMODE) == O_RDONLY || !file->fops->write) return -1;
    return len ? file->fops->write(file, buf, len) : 0;
}
