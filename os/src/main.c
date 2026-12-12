#include <timeros/os.h>
#ifdef TIMEROS_SCHED_SELFTEST
#include <selftest.h>
#endif

void os_main(reg_t hart, reg_t dtb)
{
   intr_off();
   printk("hello timer os!\n");

   reg_t boot_start = r_mtime();
   int board_error  = board_prepare(hart, dtb);
   if (board_error) { printk("board prepare failed: %d\n", board_error); panic("board preparation failed"); }

   // 内存分配器初始化
   frame_alloctor_init();
   
   //初始化内存
   kvminit();

   // 软件同步状态不依赖设备；设备在页表和 trap 就绪后初始化。
   fs_sync_init();
   binit();

   //初始化进程控制块
   procinit();

   //映射内核
   kvminithart();

   //trap初始化
   set_kernel_trap_entry();
   timer_init();
   device_init();
   printk("BOOT_READY dt=1 ticks=%ld timebase=10000000\n", (long)(r_mtime()-boot_start));

#ifdef TIMEROS_SCHED_SELFTEST
   selftest_boot(); /* Separate firmware; each suite chooses its disk fixtures. */
#endif

   // 设备中断就绪后再执行磁盘 I/O。
   fs_init();
   load_initproc();
   app_init();

   run_first_task();

}
