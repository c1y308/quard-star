#include <timeros/os.h>
#include <timeros/fs.h>
#ifdef TIMEROS_SCHED_SELFTEST
#include <selftest.h>
#endif

#define OPEN_FILES 64

struct OpenFile {
    int refs;
    int kind;
    efs_u32 inode;
    efs_u32 offset;
    unsigned flags;
};

static SleepMutex fs_mutex;
static bool sync_initialized, boot_lock_held;

/* Reference: NXOS fs/fs.c resource locking. One outer sleeping lock covers
 * this kernel's easy-fs, cache, descriptor references and shared offsets. */
void fs_sync_init(void)
{
    assert(!intr_get() && !scheduler_is_started());
    mutex_init(&fs_mutex);
    sync_initialized = true;
    boot_lock_held = false;
}

void fs_lock(void)
{
    assert(sync_initialized && !in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    if (!self) {
        assert(!scheduler_is_started() && !boot_lock_held);
        boot_lock_held = true;
        return;
    }
    assert(self->held_count == 0); /* FS must be the outermost lock. */
    mutex_lock(&fs_mutex);
}

int fs_lock_interruptible(void)
{
    assert(sync_initialized && !in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    if (!self) { fs_lock(); return 0; }
    assert(self->held_count == 0);
    return mutex_lock_interruptible(&fs_mutex);
}

void fs_assert_locked(void)
{
    assert(sync_initialized && !in_hard_interrupt());
    if (!current_thread()) assert(!scheduler_is_started() && boot_lock_held);
    else assert(fs_mutex.owner == current_thread() && fs_mutex.held);
}

void fs_unlock(void)
{
    fs_assert_locked();
    if (current_thread()) mutex_unlock(&fs_mutex);
    else boot_lock_held = false;
}

static EasyFs root_fs;
static OpenFile files[OPEN_FILES];
static OpenFile standard_in = {.kind = FILE_STDIN};
static OpenFile standard_out = {.kind = FILE_STDOUT};

static int disk_read(void *ctx, efs_u32 block, unsigned char *dst)
{
    (void)ctx;
    struct buf *b = bread(ROOT_BLOCK_DEVICE, (int)block);
    memcpy(dst, b->data, EFS_BLOCK_SIZE);
    brelse(b);
    return 0;
}

static int disk_write(void *ctx, efs_u32 block, const unsigned char *src)
{
    (void)ctx;
    struct buf *b = bread(ROOT_BLOCK_DEVICE, (int)block);
    memcpy(b->data, src, EFS_BLOCK_SIZE);
    bwrite(b);
    brelse(b);
    return 0;
}

void fs_init(void)
{
    fs_lock();
    root_fs.ctx = 0;
    root_fs.read = disk_read;
    root_fs.write = disk_write;
    if (efs_mount(&root_fs) < 0) panic("invalid easy-fs image");
    printk("easy-fs mounted: %d blocks\n", root_fs.super.total_blocks);
    fs_unlock();
}

EasyFs *fs_instance(void) { fs_assert_locked(); return &root_fs; }

void fs_fd_init(ProcessControlBlock *p)
{
    for (int i = 0; i < MAX_FD; ++i) p->fds[i] = 0;
    p->fds[0] = &standard_in;
    p->fds[1] = &standard_out;
    p->fds[2] = &standard_out;
}

void fs_fd_clone_locked(ProcessControlBlock *dst, ProcessControlBlock *src)
{
    fs_assert_locked();
    for (int i = 0; i < MAX_FD; ++i) {
        dst->fds[i] = src->fds[i];
        if (dst->fds[i] && dst->fds[i]->kind == FILE_DISK) ++dst->fds[i]->refs;
    }
}

static int fs_close_locked(ProcessControlBlock *p, int fd)
{
    fs_assert_locked();
    if (!p || fd < 0 || fd >= MAX_FD || !p->fds[fd]) return -1;
    OpenFile *file = p->fds[fd];
    p->fds[fd] = 0;
    if (file->kind == FILE_DISK && --file->refs == 0) memset(file, 0, sizeof(*file));
    return 0;
}

void fs_fd_close_all_locked(ProcessControlBlock *p)
{
    fs_assert_locked();
    for (int i = 0; i < MAX_FD; ++i) if (p->fds[i]) fs_close_locked(p, i);
}

void fs_fd_close_all(ProcessControlBlock *p)
{
    fs_lock(); /* Finalization is deliberately non-interruptible. */
    fs_fd_close_all_locked(p);
    fs_unlock();
}

int fs_close(ProcessControlBlock *p, int fd)
{
    if (!p || p->exiting) return -1;
    if (fs_lock_interruptible() < 0) return -1;
    int result = fs_close_locked(p, fd);
    fs_unlock();
    return result;
}

static int fs_open_locked(ProcessControlBlock *p, const char *name, unsigned flags)
{
    fs_assert_locked();
    unsigned mode = flags & 3U;
    if (!p || mode > FS_RDWR || (flags & ~(3U | FS_CREATE | FS_TRUNC))) return -1;
    int fd = -1, slot = -1;
    for (int i = 3; i < MAX_FD; ++i) if (!p->fds[i]) { fd = i; break; }
    for (int i = 0; i < OPEN_FILES; ++i) if (!files[i].refs) { slot = i; break; }
    if (fd < 0 || slot < 0) return -1;
    efs_u32 id;
    if (efs_lookup(&root_fs, name, &id) < 0) {
        if (!(flags & FS_CREATE) || efs_create(&root_fs, name, &id) < 0) return -1;
    } else if (flags & (FS_CREATE | FS_TRUNC)) {
        if (efs_truncate(&root_fs, id) < 0) return -1;
    }
    EfsDiskInode inode;
    if (efs_inode(&root_fs, id, &inode) < 0 || inode.type != EFS_FILE) return -1;
    OpenFile *file = &files[slot];
    file->refs = 1;
    file->kind = FILE_DISK;
    file->inode = id;
    file->offset = 0;
    file->flags = flags;
    p->fds[fd] = file;
    return fd;
}

int fs_open(ProcessControlBlock *p, const char *name, unsigned flags)
{
    if (!p || p->exiting) return -1;
    if (fs_lock_interruptible() < 0) return -1;
    int result = fs_open_locked(p, name, flags);
    fs_unlock();
    return result;
}

int fs_fd_kind_locked(ProcessControlBlock *p, int fd)
{
    fs_assert_locked();
    if (!p || fd < 0 || fd >= MAX_FD || !p->fds[fd]) return -1;
    return p->fds[fd]->kind;
}

efs_ssize fs_read_locked(ProcessControlBlock *p, int fd, void *dst, efs_size len)
{
    if (fs_fd_kind_locked(p, fd) != FILE_DISK) return -1;
    OpenFile *file = p->fds[fd];
    if ((file->flags & 3U) == FS_WRONLY) return -1;
    efs_ssize n = efs_read_at(&root_fs, file->inode, file->offset, dst, len);
    if (n > 0) file->offset += n;
    return n;
}

efs_ssize fs_write_locked(ProcessControlBlock *p, int fd, const void *src, efs_size len)
{
    if (fs_fd_kind_locked(p, fd) != FILE_DISK) return -1;
    OpenFile *file = p->fds[fd];
    if ((file->flags & 3U) == FS_RDONLY) return -1;
    efs_ssize n = efs_write_at(&root_fs, file->inode, file->offset, src, len);
    if (n > 0) file->offset += n;
    return n;
}

efs_ssize fs_read(ProcessControlBlock *p, int fd, void *dst, efs_size len)
{
    if (!p || p->exiting) return -1;
    if (fs_lock_interruptible() < 0) return -1;
    int kind = fs_fd_kind_locked(p, fd);
    if (kind == FILE_DISK) {
        efs_ssize n = fs_read_locked(p, fd, dst, len);
        fs_unlock();
        return n;
    }
    fs_unlock();
    if (kind != FILE_STDIN) return -1;
    if (!len) return 0;
    Device *dev;
    dev = board_console();
    if (!dev) return -1;
    long n = char_device_read(dev, dst, len);
    return n < 0 ? -1 : n;
}

efs_ssize fs_write(ProcessControlBlock *p, int fd, const void *src, efs_size len)
{
    if (!p || p->exiting) return -1;
    if (fs_lock_interruptible() < 0) return -1;
    int kind = fs_fd_kind_locked(p, fd);
    if (kind == FILE_DISK) {
        efs_ssize n = fs_write_locked(p, fd, src, len);
        fs_unlock();
        return n;
    }
    fs_unlock();
    if (kind != FILE_STDOUT) return -1;
    const unsigned char *buf = src;
    for (efs_size i = 0; i < len; ++i) sbi_console_putchar(buf[i]);
    return len;
}

#ifdef TIMEROS_SCHED_SELFTEST
SleepMutex *selftest_fs_mutex(void) { return &fs_mutex; }
unsigned selftest_fs_open_refs(void)
{
    fs_assert_locked();
    unsigned refs = 0;
    for (unsigned i = 0; i < OPEN_FILES; ++i) refs += files[i].refs;
    return refs;
}
#endif
