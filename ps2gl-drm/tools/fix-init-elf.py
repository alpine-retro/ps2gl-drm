#!/usr/bin/env python3
"""Clear the PT_MIPS_ABIFLAGS program header from a freestanding o32 init.

arch_elf_pt_proc() rejects user space ELFs that still carry the o32
PT_MIPS_ABIFLAGS segment (-EINVAL at exec), which is why tests/initramfs
strips it as well.
"""

import struct
import sys

def main(path):
    data = bytearray(open(path, "rb").read())
    if data[:4] != b"\x7fELF":
        raise SystemExit(f"{path}: not an ELF")

    phoff = struct.unpack_from("<I", data, 28)[0]
    phentsize = struct.unpack_from("<H", data, 42)[0]
    phnum = struct.unpack_from("<H", data, 44)[0]

    cleared = 0
    for i in range(phnum):
        off = phoff + i * phentsize
        if struct.unpack_from("<I", data, off)[0] == 0x70000003:
            struct.pack_into("<I", data, off, 0)
            cleared += 1
    open(path, "wb").write(data)
    print(f"{path}: cleared {cleared} PT_MIPS_ABIFLAGS header(s)")

if __name__ == "__main__":
    main(sys.argv[1])
