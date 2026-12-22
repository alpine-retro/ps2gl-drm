# ps2gl-drm

ps2gl 的 DRM 后端：在 PS2 Linux 下把 OpenGL 1.x 调用序列化为 EE 端 T&L、裁剪和
GIF display list，通过 `/dev/dri/card0` 的 GS 驱动提交给 GS 光栅化。硬件加速的
VU1 路径留待后续阶段，本目录完全不依赖 ps2sdk 的 VU1 后端。

## 目录

| 路径 | 内容 |
| --- | --- |
| `include/uapi/` | 从内核 vendored 的 GS/GIF 位域与 ioctl 结构（`asm/gs.h`、`asm/gif.h`、`drm_gs_drm.h`） |
| `include/ps2gl_drm/` | 平台层、libdrm_ps2、libgs、ps2gl_drm 对外接口 |
| `libdrm_ps2/` | 设备打开、BO/资源绑定、KMS、提交、ACCEL、等待 |
| `libgs/` | GIF 封包（packed/reglist/image）、GS 状态、host→local 上传 |
| `src/` | ps2gl 核心：矩阵/光照/绘制/纹理/状态，EE 端几何与裁剪 |
| `demo/` | 旋转立方体示例（纹理 + 深度 + 光照），编译为 initramfs 的 `/init` |
| `tests/` | 主机端口令测试与整帧回放校验 |

## 构建

```
make            # build/ps2gl-drm-demo（freestanding o32，入口 _start）
make test       # GIF 封包单元测试（主机）
make replay     # 用假 DRM 设备回放一帧，并按内核 gs_validate_commands 的规则校验
```

工具链：`/usr/local/ps2dev/ee/bin/mips64r5900el-ps2-elf-*`。

## 运行

demo 作为 initramfs 的 `/init` 运行，启动链见 `../pcsx2/pcsx2-boot-notes.md`。
demo 默认 `demo_switch = 0`：画完两帧后在控制台打印诊断（submit 错误、寄存器
扫描、SOLID/READBACK 结果）并原地空转，方便在 fbcon 上读结果。把
`demo/ps2gl_drm_demo.c` 里的 `demo_switch` 改成 1 才会调用 `pglSetDisplayBuffers`
切换扫描输出。

## 与内核驱动的约定（实测）

* 客户端不得写 `FRAME_1/2`、`ZBUF_1/2`、`SIGNAL`、`FINISH`；渲染目标与深度缓冲
  由 `DRM_GS_SUBMIT.target_handle/zbuf_handle` 绑定，fence 由驱动内部追加。
* `TEX0.TBP0` 与 `BITBLTBUF.DBP/SBP` 必须带资源标记：纹理 `0x2000 | slot`，
  CLUT `0x1000 | slot`；slot 是该次提交 `res_handles` 数组的下标。**slot 0 也要
  保留标记位**，否则驱动认为没有目标块。
* GIF tag 的 `FLG/NREG` 在低 64 位（bit 58..63），`NLOOP` 在 bit 0..14。
* `gs_packet_qwords()` 对 REGLIST 用 `nloop * (nreg + 1) / 2`，只有 **奇数 nreg**
  才等于逐 loop 的 `(nreg + 1) / 2`；`nreg = 4` 会让驱动多跳 2 个 quadword 并
  错位解析后续包（表现为 `-EPERM`）。因此顶点批次固定 `NREG = 3`
  （RGBAQ、UV 或 XYZ2、XYZ2/0x0e）。
* 顶点批次的 PRIM 单独用一个 packed 包发送，不放进 REGLIST。
* host→local 传输必须在一个提交内配齐 BITBLTBUF、TRXPOS、TRXREG、TRXDIR 和
  足量的 image 数据；行宽必须是 16 字节的整数倍。

## 当前验证状态

* `make test`：通过。
* `make replay`：与真机一致的 1078 个 128-bit 单元首帧（含 64×64 纹理上传）在
  内核规则下校验通过。
* PCSX2 + PS2 Linux 实机：`pglInit`、VRAM 分配、资源绑定、逐帧提交均成功，
  `DRM_GS_SUBMIT` 返回 0，demo 打印 `frame 0/1`、`draw error 0`、`badreg none`。
* 尚未完成的可视验证：
  * `DRM_GS_ACCEL` 的 SOLID/DOWNLOAD 返回 0，但随后回读的像素仍是 0，说明
    VIF1 回读或 ACCEL 写入路径在驱动侧尚未生效；
  * `SETCRTC` 之后 PCSX2 报 `No Image`：`drivers/gpu/drm/gs/gs_crtc.c` 里
    `gs_mode_program()` 是 no-op（FIXME），`atomic_enable/disable` 为空，
    `gs_set_scanout()` 只写 DISPFB1/2，没有重新使能显示电路。

这两项都属于内核 GS 驱动的进行中工作，不是 ps2gl 的封包问题；等驱动侧
VIF1 回读/显示使能落地后，demo 的 `demo_switch = 1` 即可直接看到立方体。

## 后续

* 恢复 VU1 后端（P4）时复用 `libgs` 的封包与资源绑定。
* 补齐 `glDepthMask`、`GL_LINE_LOOP`、双缓冲/SwapBuffers 的实测覆盖。
* 把 `pglDebugBadReg()` 与 `make replay` 作为回归手段保留。
