#ifndef TIMEROS_FS_H
#define TIMEROS_FS_H
#include <timeros/types.h>
#include <timeros/poll.h>

#define O_RDONLY 0U
#define O_WRONLY 1U
#define O_RDWR 2U
#define O_ACCMODE 3U
#define O_NONBLOCK 0x800U
#define EAGAIN 11
#define PATH_LIMIT 261 /* /dev/ plus device name and terminator */

typedef struct ProcessControlBlock ProcessControlBlock;
typedef struct OpenFile OpenFile;

typedef struct file_operations {
    int (*open)(OpenFile *, const char *);
    long (*read)(OpenFile *, void *, size_t);
    long (*write)(OpenFile *, const void *, size_t);
    unsigned (*poll)(OpenFile *, PollTable *);
    void (*release)(OpenFile *);
} FileOperations;

struct OpenFile {
    unsigned refs, flags;
    const FileOperations *fops;
    void *private_data;
};

extern const FileOperations chrdev_ops;
void fs_init(void);
void fs_fd_init(ProcessControlBlock *);
void fs_fd_clone(ProcessControlBlock *, ProcessControlBlock *);
void fs_fd_close_all(ProcessControlBlock *);
int fs_open(ProcessControlBlock *, const char *, unsigned);
int fs_close(ProcessControlBlock *, int);
OpenFile *fd_get(ProcessControlBlock *, int);
void file_put(OpenFile *);
long file_read(OpenFile *, void *, size_t);
long file_write(OpenFile *, const void *, size_t);
#endif
