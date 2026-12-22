# Freestanding /init for the GS DRM triangle test

`init-gs-triangle.c` is the initramfs `/init` that produced
`pcsx2/shots/init-gs-triangle-s138.png`: a freestanding o32 user program that mounts
devtmpfs/sysfs, opens `/dev/dri/card0`, allocates and maps a dumb buffer with GEM,
writes a 9-quadword A+D GIF packet (PRIM/TEST_1/XYOFFSET_1/SCISSOR_1/RGBAQ + 3 XYZ2)
into it and submits it with `DRM_GS_SUBMIT`, then keeps submitting once the submission
loop is reached.

Build (PS2 EE toolchain):

```
mips64r5900el-ps2-elf-gcc -O2 -mabi=32 -march=r5900 -nostdlib -static -fno-builtin \
    -Wl,-melf32lr5900 -Wl,-Ttext=0x400000 -Wl,-e,_start \
    -o init init-gs-triangle.c
mips64r5900el-ps2-elf-objcopy -R .MIPS.abiflags -R .note -R .comment --strip-all init init.s
```

Then clear the `PT_MIPS_ABIFLAGS` (`p_type == 0x70000003`) program header, otherwise
`arch_elf_pt_proc()` rejects the ELF with `-EINVAL`:

```python
import struct
d = bytearray(open('init.s','rb').read())
phoff = struct.unpack_from('<I', d, 28)[0]
phentsize = struct.unpack_from('<H', d, 42)[0]
phnum = struct.unpack_from('<H', d, 44)[0]
for i in range(phnum):
    o = phoff + i * phentsize
    if struct.unpack_from('<I', d, o)[0] == 0x70000003:
        struct.pack_into('<I', d, o, 0)
open('init.fixed','wb').write(d)
```

Two details that cost a lot of debugging time, both encoded here:

- o32 passes the 5th and 6th syscall arguments on the **user stack** (`16($sp)`, `20($sp)`),
  so `sys5`/`sys6` must spill `$8`/`$9` there; putting them in `$8/$9` makes `mmap2`
  see `fd=0, pgoff=0` and fail with `ENODEV`.
- A packed GIF tag with one register must set `REG0 = 0xE` (A+D), not 0; otherwise every
  data quadword is written to `PRIM` and nothing is drawn.

The beacon word (`.word 0x40a6601b`) identifies the binary in PCSX2 exception traces.
