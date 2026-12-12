# 内核调度、文件同步与协作退出测试

当前覆盖 2.1—2.5 及 FDT 设备树平台匹配：等待队列、idle、中断配对、睡眠锁、UART／磁盘阻塞、统一 FS 锁、exec 回滚、协作退出和阻塞进程等待。`wait()` 已阻塞化，`waittid()` 保留未完成返回 `-2`。

前提：已有 `output/fw/fw.bin`、项目 QEMU、同级 `toolchain/bin` 工具链，以及供文件系统测试使用的 `output/disk/fs.img`。这些产物由原 `build.sh` 生成；测试不重建 QEMU／OpenSBI，不更新生产镜像或源码树内的构建对象。

## 运行

从 quard-star 仓库运行全部验证：

```sh
make -C os sched-test
```

按阶段运行双配置测试：

```sh
make -C os io-test
make -C os lifecycle-test
```

`io-test` 包含 UART／磁盘；`lifecycle-test` 包含 FS／exec、可取消等待、协作退出和进程等待。完整入口统一使用设备树，运行既有分类测试和 IRQ_DEBUG 双配置正常回归，再运行 DT 专项及 IRQ_DEBUG 配置切换检查。

分类及单例执行：

```sh
make -C test/fsio run
make -C test/fsio run CASE=1 IRQ_DEBUG=0
make -C test/cancel run
make -C test/exit run
make -C test/procwait run
make -C test/uartio run
make -C test/diskio run CASE=6 IRQ_DEBUG=0
make -C test/irq run IRQ_DEBUG=0
make -C test/mutex run
make -C test/sched regression
python3 test/common/run.py regression --irq-debug 0
python3 test/common/run.py build-config
```

所有分类可用 `CASE=数字` 选择用例。`sched`、`waitqueue`、`idle` 可通过 `python3 test/common/run.py 类别 编号 --irq-debug 0` 选择关闭诊断。`irq` 关闭诊断时只运行用例 0，指定其他用例会报配置错误。

## 调度、同步与设备用例

| 类别 | 用例 |
|---|---|
| `sched` | 0：真实切换、SIE 恢复、31 个工作线程、槽位复用及页数守恒；1：硬中断中调度断言 |
| `waitqueue` | 0：FIFO、跨队列、重复／全部唤醒、128 次阻塞及协作取消退栈；1—5：SIE 开启、空队列、无线程、未初始化队列、硬中断阻塞断言 |
| `idle` | 0：独立 idle 栈、全部阻塞后恢复、`wfi` 前 pending 窗口，无后续周期时钟补救 |
| `irq` | 0：8 层保存值栈、上下文隔离、SIE／其他状态位保护、退出时逐层恢复；1—3：下溢／错值／溢出；4—8：线程／用户返回／硬中断／启动／idle 边界泄漏 |
| `mutex` | 0：互斥、128 次更新、两锁逆序释放、伪唤醒及 24 次协作取消回收；1—12：非法调用／所有权诊断；13：当前线程带锁退出；14：兄弟持锁时请求整体退出，持有者正常解锁后结束；15：非法回收的原子预检查 |
| `uartio` | 0：256 字节回绕、17 字节精确丢弃、提前输入、SIE=0／1、stdin 零长度／单字节、3 个读取者、伪唤醒、计算推进、24 次协作退出；1：8 次真实 UART IRQ 从 idle 恢复；2—3：无线程／硬中断读取断言 |
| `diskio` | 0：启动 SIE=0／1、4 次 SEIP pending 窗口、4 线程 128 次真实请求、锁／完成伪唤醒、缓存 miss／hit、空／重复中断及资源守恒；1：提前完成；2：32 次真实 IRQ 从 idle 恢复；3：持锁请求继续完成后协作退出；4—5：硬中断／idle 提交断言；6：trap PC、通用寄存器、栈对齐及 SPP／SPIE／SUM 恢复；7：父进程阻塞 wait 后由子进程磁盘完成推进退出 |

原 `test/uart` 裸机打印固件保留。普通设备窗口测试关闭周期时钟；需要时钟事件的用例显式设置单次触发，不靠后续周期时钟掩盖丢失唤醒。

## 2.4 用例

