# Read-only libfdt provenance

Vendored from this workspace's `u-boot-2023.04/scripts/dtc/libfdt/`:
`fdt.c`, `fdt_ro.c`, `fdt_strerror.c`, `fdt.h`, `libfdt.h`, and
`libfdt_internal.h`. `SOURCE.sha256` records the upstream-file hashes.
The explanatory comments in `fdt.h` are translated into Chinese; its code,
license identifier and copyright notices are unchanged. In `fdt.c`, `fdt_ro.c`
and `libfdt_internal.h`, the teaching version removes the optional checking
switches from parsing, adds brief Chinese comments, and keeps the required
bounds, alignment, length, terminator and overflow checks directly in the
parser. `FDT_ASSUME_*` and the unused `static inline` helpers `fdt_chk_*()`
remain as references to the original libfdt strategy; changing
`FDT_ASSUME_MASK` does not affect this parser. In `libfdt.h`, comments use
the term token in place of tag, and `fdt_next_tag` is renamed to
`fdt_next_token`. The other files listed above remain unchanged from upstream.
The files carry `(GPL-2.0-or-later OR BSD-2-Clause)` SPDX identifiers; this
integration uses the BSD-2-Clause option and retains all original notices.
The corresponding license text is in `LICENSE.BSD-2-Clause`.

`libfdt_env.h` is a local freestanding adapter: kernel integer types, explicit
big-endian conversion and declarations of the small string/memory primitives
implemented in `os/lib/string.c`. No libc, allocator, overlay, tree editor or
serialization code is linked. The original complete public header is retained
for provenance; the kernel's supported interface is `dts/dt.h`.

The parser is reused software. The bounded two-pass node tree, DT resource
validation, platform registry/matching, initialization dependency handling and
kernel integration are local implementations. The bookos export supplies the
node/property and platform-model reference; NXOS supplies the driver/match/probe
and initcall reference. Current NXOS JSON parsing is not used.
