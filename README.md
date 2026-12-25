# quard-star
从零基于qemu创建riscv嵌入式开发板，并移植操作系统。
文档教程地址：[分类: QEMU中自定义开发板 | TimerのBlog (yanglianoo.github.io)](https://yanglianoo.github.io/categories/%E5%9F%BA%E4%BA%8Eqemu%E4%BB%8E%E9%9B%B6%E5%BC%80%E5%A7%8B%E6%9E%84%E5%BB%BAriscv64%E7%9A%84%E5%B5%8C%E5%85%A5%E5%BC%8F%E7%B3%BB%E7%BB%9F/)

## TimerOS 与 FreeRTOS 双系统启动

本项目使用自定义 Quard Star 板和 OpenSBI。Hart 0 运行单核 RV64 TimerOS，Hart 7 运行 FreeRTOS。启动固件放在 pflash，
用户程序以 ELF 形式链接到内核只读段。系统支持 shell、fork、exec、wait、多线程和
字符设备 I/O。运行时没有普通文件或持久化存储。

在仓库目录执行下列命令。需要同级 toolchain/bin 下的 riscv64-unknown-elf 工具链、
dtc、Python 3 及 QEMU 构建依赖。

```sh
./build.sh --rebuild-qemu
./run.sh
```

首次切换到无盘开发板或修改板级 C 代码后使用 `--rebuild-qemu`。常规构建只需
`./build.sh`。远程调试可用 `./run-vnc.sh`，默认监听本机 5900 端口。
Ctrl-Alt-1 切到 TimerOS Shell（UART0），Ctrl-Alt-2 切到 UART1，Ctrl-Alt-3 查看 FreeRTOS（UART2）。
旧的磁盘镜像不参与构建或启动。

### FreeRTOS 可信域

两个运行脚本均使用 `-smp 8`。Hart 0 搬运固件并进入 OpenSBI 冷启动，
平台初始化通过 SRAM 的 `0x8000 + 4 * hartid` 标志释放从核。OpenSBI 启动两个 S 模式域，
Hart 1～6 保持停止。手动使用 `-smp 1` 只运行 TimerOS。

| 系统 | Flash 偏移 | DDR 入口 | 串口 |
| --- | --- | --- | --- |
| FreeRTOS V10.4.3 LTS Patch 3 | `0x400000` | `0xb0000000` | UART2 `0x10002000` |
| TimerOS | `0x800000` | `0x80200000` | UART0 和 UART1 |

`trusted_domain/` 包含独立的 RV64 整数移植。镜像区为 1 MiB，数据区从 `0xb0100000` 开始，
大小为 6 MiB。任务不使用浮点或独立 TLS。SBI TIME 提供 100 Hz Tick，主动调度通过 SBI IPI
向 Hart 7 自身发送软件中断。UART2 使用轮询，未启用外部中断。

`./build.sh` 生成 `output/trusted_domain/trusted_fw.{elf,bin,map,lst}` 并打包到
`output/fw/fw.bin`。启动后 UART2 应打印 `Tick preemption OK`，随后 task1 和 task2
各每秒发送一条消息，task3 按收到的顺序打印。可在构建后执行无图形回归测试。

```sh
python3 trusted_domain/smoke.py
```

测试使用临时固件副本，连续冷启动五次，每次通过 TimerOS Shell 执行 `uart_test`
验证 UART1 回显。最后一次继续运行 60 秒并检查两个生产者的发送和接收计数。

### 在 shell 里试一遍

| 程序 | 操作与预期结果 |
|---|---|
| `fd_test` | 验证错误路径、跨页 poll 数组、fork 共享文件引用以及 FD 复用 |
| `uart_test` | 看到 UART_READ_READY 后在 UART1 输入，读取最多 100 字节并回写，UART0 显示实际字节数 |
| `nonblock_test` | 保持 UART1 无输入，观察空读返回 -EAGAIN 和短写，UART1 收到二进制测试数据 |
| `poll_test` | 先检查可写和超时，再同时监听两个串口。看到 POLL_READY 后在任一串口按一个键 |
| `uart_echo` | 在 UART1 输入并观察回显，在 UART0 按任意键结束 |
| `thread_test` | 验证用户线程创建、调度和回收 |

`os/user/apps.mk` 列出内嵌应用。增加程序时在 os/user 下编写同名 C 文件、更新清单，
再构建固件。构建工具生成含 .incbin 的汇编和名称表，每个应用保存名称、起始地址和长度。
`initproc` 在启动后 exec 进入 `user_shell`，shell 为每条程序命令 fork 并按名称 exec。
加载失败时回滚新页表、用户栈和借用的 trap 映射，原程序仍可运行。
最终 os.bin 受启动代码 6 MiB 复制窗口限制，超限会导致构建失败。

## 从 read 到 UART 中断

```c
#include <timeros/io.h>

int fd = open("/dev/uart1", O_RDWR);
char buf[100];
long n = read(fd, buf, sizeof(buf));
if (n > 0) write(fd, buf, n);
close(fd);
```

1. 用户库将系统调用号放进 a7，参数放进 a0 到 a2，执行 ecall。trap_handler 进入
   __SYSCALL，syscall_io 检查用户页权限、范围和溢出。
2. fd_get 在进程的 fds 数组中取得 OpenFile 并增加临时引用。file_read 检查打开权限，
   经 file_operations.read → chr_read → char_device_read_flags → DriverOps.read 调到 uart_read。
   两个 UART 共享驱动代码，private_data 指向具体 Device，Device 的 private 指向各自的串口状态。
3. UART 在单核关中断区内检查 RX 队列。没有数据时，非阻塞读返回 -EAGAIN。
   阻塞读通过 sleep_on_interruptible 挂到 rx_wait，移出就绪队列并切换上下文。
   若无其他就绪线程，idle 执行 wfi。
4. 外部中断进入 PLIC，irq_handler claim 后分发给 uart_irq。处理程序根据 IIR 识别原因，
   从 RBR 取字节，放进 RX 环形缓冲区，唤醒读取者并通知 POLLIN，外层完成 PLIC complete。
   task_wake 只把线程从 Blocked 变为 Ready。调度器选中后，线程继续运行并重新检查条件。
5. 驱动把已有数据复制到内核中转缓冲区。copy_to_user 逐页写回用户空间，file_put 释放
   临时引用，系统调用返回实际长度。即使只收到 1 字节，这次读取也可以成功返回。

### 文件描述符与设备生命周期

`/dev/<name>` 直接查找已注册的字符设备，`/dev/console` 指向设备树选中的控制台。
每进程 32 个 FD，普通 open 从 3 开始，全局动态打开文件池容量 64。FD 0 绑定控制台输入，
FD 1、2、printk 和 panic 仍走 SBI。SBI 与默认 UART0 共用物理输出，混用可能交错，
建议将原始收发测试放在 UART1。

每次 open 独立保存 O_RDONLY、O_WRONLY 或 O_RDWR 和可选 O_NONBLOCK。fork 共享打开文件，
exec 保留 FD。close 先摘除表项，最后一个引用释放时由 release 关闭设备。
阻塞中的 read、write 和 poll 固定原文件对象，另一个线程复用 FD 也不会改变在途操作的目标。
进程退出会取消可中断等待，最后一个线程清理 FD 后才发布 Zombie。

### 发送和多路复用

每个 UART 的 RX、TX 环形缓冲区各 256 字节。RX 满时丢弃新字节并计数。
写入时 copy_from_user 先取用户数据，驱动入队并按需开启 THRE 中断。
TX 满时阻塞写睡在 tx_wait，非阻塞写返回已经入队的长度，完全没有空间时返回 -EAGAIN。
发送中断将字节交给 THR，释放空间后唤醒写者并通知 POLLOUT。队列排空后关闭发送中断并释放
发送期间持有的设备引用。write 成功表示驱动已接收数据，物理发送可能仍在进行。

`poll(fds, nfds, timeout_ms)` 对应私有调用号 1004。最多 32 项，支持 POLLIN、POLLOUT、
POLLERR、POLLNVAL。负 FD 忽略，非负无效 FD 报 POLLNVAL。返回 revents 非零的项数。
零超时立即检查，负值无限等待，正值基于 10 MHz 计数器计算绝对截止时间，
100 Hz 时钟中断检查到期，唤醒精度受 10 ms 节拍和调度延迟影响。

每个 poll 调用只睡在自己的一个等待队列上，通过 PollEntry 订阅多个设备。
检查和入睡处于同一中断保护区，唤醒后重查。完成、超时及退出时统一移除订阅、定时器与引用。
就绪采用水平触发，poll 不消费数据。并发程序应搭配 O_NONBLOCK 处理就绪后资源被其他线程取走的情况。
仅在有待发数据时监听 POLLOUT，避免空闲时反复立即返回。

## 设备树、驱动与调度

内核 DTB 在固件偏移 0x100000，加载到 0x82000000，OpenSBI 自身的 DTB 位于 0x82200000。
内核通过 a1 接收并复制 DTB，在页分配器复用原始内存之前完成所有权转移。
平台层按 compatible 匹配驱动，先准备 MMIO 和 IRQ 资源、建立映射，再初始化 PLIC 并 probe 串口。
serialN 别名控制命名，/chosen/stdout-path 决定控制台。默认 UART0、UART1 使用 IRQ 10、11。
控制台或 PLIC 缺失会终止启动，可选串口失败时保留其他设备。

设备和驱动采用动态注册表。DeviceResource 支持命名和按索引查询，可解析多段 reg、
interrupts 或 interrupts-extended。device_find / device_put 管理查找引用，
device_open / device_close 管理打开引用和首次打开、最后关闭的回调。每次 I/O 增加活动引用。
持有引用时注销返回 DEV_EBUSY。可选设备可通过 platform_unbind 和 platform_bind 重绑定，
硬件资源必须在启动时已验证并映射。device_control 可查询 UART 配置及接收统计。
项目使用只读 libfdt，设备分层与同步原语参考 NXOS，在单 hart 下独立实现。

等待队列按 FIFO 唤醒。sleep_on 要求调用者关闭中断并检查条件，返回时仍关闭中断。
irq_save / irq_restore 仅恢复 SIE，检查状态跟随线程上下文。SleepMutex 支持可取消等待。
用户态时钟中断触发时间片调度，内核通过明确的睡眠和调度点切换线程。
wait 阻塞等待子进程，waittid 对尚未结束的线程仍返回 -2。

## 开发与测试

`make -C os compile-commands` 为 clangd 生成内核和用户程序编译数据库。
QEMU 的编译数据库位于同级 qemu-build 目录。
`make -C os test` 执行完整回归，`make -C os dt-demo` 使用同一内核演示替换设备树。
专项命令、隔离方式和测试边界见 [测试说明](test/README.md)。
