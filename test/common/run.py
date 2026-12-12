#!/usr/bin/env python3
"""Build isolated kernels from the real Makefile commands and run on quard-star.

No dependencies beyond Python, make, host gcc, and the existing cross tools/QEMU.
The production output/ images and in-tree objects are never modified.
"""
import argparse
import os
from pathlib import Path
import selectors
import socket
import shlex
import shutil
import subprocess
import tempfile
import time

BOARD = Path(__file__).resolve().parents[2]
KERNEL = BOARD / "os"
COMMON = Path(__file__).resolve().parent
ENV = dict(os.environ, PATH=str(BOARD.parent / "toolchain/bin") + os.pathsep + os.environ["PATH"])
CASES = {
    "device": {
        0: None, 1: None, 2: None, 3: None, 4: None,
        5: "panic: required device initialization failed",
        6: "panic: required device initialization failed",
        7: "panic: unexpected PLIC IRQ",
        8: "assert(!in_hard_interrupt()) failed",
        9: "assert(self && self->task_state == Running) failed",
        10: "panic: block cache I/O failed",
        11: "panic: block cache I/O failed",
        12: "panic: block cache I/O failed",
        13: "panic: virtio_disk_intr status",
    },
    "procwait": {0: None, 1: None, 2: None, 3: None, 4: None},
    "exit": {0: None, 1: None, 2: "assert(p->zombie && p->cleanup_done && p->live_threads == 0) failed", 3: None, 4: None, 5: None},
    "cancel": {0: None},
    "fsio": {
        0: None, 1: None,
        2: "assert(fs_mutex.owner == current_thread() && fs_mutex.held) failed",
        3: "assert(self->held_count == 0) failed",
        4: "assert(sync_initialized && !in_hard_interrupt()) failed",
        5: "assert(!scheduler_is_started() && !boot_lock_held) failed",
        6: "assert(self->held_count == 0) failed",
    },
    "uartio": {
        0: None, 1: None,
        2: "assert(self && self->task_state == Running) failed",
        3: "assert(!in_hard_interrupt()) failed",
    },
    "diskio": {
        0: None, 1: None, 2: None,
        3: None,
        4: "assert(!in_hard_interrupt()) failed",
        5: "assert(self || !scheduler_is_started()) failed",
        6: None, 7: None,
    },
    "sched": {0: None, 1: "assert(!in_hard_interrupt()) failed"},
    "waitqueue": {
        0: None, 1: "assert(!intr_get()) failed",
        2: "assert(q && q->head.next && q->head.prev) failed",
        3: "assert(t && t->task_state == Running) failed",
        4: "assert(q && q->head.next && q->head.prev) failed",
        5: "assert(!in_hard_interrupt()) failed",
    },
    "idle": {0: None},
    "irq": {
        0: None,
        1: "assert(state->depth > 0) failed",
        2: "assert(state->saved[state->depth - 1] == sie) failed",
        3: "assert(state->depth < IRQ_SAVE_DEPTH) failed",
        4: "assert(t->irq_state.depth == 0) failed",
        5: "assert(t->irq_state.depth == 0) failed",
        6: "assert(hardirq_state.depth == 0) failed",
        7: "assert(state->depth == 0) failed",
        8: "assert(state->depth == 0) failed",
    },
    "mutex": {
        0: None,
        1: "assert(m && m->queue.head.next && m->queue.head.prev) failed",
        2: "assert(m && m->queue.head.next && m->queue.head.prev) failed",
        3: "assert(m->owner != self) failed",
        4: "assert(self->held_count < 2) failed",
        5: "assert(self->held_locks[self->held_count - 1] == m) failed",
        6: "assert(m->held && m->owner == self) failed",
        7: "assert(m->held && m->owner == self) failed",
        8: "assert(m->held && m->owner == self) failed",
        9: "assert(self && self->task_state == Running) failed",
        10: "assert(self && self->task_state == Running) failed",
        11: "assert(!in_hard_interrupt()) failed",
        12: "assert(!in_hard_interrupt()) failed",
        13: "assert(t->held_count == 0) failed",
        14: None,
        15: "assert(t->held_count == 0) failed",
    },
}


