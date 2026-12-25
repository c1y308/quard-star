# TimerOS 测试指南

在仓库根目录执行 `make -C os test`，依次运行用户态回归、设备树测试和构建配置切换检查。
运行前需已通过 `./build.sh --rebuild-qemu` 构建板级 QEMU 和固件，并具备 Python 3、宿主 GCC、dtc、RISC-V 交叉工具链和本地 Unix 套接字支持。

| 命令 | 验证内容 |
|---|---|
| `make -C os regression` | 分别启用和关闭 IRQ_DEBUG，通过正式内核 Shell 运行 13 个用户程序，覆盖线程、文件描述符、串口、poll 和进程退出等路径 |
| `make -C os dt-test` | 宿主设备树解析、两种 IRQ_DEBUG 配置下的正常启动与错误设备树检查 |
| `make -C os dt-demo` | 用同一内核切换设备树，记录内核大小、哈希和启动耗时 |
| `python3 test/common/run.py build-config` | 按 1 → 1 → 0 → 0 → 1 切换 IRQ_DEBUG，检查按需重编译和符号 |
| `make -C test/uart run` | 独立运行裸机串口示例，不启动 TimerOS |

单独验证一种配置时可运行 `python3 test/common/run.py regression --irq-debug 0`。
测试在独立目录构建内核并使用固件副本，用户态日志位于 `test/common/build/debug-<0或1>/regression/`，
设备树结果位于 `test/dt/build/current/`。
