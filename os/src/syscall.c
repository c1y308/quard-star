#include <timeros/os.h>

/* Pin once across all chunks, even when another thread closes/reuses fd. */
static long syscall_io(size_t fd, u64 user, size_t len, bool reading)
{
    if (fd >= MAX_FD || (len && access_ok(user, len, reading))) return -1;
    OpenFile *file = fd_get(proc_current(), fd);
    if (!file) return -1;
    u8 buffer[256];
    size_t done = 0;
    long n;
    do {
        size_t count = len - done;
        if (count > sizeof(buffer)) count = sizeof(buffer);
        if (reading) {
            n = file_read(file, buffer, count);
            if (n > (long)count) n = -1;
            if (n > 0 && copy_to_user(user, buffer, n)) n = -1;
        } else {
            n = copy_from_user(buffer, user + done, count) ? -1 :
                file_write(file, buffer, count);
        }
        if (n <= 0) break;
        done += n;
        /* One RX snapshot. Never sleep again to fill a short read. */
        if (reading || (size_t)n < count) break;
    } while (done < len);
    file_put(file);
    if (done) return done;
    return n == -EAGAIN || n == 0 ? n : -1;
}

static int sys_clone(void)
{
    return proc_fork();
}

static int sys_execve(u64 user_name)
{
    char name[PATH_LIMIT];
    if (copy_string_from_user(name, user_name, sizeof(name)) < 0)
        return -1;
    return proc_execve(name);
}

static int sys_waitid(void)
{
    return proc_wait();
}

// sys_exit 已用于用户态 ecall 封装。
static void sys_exit_process(u64 code)
{
    proc_exit(code);
}

uint64_t __SYSCALL(size_t id, reg_t arg1, reg_t arg2, reg_t arg3)
{
    task_exit_if_requested();
    char name[PATH_LIMIT];
    switch (id) {
    case __NR_write:
        return syscall_io(arg1, arg2, arg3, false);
    case __NR_read:
        return syscall_io(arg1, arg2, arg3, true);
    case __NR_open:
        return arg2 > 0xffffffffUL || copy_string_from_user(name, arg1, sizeof(name)) < 0 ? (u64)-1 :
               (u64)(long)fs_open(proc_current(), name, arg2);
    case __NR_close:
        return arg1 >= MAX_FD ? -1 : fs_close(proc_current(), arg1);
    case __NR_poll:
        return syscall_poll(arg1, arg2, (int)arg3);
    case __NR_sched_yield:
        sched_yield();
        return 0;
    case __NR_gettimeofday:
        return get_time_us();
    case __NR_exit:
        sys_exit_process(arg1);
        return 0;
    case __NR_clone:
        return sys_clone();
    case __NR_execve:
        return sys_execve(arg2);
    case __NR_waitid:
        return sys_waitid();
    case __NR_getpid:
        return proc_current()->pid;
    case __NR_thread_create:
        return thread_create(arg1, arg2, arg3);
    case __NR_gettid:
        return current_thread()->tid;
    case __NR_waittid:
        return waittid(arg1);
    case __NR_thread_exit:
        thread_exit((int)arg1);
        return 0;
    default:
        return (u64)-1;
    }
}
