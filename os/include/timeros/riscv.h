#ifndef TOS_RISCV_H__
#define TOS_RISCV_H__

#include <timeros/types.h>

/* 读取 sepc 寄存器的值 */
static inline reg_t r_sepc()
{
  reg_t x;
  asm volatile("csrr %0, sepc" : "=r" (x) );
  return x;
}

/* scause 记录了异常原因 */
static inline reg_t r_scause()
{
  reg_t x;
  asm volatile("csrr %0, scause" : "=r" (x) );
  return x;
}

// stval 记录了trap发生时的地址
static inline reg_t r_stval()
{
  reg_t x;
  asm volatile("csrr %0, stval" : "=r" (x) );
  return x;
}

// sstatus 寄存器相关位定义
#define SSTATUS_SPP (1L << 8)  // Previous mode, 1=Supervisor, 0=User
#define SSTATUS_SPIE (1L << 5) // Supervisor Previous Interrupt Enable
#define SSTATUS_UPIE (1L << 4) // User Previous Interrupt Enable
#define SSTATUS_SIE (1L << 1)  // Supervisor Interrupt Enable
#define SSTATUS_UIE (1L << 0)  // User Interrupt Enable

/* sstatus记录S模式下处理器内核的运行状态*/
static inline reg_t r_sstatus()
{
  reg_t x;
  asm volatile("csrr %0, sstatus" : "=r" (x) );
  return x;
}


static inline void  w_sstatus(reg_t x)
{
  asm volatile("csrw sstatus, %0" : : "r" (x));
}

/* stvec寄存器 */
static inline void  w_stvec(reg_t x)
{
  asm volatile("csrw stvec, %0" : : "r" (x));
}

static inline reg_t r_stvec()
{
  reg_t x;
  asm volatile("csrr %0, stvec" : "=r" (x) );
  return x;
}

// Supervisor Interrupt Enable
#define SIE_SEIE (1L << 9) // external
#define SIE_STIE (1L << 5) // timer
#define SIE_SSIE (1L << 1) // software

static inline reg_t r_sie()
{
  reg_t x;
  asm volatile("csrr %0, sie" : "=r" (x) );
  return x;
}

static inline void w_sie(reg_t x)
{
  asm volatile("csrw sie, %0" : : "r" (x));
}

static inline reg_t r_mtime()
{
  reg_t x;
  asm volatile("rdtime %0" : "=r"(x));
  // asm volatime("csrr %0, 0x0C01" : "=r" (x) )
  return x;
}


// supervisor address translation and protection;
// holds the address of the page table.
static inline void w_satp(reg_t x)
{
  asm volatile("csrw satp, %0" : : "r" (x));
}

static inline reg_t r_satp()
{
  reg_t x;
  asm volatile("csrr %0, satp" : "=r" (x) );
  return x;
}

// 刷新 TLB.
static inline void sfence_vma()
{
  // the zero, zero means flush all TLB entries.
  asm volatile("sfence.vma zero, zero" ::: "memory");
}

// 关闭中断
static inline void intr_off()
{
  asm volatile("csrc sstatus, %0" : : "r" (SSTATUS_SIE) : "memory");
}

// 打开中断
static inline void intr_on()
{
  asm volatile("csrs sstatus, %0" : : "r" (SSTATUS_SIE) : "memory");
}

/* Only SIE is saved/restored, never another context's SPP/SPIE/SUM. */
/* Internal raw operations: scheduler exclusion is not a caller-owned pair. */
static inline reg_t irq_save_raw(void)
{
  reg_t status;
  asm volatile("csrrc %0, sstatus, %1" : "=r" (status)
               : "r" (SSTATUS_SIE) : "memory");
  return status & SSTATUS_SIE;
}

static inline void irq_restore_raw(reg_t sie)
{
  if (sie & SSTATUS_SIE) intr_on();
  else intr_off();
}

// 返回设备中断是否已开启
static inline int intr_get()
{
  reg_t x = r_sstatus();
  return (x & SSTATUS_SIE) != 0;
}
#endif
