# quard-star
从零基于qemu创建riscv嵌入式开发板，并移植操作系统。
文档教程地址：[分类: QEMU中自定义开发板 | TimerのBlog (yanglianoo.github.io)](https://yanglianoo.github.io/categories/%E5%9F%BA%E4%BA%8Eqemu%E4%BB%8E%E9%9B%B6%E5%BC%80%E5%A7%8B%E6%9E%84%E5%BB%BAriscv64%E7%9A%84%E5%B5%8C%E5%85%A5%E5%BC%8F%E7%B3%BB%E7%BB%9F/)

## easy-fs 文件系统

`./build.sh` 构建内核和用户程序，并创建或更新 `output/disk/fs.img`。镜像与 rCore Tutorial v3 的 easy-fs 格式兼容，运行脚本会将其作为 virtio 磁盘接入。后续构建只更新与用户程序同名的文件，其他文件会保留；这些程序名应视为保留文件名。原有 `output/disk/disk.img` 不会被覆盖。

在 `os` 目录运行 `make fs-test` 可执行文件系统核心测试。仅在希望清空镜像全部内容时运行 `make fs-reset`。启动后可在 shell 输入 `filetest_simple`、`filetest_persist` 和 `filetest_fd` 验证文件读写、重启持久性及文件描述符行为。

## 设备中断

内核统一从 FDT 解析 PLIC、UART0、UART1 和 VirtIO MMIO。页表、进程管理和 trap 就绪后，`device_init()` 建立设备状态及 IRQ 注册表，驱动清理状态并注册 handler/context，再使能设备及 PLIC 源。UART0／UART1 为 IRQ 10／11，根磁盘为 IRQ 1、块设备号 1；PLIC claim／complete 统一保留在外层，未知 IRQ complete 后 panic。UART 接收中断投递到各自缓冲和等待队列；控制台输出仍经 SBI。

## 阻塞、唤醒与 idle（2.1）

内核提供显式 `WaitQueue`、FIFO 唤醒、栈上等待项和独立 idle 上下文。`sleep_on()` 要求调用方关闭中断并检查条件，返回时仍关闭中断；`wake_one()`／`wake_all()` 保持调用者的 SIE，可在硬中断中使用。UART 与磁盘在 2.3 接入等待队列；进程 `wait()` 在 2.4 接入阻塞等待。

运行 `make -C os sched-test` 可执行分类内核自测及正常固件回归，测试文件位于 `test/sched`、`test/waitqueue`、`test/idle`，运行说明见 [test/README.md](test/README.md)。测试使用独立构建、固件和磁盘副本，不覆盖现有运行镜像。

## 中断配对与睡眠互斥锁（2.2）

`irq_save()`／`irq_restore()` 只恢复 SIE，开发构建默认启用每上下文 8 层保存值栈，检查配对及退出边界。使用 `make -C os IRQ_DEBUG=0 os.elf` 关闭配对诊断；切换配置会自动重编译。关闭 SIE 仍允许显式调度，保存记录跟随暂停的线程。

`mutex_init()`／`mutex_lock()`／`mutex_unlock()` 提供睡眠互斥锁，保持调用者 SIE；竞争时阻塞，FIFO 选择唤醒者后重新竞争。每线程最多持有两把锁，严格逆序释放；持锁退出或回收触发断言。磁盘在 2.3 使用提交睡眠锁，2.4 的统一 FS 锁位于它的外层；请求退出不强制释放其他线程持有的锁。

新增 `test/irq`、`test/mutex`，同样支持 `make run`。汇总入口 `make -C os sched-test` 覆盖两种诊断配置、2.1 回归、正常固件及配置切换验证。

## clangd 函数跳转

在仓库目录运行 `make -C os compile-commands`，会根据内核、用户程序和宿主机文件系统工具的 Makefile 生成 `os/compile_commands.json`；`./build.sh` 也会更新它。clangd 从该文件读取各源文件的实际编译参数。修改 Makefile 中的源文件或编译选项后，请重新生成，再在编辑器中重启 clangd。

QEMU 源码由 `qemu-11.1.1/.clangd` 指向同级工作区的 `qemu-build/compile_commands.json`。首次使用前需按 `build.sh` 的方式配置 QEMU，使 Meson 生成该文件。建议在编辑器中打开整个仓库，让 clangd 的后台索引完成后再使用跨文件“转到定义”。

## UART 与磁盘阻塞 I/O（2.3）

UART0 的 256 字节接收缓冲为空时，读取线程进入 `Blocked`；中断每成功入队一个字节唤醒一名等待者。满缓冲丢弃新字节，`uart0_rx_dropped()` 提供启动后累计丢弃数的内核只读快照。stdin 保留零长度立即返回与非零长度单字节返回，输出仍经 SBI；UART 读取只允许运行线程调用。

磁盘读写共用请求流程，以睡眠提交锁保证单个在途请求。运行线程阻塞等待中断完成，确认后回收描述符并释放锁；启动阶段尚无当前线程时保留中断配合 `wfi` 的同步等待，关闭中断检查条件及休眠，随后短暂开中断处理 pending。`scheduler_is_started()` 区分启动与运行期 idle，后者不允许提交请求。内核中断入口保存／恢复 `sepc` 与完整 `sstatus`，IRQ 临界区接口仍只恢复 SIE。

`make -C os io-test` 运行双配置的 `test/uartio`／`test/diskio`，`make -C os sched-test` 包含这些用例及完整回归。正常用户程序 `io_test` 由回归脚本驱动串口交互，验证反复 I/O 后返回用户态与时钟抢占。进程 `wait()` 在 2.4 改为阻塞，替代 2.3 的轮询／短暂中断窗口；等待接口保持兼容。具体用例和日志路径见 [test/README.md](test/README.md)。实现参考 NXOS 输入队列逐字节通知和 VirtIO 完成记录机制，未直接移植其完整框架。

磁盘提交锁只串行单次设备请求，跨请求的文件系统同步和协作退出由 2.4 提供。2.5 中普通请求错误由设备层返回，块缓存输出设备号／扇区／错误码后 panic；非法完成仍 panic。正常等待不新增超时或重试。

## 文件系统同步、协作退出与进程等待（2.4）

统一 FS 睡眠锁保护 easy-fs、块缓存、描述符表、文件引用及共享偏移。文件 `read/write` 在整个系统调用期间持锁，512 字节分段之间不释放；stdin／stdout 确认端点后解锁，UART 等待不持 FS 锁。锁顺序为 FS → 磁盘提交 → 中断临界区。启动阶段保留单线程访问，运行期拒绝硬中断和 idle 使用 FS。

exec 用独立 `LoadedImage` 暂存页表、大小、栈基址和入口，不复制 PCB 中的等待队列。从文件查找到最后一次 ELF 读取持续持有 FS 锁，随后解锁，再建立用户栈和借用 trap 页映射、提交或回滚。失败时旧程序和上下文保留，借用物理页只撤销映射。

`sys_exit` 固定首次退出码并向兄弟线程发出请求。新增 `sleep_on_interruptible()`／`mutex_lock_interruptible()`，让 UART、外层 FS 锁及进程等待自行退栈；已开始的文件操作和在途请求完成后再退出，不强制丢弃内核栈或清空 IRQ 保存记录。最后存活线程保持运行身份，以不可取消方式关闭文件，随后发布 Zombie；父进程只回收已完成清理的目标。普通 `thread_exit` 仍只结束自身。

`sys_waitpid` 使用现有 95 号调用阻塞等待任意子进程，子进程完成清理及孤儿重挂时通知父进程重新检查。`sys_waittid` 使用现有 1002 号调用，未完成仍返回 `-2`；编号和用户态 ABI 不变。

`make -C os lifecycle-test` 运行双配置 FS／exec、取消、退出和进程等待测试；`make -C os sched-test` 包含完整回归。`fs_thread_test`、`exit_io_test`、`exec_failtest` 验证正常用户路径，详细用例及日志位置见 [test/README.md](test/README.md)。实现主要参考 NXOS 的文件资源保护、终止请求和退出通知，未移植其信号、自动解锁、VFS 或完整设备框架。


## 轻量设备框架与 UART1（2.5）

本节保留 2.5 的静态方案记录；当前设备树解析流程及控制台绑定规则见下一节。

2.5 阶段建立 `board_resources` 作为内核设备 MMIO 映射和初始化的共同来源，静态注册 `uart0`、`uart1`、`virtio0`。`Device` 保存资源、私有实例和 `REGISTERED/INITIALIZING/READY/FAILED` 状态；`Driver` 保存操作集。名称查询和块设备号查询返回稳定实例，无动态注册、卸载、设备树解析或 `/dev`。

两个 UART 共用驱动，各有 256 字节 RX 缓冲、等待队列和丢弃计数。字符接口使用单字节可取消阻塞读、原始字节轮询写，保持 SIE；读取不得持资源锁，写入不主动调度。UART0 保留固件分频和格式；UART1 配置 8N1、分频值 2，沿用 DTS 的 3686400 Hz／115200 约定，本次不校准 QEMU 与 DTS 的时钟差异。stdin 经 UART0 字符接口，stdout／stderr 和日志经 SBI，UART1 仅通过内核接口使用。

块接口每次处理一个 512 字节扇区，校验设备容量。VirtIO 请求状态独立于缓存对象，普通 I/O 错误返回前归还全部请求资源；块缓存通过设备号路由，遇到 I/O 错误仍 panic。UART0／磁盘初始化失败停止启动，UART1 失败保持 IRQ 禁用并继续运行。

运行 `make -C os device-test` 验证设备／IRQ、双串口、初始化失败、磁盘错误回收和缓存路由；`make -C os sched-test` 执行完整双配置回归。自动测试使用 UART1 独立 Unix socket，图形／VNC 启动的第二个 vc 为 UART1；VNC 内 Ctrl-Alt-2 切换，单核运行。测试只操作固件和磁盘副本。详细用例及 NXOS 参考信息见 [test/README.md](test/README.md) 和工作区 `doc/quard-star-change-plan.md` 的 2.5 节。

## FDT 设备树与平台驱动匹配

内核从 OpenSBI 的 a1 接收独立 DTB，复制保存并展开
节点树，按 compatible 匹配平台驱动，先初始化 PLIC，再 probe UART／VirtIO。
MMIO 映射和驱动共享解析后的资源，仅保留设备树路径；DT 缺失或损坏时
停止启动。`IRQ_DEBUG` 开关的改变会触发内核重编译。

`dts/quard_star_kernel.dts` 与 OpenSBI 域设备树分开：固件偏移 0x100000，
加载到 0x82000000；OpenSBI 自身 DTB 仍位于 0x82200000。`./build.sh`
会生成并打包内核 DTB。更换 DTB 时只需重新打包固件该区域，无须重新链接内核；
运行 `make -C os dt-demo` 可在副本上自动演示并核对相同 ELF／bin 哈希。

日常构建运行 `./build.sh`、`./run.sh`。构建脚本会更新生产固件及 easy-fs 镜像，
专项测试和演示命令则使用各自目录中的副本。

serial0／serial1 别名决定 uart0／uart1 名称，disk0 指定设备号 1 的根磁盘。
stdin 使用 `/chosen/stdout-path` 指定的 UART；SBI 输出保持原有物理通道。
默认 DT 不改变控制台。交换别名后，内核设备名称改变，控制台仍由 stdout-path
指定，不依赖枚举顺序。运行时不支持卸载、重新探测或更改 DT。

`make -C os dt-test` 运行 DT 专项，`make -C os sched-test` 运行双 IRQ 配置完整验收。
已有 [测试说明](test/README.md) 给出命令、日志及故障边界；工作区
`doc/quard-star-device-tree-plan.md` 给出设计、流程图、两个故障案例和个人贡献。
这里复用的是只读 libfdt，平台框架参考 NXOS 并独立实现；不声称完成 Linux
驱动模型、第二块硬件适配或 NXOS 全框架移植。
