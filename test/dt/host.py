#!/usr/bin/env python3
"""Native parser/matcher tests; fixtures are compiled with the actual dtc."""
import os
from pathlib import Path
import struct
import subprocess
ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / 'test/dt/build/current/host'
BASE = (ROOT / 'dts/quard_star_kernel.dts').read_text()

def run(args):
    subprocess.run([str(a) for a in args], cwd=ROOT, check=True)

def compile_fixture(name, text):
    source = BUILD / (name + '.dts')
    binary = source.with_suffix('.dtb')
    source.write_text(text)
    subprocess.run(['dtc', '-q', '-I', 'dts', '-O', 'dtb', '-o', str(binary), str(source)], check=True)
    return binary

def main():
    BUILD.mkdir(parents=True, exist_ok=True)
    executable = BUILD / 'host-test'
    run(['gcc', '-std=c11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-builtin-macro-redefined',
         '-Ios/include', '-Ios/lib/libfdt', 'test/dt/host_test.c', 'os/src/dts/dt.c', 'os/src/platform.c',
         'os/lib/libfdt/fdt.c', 'os/lib/libfdt/fdt_ro.c', '-o', executable])
    cases = [
        ('default', BASE, 'prepare', 0),
        ('compat-list', BASE.replace('compatible = "ns16550a";', 'compatible = "vendor,unknown", "ns16550a";'), 'prepare', 0),
        ('disabled', BASE.replace('uart1: uart@10001000 {', 'uart1: uart@10001000 { status = "disabled";'), 'prepare', 0),
        ('bad-phandle', BASE.replace('interrupt-parent = <&plic>;', 'interrupt-parent = <0xdead>;'), 'prepare', -1),
        ('multiple-irqs', BASE.replace('interrupts = <11>;', 'interrupts = <11 12>;'), 'prepare', 0),
        ('irq-zero', BASE.replace('interrupts = <11>;', 'interrupts = <0>;'), 'prepare', -1),
        ('irq-high', BASE.replace('interrupts = <11>;', 'interrupts = <127>;'), 'prepare', -1),
        ('irq-duplicate', BASE.replace('interrupts = <11>;', 'interrupts = <10>;'), 'prepare', -2),
        ('overlap', BASE.replace('reg = <0 0x10001000 0 0x1000>;', 'reg = <0 0x10000000 0 0x1000>;'), 'prepare', -2),
        ('ram', BASE.replace('reg = <0 0x10001000 0 0x1000>;', 'reg = <0 0x82000000 0 0x1000>;'), 'prepare', -1),
        ('zero-size', BASE.replace('reg = <0 0x10001000 0 0x1000>;', 'reg = <0 0x10001000 0 0>;'), 'prepare', -1),
        ('unaligned-plic', BASE.replace('0x0c000000 0 0x210000', '0x0c000001 0 0x210000'), 'prepare', -1),
        ('overflow', BASE.replace('reg = <0 0x10001000 0 0x1000>;', 'reg = <0xffffffff 0xfffffff0 0 0x1000>;'), 'prepare', -1),
        ('ranges', BASE.replace('ranges;', 'ranges = <0 0 0 0 0 0x20000000>;'), 'prepare', -5),
        ('no-context', BASE.replace('&cpu0_intc 9', '&cpu0_intc 11'), 'prepare', -1),
        ('duplicate-context', BASE.replace('&cpu0_intc 11', '&cpu0_intc 9'), 'prepare', -2),
        ('controller-short', BASE.replace('0x210000>', '0x1000>'), 'prepare', -1),
        ('bad-compatible', BASE.replace('compatible = "ns16550a";', 'compatible = [61 62];'), 'prepare', -1),
        ('bad-ndev', BASE.replace('riscv,ndev = <126>;', 'riscv,ndev = <127>;'), 'prepare', -1),
        ('unknown', BASE.replace('compatible = "ns16550a";', 'compatible = "vendor,unknown";'), 'prepare', 0),
        ('disabled-bus', BASE.replace('    soc {', '    soc { status = "disabled";'), 'prepare', -3),
        ('extended-device', BASE.replace('interrupts = <11>;', 'interrupts-extended = <&plic 11>;'), 'prepare', 0),
        ('capacity', BASE.rsplit('};',1)[0] + ''.join(f'x{i} {{ compatible="test,unknown"; }};' for i in range(20)) + '};', 'prepare', 0),
    ]
    cases += [
        ('same-page-regions', BASE.replace('reg = <0 0x10001000 0 0x1000>;', 'reg = <0 0x10001000 0 0x100 0 0x10001200 0 0x100>; reg-names="rx", "tx";'), 'prepare', 0),
        ('reg-overlap-own', BASE.replace('reg = <0 0x10001000 0 0x1000>;', 'reg = <0 0x10001000 0 0x100 0 0x10001080 0 0x100>;'), 'prepare', -2),
        ('reg-names-short', BASE.replace('reg = <0 0x10001000 0 0x1000>;', 'reg = <0 0x10001000 0 0x100 0 0x10001200 0 0x100>; reg-names="rx";'), 'prepare', -1),
        ('reg-names-duplicate', BASE.replace('reg = <0 0x10001000 0 0x1000>;', 'reg = <0 0x10001000 0 0x100 0 0x10001200 0 0x100>; reg-names="rx", "rx";'), 'prepare', -2),
        ('reg-names-extra', BASE.replace('interrupts = <11>;', 'interrupts = <11>; reg-names="a", "b";'), 'prepare', -1),
        ('irq-names-short', BASE.replace('interrupts = <11>;', 'interrupts = <11 12>; interrupt-names="rx";'), 'prepare', -1),
        ('irq-names-duplicate', BASE.replace('interrupts = <11>;', 'interrupts = <11 12>; interrupt-names="rx", "rx";'), 'prepare', -2),
        ('irq-duplicate-own', BASE.replace('interrupts = <11>;', 'interrupts = <11 11>;'), 'prepare', -2),
        ('multiple-extended', BASE.replace('interrupts = <11>;', 'interrupts-extended = <&plic 11 &plic 12>; interrupt-names="rx", "tx";'), 'prepare', 0),
        ('bad-extended', BASE.replace('interrupts = <11>;', 'interrupts-extended = <&plic>;'), 'prepare', -1),
        ('extended-and-interrupts', BASE.replace('interrupts = <11>;', 'interrupts = <11>; interrupts-extended = <&plic 11>;'), 'prepare', -1),
        ('poll-only-software', BASE.rsplit('};',1)[0]+'soft { compatible="test,software"; }; };', 'prepare', 0),
        ('required-probe-fail', BASE, 'required-probe-fail', 0),
        ('optional-probe-fail', BASE, 'optional-probe-fail', 0),
    ]
    cases += [(f'alloc-{i}', BASE, 'alloc', i) for i in range(7)]
    one_cell = BASE.replace('#address-cells = <2>;', '#address-cells = <1>;').replace('#size-cells = <2>;', '#size-cells = <1>;')
    import re
    one_cell = re.sub(r'reg = <0 (0x[0-9a-f]+) 0 (0x[0-9a-f]+)>;', r'reg = <\1 \2>;', one_cell)
    cases.append(('one-cell', one_cell, 'prepare', 0))
    # All repeated properties are across different nodes: valid DTB, oversized expanded tree.
    arena = '/dts-v1/; / {' + ''.join('n%d {' % i + ''.join('p%d;' % j for j in range(45)) + '};' for i in range(100)) + '};'
    depth = '/dts-v1/; / {' + 'n {' * 32 + '};' * 33
    cases += [('arena', arena, 'load', -8), ('depth', depth, 'load', -8)]
    read = BASE.replace('reg = <0 0x10000000 0 0x1000>;', 'reg = <1 0x23456789 0 0x1000>; empty; broken-string = [61]; broken-cell = [01 02];').replace('compatible = "ns16550a";', 'compatible = "test,specific", "ns16550a";')
    cases.append(('read', read, 'read', 0))
    count = 0
    for name, text, mode, expected in cases:
        binary = compile_fixture(name, text)
        run([executable, binary, mode, expected])
        count += 1
    binary = compile_fixture('mutation-base', BASE)
    data = binary.read_bytes()
    mutations = {
        'truncated-header': data[:12],
        'truncated-body': data[:-10],
        'magic': bytes(4) + data[4:],
        'version': data[:20] + struct.pack('>I', 1) + data[24:],
        'struct-offset': data[:8] + struct.pack('>I', 0xffffff00) + data[12:],
        'oversized': data[:4] + struct.pack('>I', 65537) + data[8:],
    }
    # Locate real phandle values without depending on dtc's assigned IDs.
    pos = struct.unpack_from('>I', data, 8)[0]
    strings = struct.unpack_from('>I', data, 12)[0]
    handles = []
    while pos < len(data):
        tag = struct.unpack_from('>I', data, pos)[0]
        pos += 4
        if tag == 1:
            pos = (data.index(b'\0', pos) + 4) & ~3
        elif tag == 3:
            length, name = struct.unpack_from('>II', data, pos)
            start = strings + name
            propname = data[start:data.index(b'\0', start)]
            pos += 8
            if propname == b'phandle':
                handles.append(pos)
            pos = (pos + length + 3) & ~3
        elif tag == 9:
            break
    if len(handles) < 2:
        raise RuntimeError('Fixture lacks two phandle definitions')
    for name, value in [('zero-phandle', 0), ('reserved-phandle', 0xffffffff),
                        ('duplicate-phandle', struct.unpack_from('>I', data, handles[1])[0])]:
        changed = bytearray(data)
        struct.pack_into('>I', changed, handles[0], value)
        mutations[name] = bytes(changed)
    for name, changed in mutations.items():
        fixture = BUILD / (name + '.dtb')
        fixture.write_bytes(changed)
        run([executable, fixture, 'load', -8 if name == 'oversized' else -1])
        count += 1
    print(f'HOST_DT_ALL_PASS cases={count}', flush=True)
if __name__ == '__main__':
    main()
