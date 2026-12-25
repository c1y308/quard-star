#include <timeros/os.h>

static int chr_open(OpenFile *file, const char *name)
{
    if (!strcmp(name, "console")) name = board_console()->resource->name;
    Device *dev;
    if (device_open(name, file->flags, &dev)) return -1;
    file->private_data = dev;
    return 0;
}


static void chr_release(OpenFile *file)
{
    if (file->private_data) {
        int error = device_close(file->private_data);
        assert(!error);
    }
}


static long chr_read(OpenFile *file, void *buf, size_t len)
{
    return char_device_read_flags(file->private_data, buf, len, file->flags);
}


static long chr_write(OpenFile *file, const void *buf, size_t len)
{
    return char_device_write_flags(file->private_data, buf, len, file->flags);
}


static unsigned chr_poll(OpenFile *file, PollTable *table)
{
    return char_device_poll(file->private_data, table);
}


const FileOperations chrdev_ops = {
    .open    = chr_open,
    .release = chr_release,
    .read    = chr_read,
    .write   = chr_write,
    .poll    = chr_poll
};