| 类别 | 编号与验证内容 |
|---|---|
| `fsio` | 0：共享描述符的 4 次 1536 字节系统调用，在全部 12 个 512 字节分段间强制调度，检查整次调用不交错；4 线程独立文件各 8 轮读写／关闭／复用及页数守恒 |
| `fsio` | 1：不存在／坏 ELF、9 个分配失败点、6 个映射失败点；明确覆盖新栈分配、栈映射、借用 trap 页映射及建立借用映射后的回滚；旧页表／栈／TrapContext 和页数不变，无遗留锁；同一 ELF 的修改者在读取窗口中保持阻塞 |
| `fsio` | 2—6：未持 FS 锁访问缓存、磁盘锁→FS 反向加锁、硬中断／运行期 idle 取得 FS 锁及递归 FS 锁断言 |
| `cancel` | 0：入睡前取消、阻塞后定向取消、不可取消等待保持阻塞、嵌套 IRQ 保存逐层恢复；取消已获唤醒的 UART 读取者和 mutex 等待者后，将字节／锁机会交给其他进程，不依赖新输入或第二次解锁 |
| `exit` | 0：UART／FS 锁等待取消，FS＋磁盘锁持有者继续完成整次 1536 字节写入；阻止新操作，首次退出码生效，文件引用和缓冲／描述符全部归还 |
| `exit` | 1：最后线程等待 FS 锁关闭文件时仍存活、不可取消；清理期间到达的退出请求正确决定最终退出码；2：同一窗口非法回收，失败前资源不变 |
| `exit` | 3：24 次退出取消／回收及页数、等待队列守恒；4：exec 建立借用 trap 映射后收到真实退出标记，先回滚再结束；5：调换两次请求的退出码，首次值保持，已经结束的线程保留原退出码 |
| `procwait` | 0：无子进程、提前退出、两个等待者竞争一个／两个子进程、伪唤醒、每个子进程只回收一次，`waittid` 未完成仍为 `-2` |
| `procwait` | 1：父进程与子进程磁盘请求都实际阻塞，idle 内等到 SEIP pending；真实 IRQ 推进子进程清理并唤醒父进程，覆盖 SIE=0／1，无时钟补救 |
| `procwait` | 2：父进程阻塞 wait 时被整体退出取消，子进程交给 PID 0；3：收养已退出孤儿后，在原父进程发布 Zombie 前已通知 PID 0；4：检查条件后、准备入睡前到达退出请求，不留等待项或 IRQ 记录 |

`mutex CASE=15` 和 `exit CASE=2` 除匹配预期断言外，还必须包含 `PREFLIGHT_UNCHANGED_PASS`。其他预期断言也按明确表达式匹配，普通 panic／超时不算通过。

2.4 新增 19 个分类用例，双配置共 38 次；完整入口在调整原有协议用例后共 116 次（`IRQ_DEBUG=1` 为 65 次，关闭为 51 次）。`io-test` 为 24 次，`lifecycle-test` 为 38 次。配对诊断关闭时，持锁、调用语境和生命周期检查仍生效。

## 正常固件回归

正常内核不带自测钩子。脚本在磁盘副本中更新现编译的用户程序，以及只用于测试的坏 ELF 文件，验证：

- 原有线程／主线程退出／容量／整体退出、shell fork／exec、文件读写和 fork 共享描述符。
- `io_test`：8 轮真实 UART 输入和文件读写，I/O 后继续返回用户态并由时钟抢占计算线程。
- `fs_thread_test`：4 个线程共享 fd 的 1536 字节写入不交错，独立文件并发读写、关闭及复用。
- `exit_io_test`：主线程整体退出时，UART 读取者和不主动 yield 的计算线程均结束；宿主不发送输入，shell 必须重新出现。
- `exec_failtest`：加载不存在／错误 ELF 后旧程序继续执行系统调用和文件读写。
- 复用同一磁盘副本重启，检查文件持久性；运行 easy-fs 主机测试，检查正常 ELF 无测试符号。

`build-config` 在临时目录执行真实 Makefile，检查 `IRQ_DEBUG` 按 `1/1/0/0/1` 切换时的对象重编译数量及诊断符号；相同配置不能冗余重编译。

## 2.5 设备框架与 UART1

