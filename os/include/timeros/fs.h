#ifndef TIMEROS_FS_H
#define TIMEROS_FS_H

#include <timeros/easyfs.h>

typedef struct ProcessControlBlock ProcessControlBlock;

#define FS_RDONLY 0U
#define FS_WRONLY 1U
#define FS_RDWR 2U
#define FS_CREATE (1U << 9)
#define FS_TRUNC (1U << 10)

#define FILE_STDIN 1
#define FILE_STDOUT 2
#define FILE_DISK 3

/* FS is the outer lock. Boot is single-threaded; runtime requires a thread. */
void fs_sync_init(void);
void fs_lock(void);
int fs_lock_interruptible(void);
void fs_unlock(void);
void fs_assert_locked(void);
void fs_init(void);
/* Root filesystem access and all _locked helpers require the outer FS lock. */
EasyFs *fs_instance(void);
/* Private, unpublished process construction; no shared references yet. */
void fs_fd_init(ProcessControlBlock *p);
void fs_fd_clone_locked(ProcessControlBlock *dst, ProcessControlBlock *src);
void fs_fd_close_all(ProcessControlBlock *p);
void fs_fd_close_all_locked(ProcessControlBlock *p);
int fs_fd_kind_locked(ProcessControlBlock *p, int fd);
efs_ssize fs_read_locked(ProcessControlBlock *p, int fd, void *dst, efs_size len);
efs_ssize fs_write_locked(ProcessControlBlock *p, int fd, const void *src, efs_size len);
int fs_open(ProcessControlBlock *p, const char *name, unsigned flags);
int fs_close(ProcessControlBlock *p, int fd);
efs_ssize fs_read(ProcessControlBlock *p, int fd, void *dst, efs_size len);
efs_ssize fs_write(ProcessControlBlock *p, int fd, const void *src, efs_size len);

#endif
