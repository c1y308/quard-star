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
ENV = dict(os.environ, PATH=str(BOARD.parent / "toolchain/bin") + os.pathsep + os.environ["PATH"])


def command(args, cwd=KERNEL):
    subprocess.run([str(a) for a in args], cwd=cwd, env=ENV, check=True,
                   stdout=subprocess.PIPE)


def stage_sources(stage):
    for name in ("src", "lib", "include", "user", "tools"):
        link = stage / name
        if not link.is_symlink():
            link.symlink_to(KERNEL / name, target_is_directory=True)
    for name in ("Makefile", "os.ld"):
        shutil.copyfile(KERNEL / name, stage / name)


def build_kernel(directory, irq_debug=1):
    directory.mkdir(parents=True, exist_ok=True)
    stage = directory / "kernel-build"
    stage.mkdir(exist_ok=True)
    stage_sources(stage)
    command(["make", "-j8", "-B", f"IRQ_DEBUG={irq_debug}", f"BIN_DIR={stage / 'bin'}",
             "os.elf"], cwd=stage)
    binary = directory / "kernel.bin"
    for suffix in ("elf", "bin", "map"):
        shutil.copyfile(stage / f"os.{suffix}", directory / f"kernel.{suffix}")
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
    command(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", dtb, BOARD / "dts/quard_star_kernel.dts"])
    sbi_dtb = directory / "sbi.dtb"
    command(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", sbi_dtb, BOARD / "dts/quard_star_sbi.dts"])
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
    return firmware


class Guest:
    def __init__(self, firmware, log, uart1_path=None):
        self.uart1_socket = None
        self.uart1_output = bytearray()
        self.uart1_path = uart1_path
        serial1 = ["-serial", "null"]
        if uart1_path:
            serial1 = ["-chardev", f"socket,id=uart1,path={uart1_path},server=on,wait=off",
                       "-serial", "chardev:uart1"]
        qemu = os.environ.get("QEMU", str(BOARD / "output/qemu/bin/qemu-system-riscv64"))
        self.proc = subprocess.Popen([
            qemu, "-M", "quard-star", "-m", "1G", "-smp", "1", "-bios", "none",
            "-display", "none", "-monitor", "none", "-serial", "stdio", *serial1,
            "-serial", "null",
            "-drive", f"if=pflash,bus=0,unit=0,format=raw,file={firmware}",
        ], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.selector = selectors.DefaultSelector()
        self.selector.register(self.proc.stdout, selectors.EVENT_READ)
        self.output = ""
        self.log = log
        if uart1_path:
            channel = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            self.uart1_socket = channel
            deadline = time.monotonic() + 5
            try:
                while True:
                    try:
                        channel.connect(str(uart1_path))
                        break
                    except (FileNotFoundError, ConnectionRefusedError):
                        if time.monotonic() >= deadline or self.proc.poll() is not None:
                            raise RuntimeError("UART1 socket did not become available")
                        time.sleep(0.01)
                self.selector.register(channel, selectors.EVENT_READ)
            except BaseException:
                self.close()
                raise

    def pump(self, timeout):
        for key, _ in self.selector.select(timeout):
            chunk = os.read(key.fd, 65536)
            if not chunk:
                raise RuntimeError(f"QEMU channel closed ({self.proc.poll()}):\n{self.output[-2500:]}")
            if key.fileobj is self.proc.stdout:
                self.output += chunk.decode(errors="replace")
            elif key.fileobj is self.uart1_socket:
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
            if not expected_assert and any(s in complete for s in ("panic:", "assert(", "_FAIL")):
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


def regression(irq_debug=1):
    directory = BOARD / f"test/common/build/debug-{irq_debug}/regression"
    firmware = build_kernel(directory, irq_debug=irq_debug)
    guest = Guest(firmware, directory / "serial.log", directory / "uart1.sock")
    tests = [
        ("thread_test", "THREAD_TEST_PASS"),
        ("thread_main_exit", "MAIN_EXIT_PASS"),
        ("thread_capacity_test", "CAPACITY_TEST_PASS"),
        ("thread_process_exit", "PROCESS_EXIT_START"),
        ("fd_test", "FD_TEST_PASS"),
        ("io_test", "IO_USER_PASS"),
        ("uart_test", "UART_TEST_PASS"),
        ("nonblock_test", "NONBLOCK_TEST_PASS"),
        ("poll_test", "POLL_TEST_PASS"),
        ("uart_echo", "UART_ECHO_PASS"),
        ("exit_io_test", "EXIT_IO_REQUEST"),
        ("exec_failtest", "EXEC_ROLLBACK_PASS"),
        ("xec", "exit!!!!!!!!!!!!!!!!"),
    ]
    try:
        guest.until(">> ")
        for program, marker in tests:
            start = len(guest.output)
            guest.send(program + "\r")
            if program == "fd_test":
                guest.until("FD_CHILD_PASS", start=start)
            if program == "uart_test":
                guest.until("UART_READ_READY", start=start)
                guest.uart1_socket.sendall(b"Z")
                guest.uart1_until(b"Z")
            if program == "nonblock_test":
                guest.uart1_until(bytes(range(256)))
            if program == "poll_test":
                guest.until("POLL_READY", start=start)
                guest.uart1_socket.sendall(b"P")
                guest.until("POLLIN fd=3 byte=P", start=start)
            if program == "uart_echo":
                guest.until("UART_ECHO_READY", start=start)
                payload = b"echo:\x00\xff\n" * 16
                guest.uart1_socket.sendall(payload)
                guest.uart1_until(payload)
                guest.send("q")
            if program == "io_test":
                for step in range(8):
                    guest.until(f"IO_USER_INPUT_READY round={step}", start=start)
                    guest.send(chr(ord("a") + step))
            guest.until(marker, start=start)
            guest.until(">> ", start=start)
            print(f"PASS regression {program}", flush=True)
    finally:
        guest.close()


def build_config_regression():
    # Count compiler commands even when the parent make runs in silent mode.
    env = ENV.copy()
    for name in ("MAKEFLAGS", "MFLAGS", "GNUMAKEFLAGS"):
        env.pop(name, None)
    with tempfile.TemporaryDirectory(prefix="quard-star-irq-config-") as temp:
        directory = Path(temp)
        stage_sources(directory)
        configs = (1, 1, 0, 0, 1)
        previous = None
        for irq in configs:
            args = ["make", "BIN_DIR=" + str(directory / "bin"), "--no-print-directory", f"IRQ_DEBUG={irq}", "os.elf"]
            dry = subprocess.check_output(["make", "-Bns", "BIN_DIR=" + str(directory / "bin"), f"IRQ_DEBUG={irq}", "os.elf"], cwd=directory, env=env, text=True)
            expected_count = sum(" -c " in line and "gcc " in line for line in dry.splitlines())
            output = subprocess.check_output(args, cwd=directory, env=env, stderr=subprocess.STDOUT, text=True)
            commands = [shlex.split(line) for line in output.splitlines()]
            compiled = sum(bool(a) and a[0].endswith("gcc") and "-c" in a for a in commands)
            expected = 0 if previous == irq else expected_count
            if not expected_count or compiled != expected:
                raise RuntimeError(f"IRQ_DEBUG={irq}: compiled={compiled}, expected={expected}")
            symbols = subprocess.check_output(["riscv64-unknown-elf-nm", str(directory / "os.elf")], env=env, text=True)
            if ("irq_task_context" in symbols) != bool(irq) or not all(
                name in symbols for name in ("board_prepare", "dt_load", "platform_prepare")
            ):
                raise RuntimeError("Configuration object/symbol isolation failed")
            previous = irq
    print("PASS build-config: IRQ_DEBUG 5-step recompilation and device-tree symbol checks", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", choices=["regression", "build-config"])
    parser.add_argument("--irq-debug", type=int, choices=[0, 1], default=1)
    args = parser.parse_args()
    if args.suite == "build-config":
        build_config_regression()
    else:
        regression(args.irq_debug)


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as exc:
        for output in (exc.stdout, exc.stderr):
            if output:
                print(output.decode(errors="replace") if isinstance(output, bytes) else output)
        raise SystemExit(f"Command failed: {shlex.join(map(str, exc.cmd))}")