```sh
make -C os device-test
make -C test/device run CASE=1 IRQ_DEBUG=1
make -C os sched-test
```

`device-test` 在 IRQ_DEBUG=1／0 各运行 14 个用例，共 28 次；`sched-test` 加入这些用例，最终共 144 次分类内核验证（开启诊断 79 次，关闭 65 次），另含双配置正常回归、持久性、easy-fs 主机测试、生产符号隔离和配置切换重编译。2.4 的 116 次覆盖继续保留，原直接驱动测试迁移到公共块接口及请求观察钩子。

| 编号 | 验证内容 |
|---|---|
| 0 | 参数、重复名称／块号、状态与失败原因查询、不支持操作、扇区越界不提交；IRQ context、重复注册、注册不使能、65／126 号源跨寄存器字使能 |
| 1 | 8 轮真实双串口：两读取者同时阻塞，先输入 UART1，确认 UART0 仍阻塞；两通道经设备写接口回传 NUL、0xff、原始 LF，宿主逐字节核对，无周期时钟补救 |
| 2 | 两实例独立溢出／回绕、伪唤醒、计算推进、24 次跨通道协作取消回收；各实例两个读取者间取消后字节机会传递，无新输入补救 |
| 3 | 启动／线程路径、SIE=0／1 下错误读写及下一请求成功，锁／描述符／等待队列守恒；模拟第二块设备和真实磁盘的相同块号独立路由与缓存命中 |
| 4 | UART1 初始化失败保持 FAILED 且 IRQ 禁用，UART0 读取和真实 easy-fs 挂载仍可用 |
| 5—6 | UART0／磁盘初始化失败，明确打印设备及原因后停止启动 |
| 7 | 真实 UART1 IRQ 无处理函数时，观察 complete 后再 panic |
| 8—9 | 硬中断读取、启动期写入 UART1 的语境断言 |
| 10—12 | 缓存读取失败、查无设备、缓存写入失败：打印设备号／扇区／错误码后 panic |
| 13 | 真实磁盘完成的 ID 被测试钩子改为无符号越界值，仍触发内部损坏 panic |

用例 0 还检查 UART0 的 LCR 保留、UART1 的 8N1／分频值 2 及 RX 中断配置。设备错误、初始化失败和非法完成均通过仅测试固件可见的注入点复现；普通生产内核不带这些入口。

UART0 继续接 stdio，UART1 接每个用例目录内的 `uart1.sock`。连接与用例均有限时，退出后关闭连接并删除 socket；UART0 日志为 `serial.log`，UART1 原始字节为 `uart1.log`，位于 `test/device/build/debug-N/case-M/`。执行环境需要允许本地 Unix socket；无须对外监听 TCP 端口。常用图形脚本保留第二个 vc，VNC 中 Ctrl-Alt-2 为 UART1，`run-vnc.sh` 已统一 `-smp 1`。

内核字符接口仅运行线程可用，零长度读写返回 0，非零读最多一个字节并可取消，写入轮询 THRE、保持原始字节、不主动调度。UART0 的 SBI 日志可能插入设备输出；不提供 TX 等待、超时、重试或物理串口波特率校准。普通磁盘失败在设备接口返回 `DEV_EIO`，缓存层仍 panic；内部完成关联损坏仍 panic。

本轮参考 `examples/nxos/src/include/base/driver.h`、`io/driver.c`、`include/base/irq.h`、`io/irq.c`、`io/block.c` 和 `platform/qemu_riscv64/drivers/direct_uart.c`。对应上游文件头为 Apache-2.0；本轮独立实现静态实例／操作集、IRQ context 和块访问分层，未直接复制源代码，也未移植动态设备树、共享 IRQ、VFS、TTY 或完整驱动树。

## 隔离、日志与边界

`common` 从实际内核 Makefile 的 dry-run 获取编译命令，使用 `TIMEROS_SCHED_SELFTEST` 链接辅助代码。测试采用 PID 0 控制进程、非零 PID 工作进程及完整页表／用户栈／trap 页／内核栈；真实调用 `__switch`，不绕过生产回收检查。FS／退出／进程等待套件在独立磁盘副本上挂载文件系统，其余套件仍使用空白测试磁盘。

