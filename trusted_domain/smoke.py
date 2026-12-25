"""Headless regression test for the production Quard Star firmware."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def boot(tmp, duration):
    uart0, uart1, uart2 = [tmp / f"uart{i}" for i in range(3)]
    cmd = [ROOT / "output/qemu/bin/qemu-system-riscv64", "-M", "quard-star",
           "-m", "1G", "-smp", "8", "-bios", "none", "-display", "none",
           "-drive", f"if=pflash,bus=0,unit=0,format=raw,file={tmp}/fw.bin",
           "-monitor", "none", "-parallel", "none", "-serial", f"pipe:{uart0}",
           "-serial", f"pipe:{uart1}", "-serial", f"file:{uart2}"]
    with subprocess.Popen(cmd) as proc:
        try:
            def wait_for(path, token, timeout=10):
                end = time.monotonic() + timeout
                while time.monotonic() < end and proc.poll() is None:
                    if path.exists() and token in path.read_bytes():
                        return
                    time.sleep(0.02)
                raise RuntimeError(f"{path.name} missing {token!r}")

            console = uart0.with_suffix(".out")
            wait_for(console, b"Timer os user shell")
            wait_for(uart2, b"[FreeRTOS] Tick preemption OK")
            wait_for(uart2, b"[task3] receive 1")
            wait_for(uart2, b"[task3] receive 2")
            with uart0.with_suffix(".in").open("wb", buffering=0) as tx:
                tx.write(b"uart_test\r")
            wait_for(console, b"UART_READ_READY")
            with uart1.with_suffix(".in").open("wb", buffering=0) as tx:
                tx.write(b"Q")
            wait_for(uart1.with_suffix(".out"), b"Q")
            wait_for(console, b"UART_TEST_PASS bytes=1")
            wait_for(console, b"child proc exit:")  # sys_waitpid returns the child PID
            time.sleep(duration)
            log = uart2.read_bytes()
            if proc.poll() is not None or b"ERROR" in log or b"panic" in console.read_bytes().lower():
                raise RuntimeError("firmware failed")
            for i in (1, 2):
                sent = log.count(f"[task{i}] send {i}".encode())
                received = log.count(f"[task3] receive {i}".encode())
                if received < max(1, duration - 1) or sent - received not in (0, 1):
                    raise RuntimeError(f"task{i}: sent={sent}, received={received}")
                print(f"task{i}: sent={sent}, received={received}", flush=True)
        except Exception:
            for path in (uart0.with_suffix(".out"), uart2):
                if path.exists():
                    print(path.read_bytes()[-1200:].decode(errors="replace"))
            raise
        finally:
            proc.terminate()


if __name__ == "__main__":
    for index in range(5):
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            shutil.copyfile(ROOT / "output/fw/fw.bin", tmp / "fw.bin")
            for port in (0, 1):
                os.mkfifo(tmp / f"uart{port}.in")
                (tmp / f"uart{port}.out").touch()
            boot(tmp, 60 if index == 4 else 0)
            print(f"Boot {index + 1} passed", flush=True)
