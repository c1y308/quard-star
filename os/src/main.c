#include <timeros/os.h>

void os_main(reg_t hart, reg_t dtb)
{
   intr_off();
   printk("hello timer os!\n");

   reg_t boot_start = r_mtime();
   int board_error  = board_prepare(hart, dtb);
   if (board_error) { printk("board prepare failed: %d\n", board_error); panic("board preparation failed"); }

   // 内存分配器初始化
   frame_allocator_init();
   board_error = board_resources_prepare(hart);
   if (board_error) { printk("board prepare failed: %d\n", board_error); panic("board preparation failed"); }
   
   //初始化内存
   kvm_init();

   // 初始化进程表、线程表和调度器
   proc_init();
   task_init();
   sched_init();

   //映射内核
   kvm_init_hart();

   //trap初始化
   set_kernel_trap_entry();
   timer_init();
   device_init();
   fs_init();
   printk("BOOT_READY dt=1 ticks=%ld timebase=10000000\n", (long)(r_mtime()-boot_start));


   load_initproc();
   app_init();

   sched_start();

}
