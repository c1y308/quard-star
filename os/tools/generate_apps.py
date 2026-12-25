"""Write a read-only RV64 EmbeddedApp table and the exact ELF payloads."""
import json
import sys
from pathlib import Path

apps = [Path(arg) for arg in sys.argv[1:]]
print('.section .rodata.apps,"a",@progbits')
for i, app in enumerate(apps):
    print(f'.Lname{i}: .asciz {json.dumps(app.name)}')
    print(f'.balign 8\n.Ldata{i}: .incbin {json.dumps(str(app))}\n.Lend{i}:')
print('.balign 8\n.global embedded_apps\nembedded_apps:')
for i in range(len(apps)):
    print(f'.quad .Lname{i}, .Ldata{i}, .Lend{i} - .Ldata{i}')
print('.quad 0, 0, 0')