全部 QEMU 固定单核，使用独立 pflash 和磁盘。日志位于 `test/类别/build/debug-N/case-M/serial.log`，正常回归及重启日志位于 `test/sched/build/debug-N/regression`。可用 `QEMU` 环境变量指定兼容的 QEMU。宿主为每个用例设置超时，只有完整 PASS 或预期断言匹配才通过。

全局 FS 锁保证整次文件读写及 ELF 读取窗口的串行访问，不提供跨系统调用事务或掉电恢复。已开始操作完成后才响应退出；最终文件关闭和在途磁盘等待不可取消。2.5 将普通设备请求错误改为设备接口返回，缓存层与内部损坏仍 panic；不新增设备超时、重试或恢复接口。

2026-11-28 最终验收通过：完整入口共 116 次分类内核验证、两配置正常固件回归、重启持久性、easy-fs 主机测试、符号隔离和配置重编译检查；补充的 exec 栈／借用 trap 页失败注入也已在两配置复验通过（各 9 个分配、6 个映射失败点及 11 个 ELF 读取窗口）。本轮完整日志及补充结果位于 `test/sched/build/2.4-validation.log`；2.3 历史汇总保留在 `test/sched/build/2.3-validation.log`。

2026-11-28 2.5 完整验收通过：`make -C os sched-test` 共 144 次分类内核验证（79／65），双配置正常固件、重启持久性、easy-fs 主机测试、测试符号隔离及配置重编译全部通过。汇总日志：`test/sched/build/2.5-validation.log`；生产 `output/fw/fw.bin` 和 `output/disk/fs.img` 的 SHA-256 前后相同。新增板级／设备／IRQ／UART／VirtIO 单元另以 `-Wall -Wextra -Werror` 编译通过。

## FDT 与平台驱动匹配

```sh
make -C os dt-test                 # 宿主解析、同 ELF DTB 矩阵、正常固件演示
make -C os dt-demo                 # 正常固件多 DTB 演示和启动／存储开销采样
make -C os sched-test              # 完整双 IRQ 配置汇总
make -C os sched-test-config       # 单独验证分类测试和双 IRQ 配置正常回归
```

`dt-test` 覆盖 37 个宿主解析／匹配场景，以及 IRQ_DEBUG=1／0 各 13 个
QEMU 场景：默认、禁用 UART1、节点重排／别名交换、未知节点、UART1 probe
失败，以及八个明确停止启动的故障。宿主测试使用生产 `dt.c`／`platform.c`，
包括损坏 DTB、1／2 cell、深度／容量、重复／无效 phandle、资源重叠和 context。

同 ELF 矩阵主动覆盖 `0x82000000` 原 DTB 地址，再验证节点查询、启动／线程
磁盘访问、easy-fs 和真实双 UART 的 NUL／0xff／LF 收发。失败用例必须匹配
`panic: board preparation failed`，并检查未进入设备 probe；超时不算成功。
正常内核额外以四份 DTB 启动 shell 并运行 `filetest_simple`，保留 ELF／bin 哈希。

既有 144 次分类覆盖统一使用设备树，包含 IRQ_DEBUG=1／0，以及双配置
正常回归、持久性和生产符号隔离。5 步配置检查验证相同配置不重编译、
切换 IRQ_DEBUG 时完整重编译，并确认两种配置均包含设备树解析及平台准备
符号。测试不会替换生产固件或磁盘。

新日志位置：

- 既有分类：`test/类别/build/debug-M/case-K/`。
- 正常回归：`test/sched/build/debug-M/regression/`。
- DT 宿主：`test/dt/build/host/`。
- DT 矩阵：`test/dt/build/debug-M/matrix/`，含 `hashes.json`、各 DTB 和串口日志。
- 正常演示：`test/dt/build/debug-M/production-demo/`。
- 开销采样：`test/dt/build/debug-M/boot-metrics.json`，设备树路径三次启动，原始日志位于同目录的 `metrics/`。

采样计时从 hello 输出后、资源准备开始，到设备初始化结束，包含 SBI 诊断
打印，使用 QEMU 的 10 MHz timebase。它是该配置下的启动观测，不能当作纯
解析器耗时或真实硬件性能结论。`get_time_us()` 的旧命名不参与换算。
