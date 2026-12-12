#include "selftest.h"
static u8 sector[DEVICE_SECTOR_SIZE], verify[DEVICE_SECTOR_SIZE];
void suite_early(void)
{
    CHECK(board_plic.sources==127 && board_plic.context==1);
    /* Reproduce the lifetime hazard without relying on allocator timing. */
    memset((void *)0x82000000UL,0xa5,DT_BLOB_LIMIT);
    CHECK(dt_resolve_path("serial0") && dt_resolve_path("disk0"));
    unsigned ready=0;
    for(unsigned i=0;i<platform_device_count();++i) {
        PlatformDevice *p=platform_device_at(i);
        if(p->driver) { CHECK(p->probed); ++ready; }
    }
    CHECK(ready>=3 && !platform_probe_all());
    CHECK(block_device_read(test_device("virtio0"),8,sector)==0);
    fs_init();
    printk("DT_OWNED_BLOB_BOOT_IO_PASS\n");
}
int suite_main(u64 arg)
{
    (void)arg;
    fs_lock(); CHECK(fs_instance()->super.total_blocks>0); fs_unlock();
    Device *disk=test_device("virtio0");
    CHECK(block_device_read(disk,8,sector)==0);
    CHECK(block_device_write(disk,8,sector)==0);
    CHECK(block_device_read(disk,8,verify)==0);
    for(unsigned i=0;i<sizeof(sector);++i) CHECK(sector[i]==verify[i]);
    for(unsigned physical=0;physical<2;++physical) {
        Device *port=0;
        for(unsigned i=0;i<board_device_count;++i)
            if(board_devices[i].driver==&uart_driver && board_resources[i].base==0x10000000UL+physical*0x1000)
                port=&board_devices[i];
        if (!port || port->state==DEVICE_FAILED) {
            CHECK(physical==1 && !selftest_irq_enabled(11));
            printk("DT_OPTIONAL_DISABLED_PASS\n");
            continue;
        }
        CHECK(port->state==DEVICE_READY);
        printk("DT_SERIAL_READY physical=%d name=%s\n",physical,port->resource->name);
        u8 input=0;
        CHECK(char_device_read(port,&input,1)==1 && input=='A'+physical);
        static const u8 tx[2][16]={"DT_TX0:\0\xff\nEND0\n","DT_TX1:\0\xff\nEND1\n"};
        CHECK(char_device_write(port,tx[physical],15)==15);
    }
    printk("DT_REAL_IO_ALIAS_PASS console=%s\n",board_console()->resource->name);
    return 0;
}
