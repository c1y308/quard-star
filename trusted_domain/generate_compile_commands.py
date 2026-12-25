"""Generate clangd commands using the trusted firmware Makefile's flags."""
import json
from pathlib import Path
import shutil
import subprocess
import sys


def main():
    root = Path(__file__).resolve().parent
    compiler = shutil.which(sys.argv[1]) or root.parent.parent / "toolchain/bin" / sys.argv[1]
    sysroot = subprocess.check_output([compiler, "-print-sysroot"], text=True).strip()
    split = sys.argv.index("--")
    flags = [arg for arg in sys.argv[2:split] if arg not in ("-MMD", "-MP")]
    # clangd 14 treats Zicsr and Zifencei as implicit in RV64I.
    flags = [arg.replace("-march=rv64imac_zicsr_zifencei", "-march=rv64imac") for arg in flags]
    args = [str(compiler), "--target=riscv64-unknown-elf", *flags,
            "-isystem", str(Path(sysroot).resolve() / "include")]
    entries = []
    for source in sys.argv[split + 1:]:
        if not source.endswith(".c"):
            continue
        entries.append({"directory": str(root), "file": str(root / source),
                        "arguments": [*args, "-c", source]})

    # FreeRTOS API headers require the same include order as their callers.
    kernel = root / "FreeRTOS-Kernel"
    for header in sorted(root.rglob("*.h")):
        includes = []
        if header.name == "portmacro.h":
            includes.append("stdint.h")
        elif kernel in header.parents and header.name != "FreeRTOS.h":
            includes.append("FreeRTOS.h")
        if header.name == "mpu_prototypes.h":
            includes.extend(["task.h", "queue.h", "timers.h", "event_groups.h", "stream_buffer.h"])
        preamble = [arg for name in includes for arg in ("-include", name)]
        entries.append({"directory": str(root), "file": str(header),
                        "arguments": [*args, "-x", "c-header", *preamble, str(header)]})

    database = root / "compile_commands.json"
    data = json.dumps(entries, indent=2) + "\n"
    if not database.exists() or database.read_text() != data:
        database.write_text(data)


if __name__ == "__main__":
    main()