def command(args, cwd=KERNEL):
    subprocess.run([str(a) for a in args], cwd=cwd, env=ENV, check=True,
                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def build_kernel(directory, suite=None, case=0, irq_debug=1):
    directory.mkdir(parents=True, exist_ok=True)
    dry = subprocess.check_output(["make", "-Bns", f"IRQ_DEBUG={irq_debug}", "os.elf"], cwd=KERNEL, env=ENV, text=True)
    extra = ["-DTIMEROS_SCHED_SELFTEST", f"-DSELFTEST_CASE={case}", f"-I{COMMON}"] if suite else []
    if suite == "device":
        extra.append("-DTIMEROS_DEVICE_SELFTEST")
    objects = []
    for line in dry.splitlines():
        args = shlex.split(line)
        if "-c" not in args or not args[0].endswith("gcc"):
            continue
        obj_index = args.index("-o") + 1
        obj = directory / Path(args[obj_index]).name
        args[obj_index] = str(obj)
        command([*args, *extra])
        objects.append(obj)
    if not objects:
        raise RuntimeError("No kernel compilation commands found in Makefile dry run")
    extra_sources = [(COMMON / "selftest.c", "selftest.o"),
                     (BOARD / "test" / str(suite) / f"{suite}_test.c", "suite.o")] if suite else []
    if suite == "diskio":
        extra_sources.append((BOARD / "test/diskio/trap_probe.S", "trap_probe.o"))
    for source, name in extra_sources:
        obj = directory / name
        command(["riscv64-unknown-elf-gcc", "-nostdlib", "-fno-builtin", "-mcmodel=medany",
                 "-g", "-Wall", "-Wextra", "-Werror", "-Iinclude",
                 f"-DTIMEROS_IRQ_DEBUG={irq_debug}", *extra, "-c", source, "-o", obj])
        objects.append(obj)
    elf = directory / "kernel.elf"
    command(["riscv64-unknown-elf-gcc", "-nostdlib", "-mcmodel=medany", "-g", "-T", "os.ld",
             f"-Wl,-Map={directory / 'kernel.map'}", "-o", elf, *objects])
    binary = directory / "kernel.bin"
    command(["riscv64-unknown-elf-objcopy", "-O", "binary", elf, binary])
    data = binary.read_bytes()
    if len(data) > 6 * 1024 * 1024:
        raise RuntimeError("Kernel exceeds boot loader's 6 MiB copy window")
    # Rebuild the tiny first-stage loader into the isolated case directory.
    boot_obj = directory / "boot.o"
    command(["riscv64-unknown-elf-gcc", "-x", "assembler-with-cpp", "-c", BOARD / "boot/start.s", "-o", boot_obj])
    boot_elf = directory / "boot.elf"
    command(["riscv64-unknown-elf-gcc", "-nostartfiles", "-T", BOARD / "boot/boot.lds", "-Wl,--gc-sections", boot_obj, "-o", boot_elf])
    boot_bin = directory / "boot.bin"
    command(["riscv64-unknown-elf-objcopy", "-O", "binary", boot_elf, boot_bin])
    dtb = directory / "kernel.dtb"
    command(["dtc", "-I", "dts", "-O", "dtb", "-o", dtb, BOARD / "dts/quard_star_kernel.dts"])
    sbi_dtb = directory / "sbi.dtb"
    command(["dtc", "-I", "dts", "-O", "dtb", "-o", sbi_dtb, BOARD / "dts/quard_star_sbi.dts"])
    if sbi_dtb.stat().st_size > 512 * 1024 or dtb.stat().st_size > 64 * 1024:
        raise RuntimeError("Device tree exceeds its firmware/kernel storage limit")
    firmware = directory / "fw.bin"
    shutil.copyfile(BOARD / "output/fw/fw.bin", firmware)
    with firmware.open("r+b") as f:
        f.seek(0)
        f.write(boot_bin.read_bytes())
        f.seek(512 * 1024)
        f.write(bytes(512 * 1024))
        f.seek(512 * 1024)
        f.write(sbi_dtb.read_bytes())
        f.seek(1024 * 1024)
        f.write(bytes(512 * 1024))
        f.seek(1024 * 1024)
        f.write(dtb.read_bytes())
        f.seek(8 * 1024 * 1024)
        f.write(bytes(6 * 1024 * 1024))
        f.seek(8 * 1024 * 1024)
        f.write(data)
    if not suite:
        symbols = subprocess.check_output(["riscv64-unknown-elf-nm", str(elf)], env=ENV, text=True)
        if any(name in symbols for name in ("selftest_", "test_starts", "test_thread_start", "test_assert_action",
                                            "test_disk_submit_action", "test_disk_boot_wait_action", "test_fs_", "test_exec_",
                                            "test_alloc_", "test_map_", "test_wait_", "test_reparent_action",
                                            "test_device_", "test_irq_complete_action", "test_disk_status_error", "test_disk_invalid_id")):
            raise RuntimeError("Selftest symbols leaked into production kernel")
    return firmware


class Guest:
    def __init__(self, firmware, disk, log, uart1_path=None):
        self.uart1_socket = None
        self.uart1_output = bytearray()
        self.raw_output = bytearray()
        self.uart1_path = uart1_path
        serial1 = ["-serial", "null"]
        if uart1_path:
            serial1 = ["-chardev", f"socket,id=uart1,path={uart1_path},server=on,wait=off",
                       "-serial", "chardev:uart1"]
        qemu = os.environ.get("QEMU", str(BOARD / "output/qemu/bin/qemu-system-riscv64"))
        self.proc = subprocess.Popen([
            qemu, "-M", "quard-star", "-m", "1G", "-smp", "1", "-bios", "none",
            "-display", "none", "-monitor", "none", "-serial", "stdio", *serial1,
            "-serial", "null", "-global", "virtio-mmio.force-legacy=true",
            "-drive", f"if=pflash,bus=0,unit=0,format=raw,file={firmware}",
            "-drive", f"file={disk},if=none,format=raw,id=x0",
            "-device", "virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0",
        ], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.selector = selectors.DefaultSelector()
        self.selector.register(self.proc.stdout, selectors.EVENT_READ)
        self.output = ""
        self.log = log
        if uart1_path:
            self.uart1_socket = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            deadline = time.monotonic() + 5
            try:
                while True:
                    try:
                        self.uart1_socket.connect(str(uart1_path))
                        break
                    except (FileNotFoundError, ConnectionRefusedError):
                        if time.monotonic() >= deadline or self.proc.poll() is not None:
                            raise RuntimeError("UART1 socket did not become available")
                        time.sleep(0.01)
                self.selector.register(self.uart1_socket, selectors.EVENT_READ)
            except BaseException:
                self.close()
                raise

    def pump(self, timeout):
        for key, _ in self.selector.select(timeout):
            chunk = os.read(key.fd, 65536)
            if not chunk:
                raise RuntimeError(f"QEMU channel closed ({self.proc.poll()}):\n{self.output[-2500:]}")
            if key.fileobj is self.proc.stdout:
                self.raw_output.extend(chunk)
                self.output += chunk.decode(errors="replace")
            else:
                self.uart1_output.extend(chunk)

    def uart1_until(self, marker, timeout=5):
        deadline = time.monotonic() + timeout
        while marker not in self.uart1_output:
            if time.monotonic() >= deadline:
                raise RuntimeError(f"UART1 timeout waiting for {marker!r}: {self.uart1_output!r}")
            self.pump(0.1)

    def until(self, marker, timeout=15, start=0, expected_assert=False):
        deadline = time.monotonic() + timeout
        while True:
            output = self.output[start:]
            complete = output.rsplit("\n", 1)[0] if "\n" in output else ""
            if not expected_assert and any(s in complete for s in ("panic:", "assert(", "SELFTEST_FAIL", "_FAIL")):
                raise RuntimeError(f"Guest failure waiting for {marker!r}:\n{output[-2500:]}")
            if marker in output:
                return
            if time.monotonic() >= deadline:
                raise RuntimeError(f"Guest timeout waiting for {marker!r}:\n{output[-2500:]}")
            self.pump(min(0.1, max(0, deadline - time.monotonic())))

    def send(self, text):
        self.proc.stdin.write(text.encode())
        self.proc.stdin.flush()

    def close(self):
        if self.proc.poll() is None:
            self.proc.terminate()
        try:
            self.proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
        self.selector.close()
        self.proc.stdin.close()
        self.proc.stdout.close()
        self.log.write_text(self.output)
        if self.uart1_socket:
            self.uart1_socket.close()
            self.log.with_name("uart1.log").write_bytes(self.uart1_output)
        if self.uart1_path:
            self.uart1_path.unlink(missing_ok=True)


def run_case(suite, case, irq_debug=1):
    directory = BOARD / "test" / suite / "build" / f"debug-{irq_debug}" / f"case-{case}"
    firmware = build_kernel(directory, suite, case, irq_debug)
    disk = directory / "disk.img"
    with disk.open("wb") as f:
        f.truncate(1024 * 1024)
    if suite in ("fsio", "exit", "procwait") or (suite == "device" and case == 4):
        disk = prepare_fs_disk(directory)
    guest = Guest(firmware, disk, directory / "serial.log",
                  directory / "uart1.sock" if suite == "device" else None)
    expected = CASES[suite][case]
    try:
        if suite == "device" and case == 1:
            for step in range(8):
                guest.until(f"DEVICE_INPUT_READY round={step}\r\n")
                guest.uart1_socket.sendall(bytes([ord("a") + step]))
                guest.until(f"DEVICE_UART1_ONLY round={step}\r\n")
                guest.send(chr(ord("A") + step))
            guest.uart1_until(b"UART1_TX:\x00\xff\nEND1\n" * 8)
        if suite == "device" and case == 7:
            guest.until("DEVICE_UNKNOWN_IRQ_READY\r\n")
            guest.uart1_socket.sendall(b"!")
        if suite == "uartio" and case == 1:
            for step in range(8):
                guest.until(f"UARTIO_INPUT_READY round={step}\r\n")
                guest.send(chr(ord("Q") + step))
        guest.until(expected or f"SELFTEST_PASS case={case}", expected_assert=bool(expected))
        if suite == "device":
            if case == 1:
                if guest.raw_output.count(b"UART0_TX:\x00\xff\nEND0\n") != 8:
                    raise RuntimeError("UART0 raw device TX mismatch (including NUL/newline)")
                if guest.uart1_output != b"UART1_TX:\x00\xff\nEND1\n" * 8:
                    raise RuntimeError("UART1 raw device TX mismatch")
            if case in (5, 6):
                name = "uart0" if case == 5 else "virtio0"
                if f"device {name} initialization failed: -7" not in guest.output:
                    raise RuntimeError("Required-device failure cause missing")
            if case == 7 and "IRQ_COMPLETE_BEFORE_PANIC_PASS id=11" not in guest.output:
                raise RuntimeError("Unknown IRQ did not complete before panic")
            if case in (10, 11, 12) and "block I/O failed: dev=" not in guest.output:
                raise RuntimeError("Cache failure diagnostic missing")
        preflight_case = (suite == "mutex" and case == 15) or (suite == "exit" and case == 2)
        if preflight_case and "PREFLIGHT_UNCHANGED_PASS" not in guest.output:
            raise RuntimeError("Lifecycle failure did not verify atomic preflight")
    finally:
        guest.close()
    print(f"PASS {suite} debug={irq_debug} case={case}" + (" (expected assertion)" if expected else ""), flush=True)


def prepare_fs_disk(directory):
    user_dir = directory / "user"
    user_dir.mkdir(exist_ok=True)
    dry = subprocess.check_output(["make", "-Bns", "all"], cwd=KERNEL / "user", env=ENV, text=True)
    for line in dry.splitlines():
        args = shlex.split(line)
        if args and args[0].endswith("gcc"):
            i = args.index("-o") + 1
            args[i] = str(user_dir / Path(args[i]).name)
            command(args, cwd=KERNEL / "user")
    mkfs = directory / "mkfs"
    command(["gcc", "-std=c11", "-Iinclude", "tools/mkfs.c", "src/easyfs.c", "-o", mkfs])
    disk = directory / "fs.img"
    shutil.copyfile(BOARD / "output/disk/fs.img", disk)
    (user_dir / "badelf").write_bytes(b"BAD" + bytes(125))
    command([mkfs, disk, user_dir])
    return disk


def regression(irq_debug=1):
    directory = BOARD / f"test/sched/build/debug-{irq_debug}/regression"
    firmware = build_kernel(directory, irq_debug=irq_debug)
    disk = prepare_fs_disk(directory)
    guest = Guest(firmware, disk, directory / "serial.log")
    tests = [
        ("thread_test", "THREAD_TEST_PASS"),
        ("thread_main_exit", "MAIN_EXIT_PASS"),
        ("thread_capacity_test", "CAPACITY_TEST_PASS"),
        ("thread_process_exit", "PROCESS_EXIT_START"),
        ("filetest_simple", "file_test passed!"),
        ("filetest_fd", "fd test passed!"),
        ("io_test", "IO_USER_PASS"),
        ("fs_thread_test", "FS_THREAD_PASS"),
        ("exit_io_test", "EXIT_IO_REQUEST"),
        ("exec_failtest", "EXEC_ROLLBACK_PASS"),
        ("xec", "exit!!!!!!!!!!!!!!!!"),
    ]
    try:
        guest.until(">> ")
        for program, marker in tests:
            start = len(guest.output)
            guest.send(program + "\r")
            if program == "io_test":
                for step in range(8):
                    guest.until(f"IO_USER_INPUT_READY round={step}", start=start)
                    guest.send(chr(ord("a") + step))
            guest.until(marker, start=start)
            guest.until(">> ", start=start)
            print(f"PASS regression {program}", flush=True)
    finally:
        guest.close()
    # Same isolated disk, a fresh boot: verify actual persistence.
    guest = Guest(firmware, disk, directory / "reboot.log")
    try:
        guest.until(">> ")
        start = len(guest.output)
        guest.send("filetest_persist\r")
        guest.until("persistent file passed!", start=start)
        guest.until(">> ", start=start)
    finally:
        guest.close()
    host_test = directory / "easyfs-test"
    command(["gcc", "-std=c11", "-Iinclude", "tools/test_easyfs.c", "src/easyfs.c", "-o", host_test])
    command([host_test])
    print("PASS regression reboot persistence, easy-fs host test, production symbol isolation", flush=True)


def build_config_regression():
    # Compile with the real Makefile, but no fs-image/firmware and no in-tree
    # objects. Source/header symlinks are read only during compilation.
    with tempfile.TemporaryDirectory(prefix="quard-star-irq-config-") as temp:
        directory = Path(temp)
        for name in ("src", "lib", "include"):
            (directory / name).symlink_to(KERNEL / name, target_is_directory=True)
        for name in ("Makefile", "os.ld"):
            shutil.copyfile(KERNEL / name, directory / name)
        configs = (1, 1, 0, 0, 1)
        previous = None
        for irq in configs:
            args = ["make", "--no-print-directory", f"IRQ_DEBUG={irq}", "os.elf"]
            dry = subprocess.check_output(["make", "-Bns", f"IRQ_DEBUG={irq}", "os.elf"], cwd=directory, env=ENV, text=True)
            expected_count = sum(" -c " in line and "gcc " in line for line in dry.splitlines())
            output = subprocess.check_output(args, cwd=directory, env=ENV, stderr=subprocess.STDOUT, text=True)
            commands = [shlex.split(line) for line in output.splitlines()]
            compiled = sum(bool(a) and a[0].endswith("gcc") and "-c" in a for a in commands)
            expected = 0 if previous == irq else expected_count
            if not expected_count or compiled != expected:
                raise RuntimeError(f"IRQ_DEBUG={irq}: compiled={compiled}, expected={expected}")
            symbols = subprocess.check_output(["riscv64-unknown-elf-nm", str(directory / "os.elf")], env=ENV, text=True)
            if ("irq_task_context" in symbols) != bool(irq) or not all(
                name in symbols for name in ("board_prepare", "dt_load", "platform_prepare")
            ):
                raise RuntimeError("Configuration object/symbol isolation failed")
            previous = irq
    print("PASS build-config: IRQ_DEBUG 5-step recompilation and device-tree symbol checks", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", choices=[*CASES, "regression", "build-config"])
    parser.add_argument("case", nargs="?", type=int)
    parser.add_argument("--irq-debug", type=int, choices=[0, 1], default=1)
    args = parser.parse_args()
    if args.suite == "build-config":
        build_config_regression()
    elif args.suite == "regression":
        regression(args.irq_debug)
    else:
        cases = [args.case] if args.case is not None else (
            {0: None} if args.suite == "irq" and not args.irq_debug else CASES[args.suite])
        if args.suite == "irq" and not args.irq_debug and args.case not in (None, 0):
            parser.error("IRQ pairing assertion cases require IRQ_DEBUG=1")
        for case in cases:
            if case not in CASES[args.suite]:
                parser.error(f"Unknown case {case} for {args.suite}")
            run_case(args.suite, case, args.irq_debug)


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as exc:
        for output in (exc.stdout, exc.stderr):
            if output:
                print(output.decode(errors="replace") if isinstance(output, bytes) else output)
        raise SystemExit(f"Command failed: {shlex.join(map(str, exc.cmd))}")
