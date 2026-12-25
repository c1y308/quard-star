#!/usr/bin/env python3
"""Boot the production kernel with different device trees and verify boot faults."""
import argparse
import hashlib
import importlib.util
import json
import re
import shutil
import subprocess
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('kernel_test', ROOT / 'test/common/run.py')
common = importlib.util.module_from_spec(spec)
spec.loader.exec_module(common)
BASE = (ROOT / 'dts/quard_star_kernel.dts').read_text()
BUILD = ROOT / 'test/dt/build/current'

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def variants():
    swapped = BASE.replace('serial0 = &uart0;', 'serial0 = &uart1;').replace('serial1 = &uart1;', 'serial1 = &uart0;')
    start = swapped.index('        uart0:')
    middle = swapped.index('        uart1:')
    end = swapped.index('        plic:')
    swapped = swapped[:start] + swapped[middle:end] + swapped[start:middle] + swapped[end:]
    unknown = BASE.rsplit('};', 1)[0] + 'unmatched { compatible="demo,unknown"; };\n};\n'
    return {
        'default': BASE,
        'uart1-disabled': BASE.replace('uart1: uart@10001000 {', 'uart1: uart@10001000 { status="disabled";'),
        'reordered-aliases': swapped,
        'unknown-compatible': unknown,
    }

def make_firmware(directory, original, text=None, corrupt=False):
    directory.mkdir(parents=True, exist_ok=True)
    firmware = directory / 'fw.bin'
    shutil.copyfile(original, firmware)
    source = directory / 'kernel.dts'
    binary = directory / 'kernel.dtb'
    source.write_text(BASE if text is None else text)
    common.command(['dtc', '-q', '-I', 'dts', '-O', 'dtb', '-o', binary, source])
    data = binary.read_bytes()
    if corrupt:
        data = bytes(4) + data[4:]
    with firmware.open('r+b') as f:
        f.seek(1024*1024)
        f.write(bytes(512*1024))
        f.seek(1024*1024)
        f.write(data)
    return firmware

def check_faults(directory, original, debug):
    faults = {
        'bad-magic': (BASE, True),
        'missing-console': (BASE.replace('stdout-path = "/soc/uart@10000000:115200n8";', 'stdout-path = "/absent";'), False),
        'bad-parent': (BASE.replace('interrupt-parent = <&plic>;', 'interrupt-parent = <0xdead>;'), False),
        'overlap': (BASE.replace('reg = <0 0x10001000 0 0x1000>;', 'reg = <0 0x10000000 0 0x1000>;'), False),
        'bad-context': (BASE.replace('&cpu0_intc 9', '&cpu0_intc 11'), False),
        'bad-ndev': (BASE.replace('riscv,ndev = <126>;', 'riscv,ndev = <127>;'), False),
        'missing-mmu-type': (BASE.replace('mmu-type = "riscv,sv39";', ''), False),
    }
    for name, (text, corrupt) in faults.items():
        case = directory / name
        firmware = make_firmware(case, original, text, corrupt)
        guest = common.Guest(firmware, case / 'serial.log')
        try:
            guest.until('panic: board preparation failed', expected_assert=True)
            if 'DT probe' in guest.output:
                raise RuntimeError('Invalid resources reached device MMIO initialization')
        finally:
            guest.close()
        print(f'PASS dt-fault debug={debug} variant={name}', flush=True)

def production_demo(debug, faults=False):
    directory = BUILD / f'debug-{debug}' / 'production-demo'
    original = common.build_kernel(directory, irq_debug=debug)
    hashes = {name: digest(directory / name) for name in ('kernel.elf', 'kernel.bin')}
    for name, text in variants().items():
        case = directory / name
        firmware = make_firmware(case, original, text)
        guest = common.Guest(firmware, case / 'serial.log')
        try:
            guest.until('>> ')
            guest.send('fd_test\r')
            guest.until('FD_TEST_PASS')
            guest.until('>> ', start=guest.output.index('FD_TEST_PASS'))
        finally:
            guest.close()
        print(f'PASS dt-production variant={name}', flush=True)
    if faults:
        check_faults(directory, original, debug)
    for artifact, expected in hashes.items():
        if digest(directory / artifact) != expected:
            raise RuntimeError('Production ELF changed during demo')
    (directory / 'hashes.json').write_text(json.dumps(hashes, indent=2) + '\n')

def boot_metrics(debug):
    directory = BUILD / f'debug-{debug}' / 'metrics'
    firmware = common.build_kernel(directory, irq_debug=debug)
    size = subprocess.check_output(["riscv64-unknown-elf-size", str(directory / "kernel.elf")], env=common.ENV, text=True)
    samples = []
    for index in range(3):
        guest = common.Guest(firmware, directory / f'boot-{index}.log')
        try:
            guest.until('>> ')
            found = re.search(r'BOOT_READY dt=(\d) ticks=(\d+) timebase=(\d+)', guest.output)
            if not found or int(found[1]) != 1:
                raise RuntimeError('Boot timing marker missing')
            ticks, frequency = int(found[2]), int(found[3])
            samples.append({'ticks': ticks, 'frequency_hz': frequency, 'microseconds': ticks*1000000/frequency})
        finally:
            guest.close()
    records = [{'device_tree': 1, 'irq_debug': debug, 'kernel_bin_bytes': (directory/'kernel.bin').stat().st_size,
                'elf_size': size, 'sha256': digest(directory/'kernel.elf'), 'samples': samples}]
    output = BUILD / f'debug-{debug}' / 'boot-metrics.json'
    output.write_text(json.dumps({'measurement': 'kernel resource preparation through device readiness, including SBI diagnostic printing; QEMU virtual time',
                                 'records': records}, indent=2)+'\n')
    print(f'PASS dt-metrics {output}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--irq-debug', type=int, choices=[0, 1], default=1)
    parser.add_argument('--demo', action='store_true')
    parser.add_argument('--metrics', action='store_true')
    args = parser.parse_args()
    production_demo(args.irq_debug, faults=not args.demo)
    if args.metrics:
        boot_metrics(args.irq_debug)


if __name__ == '__main__':
    main()
