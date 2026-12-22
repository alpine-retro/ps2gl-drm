# PS2 内核能力范围确认

对照对象：`/shared/linux-mips`，分支 `ps2-7.4-port`，HEAD `7b45cf12d drm/gs: upload only the framebuffer rows that changed`（工作树 clean）。
参考配置：本机 `.config`（未纳入版本控制，`CONFIG_CONSOLE_LOGLEVEL_DEFAULT=1`）。

结论先说：这份硬件→子系统蓝图方向是对的，但**当前分支已有的能力比文档假设的多，缺少的能力也比文档列出的更基础**。最重要的六处偏差：

1. **EE DMAC 不是“部分已有”，而是“每个消费者各自直写寄存器”**。内核从未写过 `DMAC_CTRL`；GIF/SIF/VIF1 各自写 `CHCR`，统一 DMAC 是 P0 的真起点。
2. **VIF1 不是“待实现”**。`gs_accel.c` 已经用 VIF1 反向 DMA 做 GS→EE 回读，`DRM_GS_OP_DOWNLOAD` 走的就是它；缺的是 VIF1 正向（VU1）路径。
3. **GS FINISH 不是“完全没有”**。`gs_accel.c` 已有 `gs_poll_finish()` 轮询；`gs-irq.c` 的 IMR/CSR 级联已经支持 `IRQ_GS_FINISH`，只差 `request_irq()` 和一个 fence 消费者。
4. **`GS_WAIT_BO` 是假同步**。它等 `dma_resv`，但驱动从未往 `resv` 里加过 fence，实际立即返回。
5. **R5900 没有 CP0 性能计数器**（`cpu-probe.c` 不给 R5900 设 `MIPS_CPU_PERF`）。perf 只能做软件事件 + tracepoint；I-cache/D-cache miss、pipeline stall 这类计数不可得。
6. **VU0 macro 不是“架构扩展已有”**：`cop2_present=0`，`do_cpu` 的 COP2 分支只有 notifier 链、没有处理器；用户执行 COP2 会原地反复异常。MMI 和 Native FPU 反而已经完成了一大半。

---

## 一、逐项能力核对

状态口径：**已有**＝当前镜像可直接使用；**部分**＝代码存在但缺关键语义/未启用；**缺失**＝无代码；**不建议**＝设计上应改向。

| 硬件 | 建议的 Linux 入口 | 现状 | 证据与差距 |
|---|---|---|---|
| EE R5900 | MIPS ABI | 已有 | `CONFIG_CPU_R5900`，o32 32 位内核，32 MiB RAM；单核、无 SMP |
| MMI SIMD | HWCAP / signal / ptrace | 部分 | 128-bit GPR 上半部已进 `pt_regs`、`thread_struct`、`sigcontext` 扩展、ptrace regset（`processor.h:240`、`ptrace.c:860`）；缺 `HWCAP_MIPS_R5900_MMI`、`sigcontext` 里的 `hi1/lo1/sa`、以及 ABI 文档 |
| Native FPU | prctl + 架构上下文 | 已有 | `PR_SET/GET_R5900_FPU`（82/83）、`HWCAP_MIPS_R5900_FPU`（bit 15）、lazy FPU + ACC 清零（`fpu.h:48`、`process.c:915`） |
| VU0 macro | COP2 context | 缺失 | `cop2_present=0`（`cop2.h`）；`traps.c:1549` 只调 `cu2_chain`，无 handler；无 VF/VI/ACC/CLIP 保存 |
| VU0 micro | Accel | 缺失 | 无 `drivers/accel` 下的 PS2 驱动，`CONFIG_DRM_ACCEL` 未开 |
| VU1 graphics | DRM GS geometry | 缺失 | `DRM_GS_PARAM_VU1` 恒返回 0（`gs_ioctl.c:75`）；无 `vu-core`、无 VIF1 正向 |
| VU1 compute | Accel | 缺失 | 同上；无 `ps2_vu_accel.h` |
| GS 2D/3D | DRM/KMS/GEM | 部分 | KMS plane/CRTC/connector + fbcon + `DRM_GS_SUBMIT`（原始 GIF 校验）+ `DRM_GS_ACCEL`（SOLID/COPY/UPLOAD/DOWNLOAD）；缺 render fence、GEM context、3D 级 UAPI；**modeset 实际是 no-op**（`gs_crtc.c:374`） |
| GIF | DRM 内部 transport | 已有 | `drivers/ps2/gif.c` + DMAC 通道 2；未独立暴露寄存器，符合文档 |
| VIF0 | 内部 transport | 缺失 | 无消费者、无驱动 |
| VIF1 | 内部 transport | 部分 | 反向 DMA 已用于 DOWNLOAD（`gs_accel.c:459`）；正向（内存→VU1）缺失 |
| EE DMAC | DMAengine + PS2 helper | 缺失（现状是各驱动直写） | 无 `drivers/dma/ps2`；`gif.c`/`sif.c`/`gs_accel.c` 各自写 `CHCR`；**全树无一处写 `DMAC_CTRL`**；chain 模式仅 SIF0 使用，MFIFO 未用 |
| Scratchpad | SRAM allocator + lease | 缺失 | 无 `spr.c`/`spr.h`；仅 `dmac.h` 有 `FSPR/TSPR` 寄存器定义与 16 KiB 地址窗口 |
| IPU | V4L2 M2M + Media Request | 缺失 | 无 media 驱动；`CONFIG_MEDIA_SUPPORT` 未开；无 `ipu.h` |
| IOP | SIF service bus / firmware | 部分 | `sif_rpc`、`iop_alloc/free`、`iop_module_request`（request_firmware）、IOP IRQ relay、DEV9/gamepad/PATA/OHCI 消费者都在树里；**`CONFIG_PS2_IOP` 未启用**，且没有 `ps2_iop_bus_type` |
| IOP RAM | device-local pool | 部分 | `iop_alloc/free` 管 2 MiB（`IOP_RAM_BASE=0x1c000000`）；OHCI 取 256 KiB 做 DMA 缓冲；无 handle/配额/用户态入口 |
| SPU2 | ALSA PCM/mixer/hwdep | 缺失 | 无 `sound/ps2`、无 SND 配置；IOP IRQ 表里只有 `IRQ_IOP_SPU` 名字 |
| SPU2 RAM | sample pool | 缺失 | 同上 |
| CD/DVD | block / `/dev/sr0` | 缺失 | 无 cdvd 驱动；`scmd.c` 只提供关机/RTC/机型名 |
| DEV9 Ethernet | netdev | 缺失 | `iop-dev9.c` 只读 revision，无 SMAP net 驱动 |
| DEV9 HDD | libata | 部分 | `pata_ps2.c` + `ata.irx`（`iop_module_request("ata")`），但 `CONFIG_PATA_PS2` 未开 |
| PC Card | PCMCIA | 缺失 | 无驱动、无型号探测；机型名可由 `scmd_read_machine_name()` 拿到 |
| Memory Card | FS / MTD-like | 缺失 | 无 mc 驱动；`vmu-flash.c` 是 Dreamcast 的，不适用 |
| SIO2 / DualShock | input / FF | 部分 | `gamepad.c`：input + `FF_RUMBLE`，经 SIF 调 `gamepad.irx`；`CONFIG_PS2_IOP` 未开 |
| USB OHCI | USB HCD | 部分 | `ohci-ps2.c` 存在，用 IOP heap 做 DMA、IOP IRQ relay；`CONFIG_USB_OHCI_HCD_PS2` 未开 |
| i.LINK | FireWire | 缺失 | 无代码、无探测 |
| RTC | RTC class | 已有 | `rtc-ps2` 经 SCMD 直读/写；`CONFIG_RTC_DRV_PS2=y` |
| EE Timer | clocksource/clockevent/perf | 部分 | Timer0 做 clockevent，CP0 Count 做 clocksource（`time.c:150`）；Timer1–3 空闲；无 PMU |
| UART | serial core | 已有 | `ps2_uart.c`，`CONFIG_SERIAL_PS2_UART=y` |
| ROM / NVRAM | firmware / NVMEM | 部分 | ROM0/1 只读 sysfs（`rom-sysfs.ko`）+ `/dev/mem` 可读；无 NVRAM 写接口 |
| 电源与风扇 | poweroff / hwmon / thermal | 部分 | `pm_power_off` 走 SCMD（`reboot.c`）；无 fan/hwmon/thermal |
| GS 双显示电路 | DRM plane | 部分 | 当前 PMODE 只把 circuit 2 当主扫描，`DISPFB1/2` 指向同一 buffer（`gs_transfer.c:419`）；无第二 plane/混合/magnification 暴露 |
| PS1 兼容硬件 | 研究方向 | 缺失 | 不建议在 Linux 运行期并行开放 |

补充：`GS_GET_PARAM` 的 `NUM_PORTS=2` 指的是两套 display read circuit，不是两个独立输出。

---

## 二、六处需要修正的设计假设

### 2.1 `DMAC_CTRL` 从未被配置：PCSX2 能跑，不等于真机能跑

全树检索 `0x1000e000`，只有 `dmac.h:146` 的定义，没有任何写操作。`gif_submit_async()`、SIF、`gs_vif1_receive()` 都只写 `CHCR` 就启动。

- PCSX2 的 `Dmac.cpp` 在启动时 `memset(eeHw)`，`DMAC_CTRL` 初值为 0；理论上 `DMAE=0` 会把这些通道挂起。当前三角形能出，说明引导链（loader/SBIOS）或 PCSX2 的某条路径已经把 `DMAE` 置 1，**内核在吃引导状态的余量**。
- 真机冷启动、kexec、或在 loader 改动后，这个余量不一定存在。
- P0 的统一 DMAC 必须在 probe 时显式配置：master `DMAE`、每通道 enable、`RCYC`、`PCR` 优先级、必要时 `STADR` stall；并把这条写进启动自检（读回校验）。

### 2.2 VIF1 反向路径已经存在，别把它当“待实现”

`gs_accel.c:459 gs_vif1_receive()`：

- 置 `VIF1_STAT.FDR`、`BUSDIR=1`；
- `virt_to_phys(buffer)` 填 `DMAC_VIF1_MADR`，`QWC=bytes/16`，`CHCR=STR`；
- 轮询 `CHCR.STR` 结束后 `dma_cache_inv()`。

这是标准的 VIF1 反向 DMA，服务于 `DRM_GS_OP_DOWNLOAD`。它同时暴露了三个 P0 问题：直写 DMAC、直接传物理地址、手工 cache 操作。

### 2.3 FINISH 已有“半个实现”

- `gs_accel.c:444 gs_poll_finish()` 轮询 `CSR.finish`，超时 500 ms；DOWNLOAD 前会 `GS_WRITE_CSR(.finish=1)` 再提交，轮询到后清标志。
- `gs-irq.c` 的 `gs_reverse_mask()` 通过异或 `IMR` 的对应位来 unmask；`GS_IRQ_TYPE(IRQ_GS_FINISH, ...)` 已注册到级联。
- 因此 P0 的 render fence 不是从零：把轮询换成 `request_irq(IRQ_GS_FINISH)` + `dma_fence` 即可。但要注意 **FINISH 是电平中断且会合并**，必须解决“这次 IRQ 对应哪次提交”的定位问题（见 4.7）。

### 2.4 `GS_WAIT_BO` 是空等

`gs_ioctl.c:86` 用 `dma_resv_wait_timeout(obj->resv, DMA_RESV_USAGE_WRITE, ...)`，但 `drivers/gpu/drm/gs/*.c` 里没有任何 `dma_fence`/`dma_resv_add_fence`。所以：

- BO 从未被加上读写 fence；
- `WAIT_BO` 对任何 BO 都立刻返回 0；
- 用户态若真依赖它做同步，会读到未完成的 GS 结果。

P0 加 fence 之后这个 ioctl 才有意义；在此之前应把它标为 experimental 或返回 `-EOPNOTSUPP`，不要假装可用。

### 2.5 R5900 没有 CP0 性能计数器

`cpu-probe.c:1191` 给 R5900 的 options 只有 `R4K_OPTS | MIPS_CPU_DIVEC`，没有 `MIPS_CPU_PERF`。R5900 也不实现 MIPS32/64 的 `PerfCnt` 寄存器组。

可用的时间基准只有：

- CP0 `Count`（294.912 MHz，32 位，约 14.6 s 回绕）→ clocksource；
- Timer0 → clockevent；
- Timer1–3 空闲，可拿来做 VU 超时/看门狗；
- `ktime`/`jiffies` 打点。

所以“CPU cycles / I-cache miss / D-cache miss / pipeline stall”的硬件计数应删掉；perf 只能提供 `task-clock`/`cpu-clock` 等软件事件，加上 tracepoint（DMA 队列、VU job、GS FINISH、IOP RPC 延迟）。tracepoint 是可行的，PMU 不是。

### 2.6 MMI / FPU 已完成大半，VU0 才是零

- MMI：128-bit GPR 上半部已在异常帧、`thread_struct`、sigcontext 扩展、ptrace regset 中保存；`SAVE_TEMP`/`RESTORE_TEMP` 还保存 `SA/HI1/LO1`（`stackframe.h:432`）。真正缺的只有：`HWCAP_MIPS_R5900_MMI`、把 `hi1/lo1/sa` 放进 `sigcontext`（当前只在 `cpu_has_dsp` 时保存 `mfhi1/mflo1`，R5900 走不到）、以及用户态 ABI 文档/测试。
- FPU：`prctl(PR_SET_R5900_FPU, 1)` 已经实现，默认仍走 IEEE 仿真；`HWCAP_MIPS_R5900_FPU` 已导出；ACC 不可读写，靠 `r5900_fpu_clear_acc()` 在重新获取 FPU 时清零。这块文档里的建议已经落地。
- VU0 macro：完全没有。`do_cpu` 的 COP2 分支只 `raw_notifier_call_chain(&cu2_chain, ...)`，没有注册者；`cop2_present=0`；没有 VF/VI/ACC/Q/I/R/MAC/STATUS/CLIP 的保存。用户执行 COP2 会原地异常，不会 SIGILL、也不会前进。

结论：MMI 行应改成“补 ABI”，FPU 行改成“已完成”，VU0 行才是“从零开始”。

---

## 三、GS 专题

### 3.1 现有 UAPI 与真实语义

`include/uapi/drm/gs_drm.h`：

| ioctl | 真实语义 | 问题 |
|---|---|---|
| `GET_PARAM` | VRAM 大小/空闲、扫描尺寸、fourcc、`SEQUENCE`、`VU1` | `VU1` 恒 0；`SEQUENCE` 是 DMA kick 完成，不是 render 完成 |
| `WAIT_BO` | 等 `dma_resv` | driver 从不加 fence，空等 |
| `SUBMIT` | 校验 GIF 包、补 FRAME/ZBUF/TEX0 地址、提交，可选 SYNC 等 DMA | 等的是 DMA kick |
| `RESOURCE_CREATE/DESTROY` | 把 shmem BO 绑到 VRAM block，分配 CLUT | 返回 `vram_offset`，长期不应让用户依赖 |
| `ACCEL` | SOLID/COPY/UPLOAD/DOWNLOAD 四个 2D 操作 | 枚举里的 `DRAW/SPRITE` 未实现 |
| `WAIT_SEQ` | 等 DMA kick 序号 | 应保留为 DMA completion 接口 |
| `BO_MARK` | 切 `resident` bool | 只改标志，不做迁移；标 GPU_RESIDENT 但没上传会读到旧 VRAM |

### 3.2 SUBMIT 的边界：用户能写什么、不能写什么

`gs_cmd.c:92 gs_addr_allowed()` 放行：

- `0x00–0x0a`（PRIM/RGBAQ/ST/UV/XYZF2/XYZ2/TEX0/TEX1/CLAMP/FOG/…）
- `0x0c–0x1c`（XYOFFSET/PRMODECONT/PRMODE/TEXCLUT/SCANMSK/MIPTBP/…）
- `0x22`、`0x34–0x37`、`0x3b/0x3d/0x3f`、`0x40–0x4b`、`0x50–0x54`、`0x7f`(NOP)
- `FRAME_1/2`、`ZBUF_1/2` 由驱动独占。

被挡住的关键寄存器：

- `0x60 SIGNAL`、`0x61 FINISH`、`0x62 LABEL` 不在允许表 → 用户不能自己发完成事件；
- 这正好避免了用户伪造 fence，但也意味着 **render fence 必须由内核在提交尾部注入 FINISH 包**。

`SUBMIT` 的源缓冲是 shmem GEM，先 `drm_gem_vmap` 拷到 vmalloc 私有副本，再由 slot buffer DMA；用户不能提供物理地址、NEXT/REF/CALL/RET tag。这一点现状是对的，统一 DMAC 之后要保持。

### 3.3 显存与资源

- 4 MiB，`drm_mm` 管理，按 8 KiB GS page 取整（`gs_vram.c:102`）。
- 支持 PSM 全表（CT32/24/16/16S、GPU24、T8/T8H、T4/T4HL/T4HH、Z32/24/16/16S），`gs_ioctl.c:28` 的 `bpp` 表覆盖其中大部分；`RESOURCE_CREATE` 还会为 CLUT 单独分配 block。
- 但 `include/uapi/drm/gs_drm.h` 只导出了 `CT32/CT16/Z32/Z24/Z16` 五个 PSM 常量，T8/T4/CT24 等没有 UAPI 名字——用户能传魔数，但没有稳定 ABI。
- **没有 bit-plane 复用**：T8H/T4HL/T4HH 在分配器里被当作独立整页，无法覆盖到已有 T8/T4 页的低位；PSMT8H 那种“同一页两部分给不同纹理”的用法做不了。
- **没有 VRAM-only BO**：所有 BO 都是 shmem；`RESOURCE_CREATE` 只是“EE 内存 + VRAM 影子”。`BO_MARK(GPU_RESIDENT)` 不触发上传。
- **没有迁移/驱逐**：`gs_vram_free` 等整个 `gs->sequence` 排空（`gs_gem.c:27`），粒度粗但安全。

### 3.4 多进程与状态隔离

- 没有 per-fd context：`gs_device` 全局一份 `submit_lock`，GS 寄存器本身是全局状态。
- 每次 `SUBMIT` 只重发 FRAME/ZBUF 的 5 qword 环境包；PRIM/TEST/ALPHA/TEX0/CLAMP 等由用户包自己负责。
- 因此两个客户端交替提交时，未显式设置的状态会串。P0 最小可行契约：**一次 SUBMIT 必须自带完整状态**（driver 不承诺跨 submit 保留任何寄存器）；后续再加 per-fd context + 状态影子/差量重发。

### 3.5 PRIME 与 dma-buf

- `DRM_GEM_SHMEM_DRIVER_OPS` 提供 `drm_gem_shmem_prime_import_no_map`；导出走 `drm_gem_prime_export` 默认路径（`obj->funcs->export` 为空时）。
- 所以 shmem BO 的 import/export 在框架上是通的，但：
  - 导出的是 **EE 侧内存**，不是 GS 显存；
  - 没有 dma-buf 生命周期与 VRAM 绑定/驱逐的联动；
  - 没有 fence 附着，跨设备读写会竞态；
  - 没有 `dma_buf_attachment` 的 GS 专用 `move_notify`。
- 结论：PRIME 可以作为 EE 域交换机制；GS 驻留必须另做，不要靠“导出 BO 就等于共享显存”。

### 3.6 显示：KMS 骨架有，modeset 是空壳

`gs_crtc.c:374` 的 `gs_mode_program()` 直接 `return 0`，注释写明“计算的 timing 未验证，编程会让显示变黑；PCSX2 报 480i FIELD，而 framebuffer 是非隔行扫描；在表校验前保留 loader 安装的模式，只编程 display buffer”。

`gs_transfer.c:419` 再把 `DISPFB1/2` 都指到同一个 buffer，并注明“loader 让 circuit 2 保持 enabled，它是当前能稳定扫描的电路”。

这意味着：

- 现在能出画面，依赖 loader/BIOS 留下的 SMODE/SYNCH/PMODE；
- `gs_mode_program_timing()` 是 `__maybe_unused` 的死代码；
- 所谓“两套 display read circuit 做成 DRM plane”现在只是同一 buffer 镜像，不能当两个 plane/两个输出；
- P1 若要真做 modeset，必须先校正 timing 表并在 PCSX2/真机分别验证，否则会回到黑屏。

### 3.7 P0 的 render fence 设计建议

1. `SUBMIT` 尾部由内核注入一个 A+D 包：`REG=0x61 FINISH`（用户不可见，validator 不放行用户版本）。
2. 维护 `finish_submitted` 与 `finish_completed` 两个计数；`request_irq(IRQ_GS_FINISH)`，在 handler 里清 CSR、`dma_fence_signal()`。
3. 每个提交分配一个 `dma_fence`（driver-owned fence context），把 fence 挂到：
   - 目标 BO 的 `resv`（写）；
   - 所有纹理/源 BO 的 `resv`（读）。
4. `WAIT_SEQ` 保持 DMA kick 语义不变；新增 `WAIT_FENCE`/DRM syncobj 作为 render 完成接口。
5. **定位问题**：FINISH 会合并，不能简单“一个 IRQ 完成所有未完成 fence”。两种可行做法：
   - 限制同一时刻只有一个 outstanding FINISH（提交串行化已经接近这个模型）；
   - 或者 FINISH 后接 `SIGNAL`，用 `SIGLBLID` 的 label id 精确对应提交（但 SIGNAL 只保证事件顺序，是否保证绘制完成需要实测）。
6. 在 VU1/XGKICK 开放前，FINISH 只能覆盖 GIF path；VU1 的完成语义要单独设计，不能假设同一个 fence 能覆盖 path1。

---

## 四、统一 EE DMAC 的落地建议

### 4.1 先 core，后 provider

不要一上来就写一个完整的 `dmaengine` provider。当前三个消费者（GIF、SIF0/1、VIF1 reverse）需要的是：

- 通道所有权（claim/release）；
- `DMAC_CTRL/STAT` 的单一 owner；
- 每通道的 completion cookie + IRQ 分发；
- 由内核根据 buffer/offset/length 生成 normal 或 chain 包；
- cache 操作与物理地址转换集中处理。

建议目录：

```
drivers/ps2/dmac.c          # core：寄存器、通道、IRQ、cookie、reset
drivers/ps2/dmac-chain.c    # tag chain 构造/校验（内核私有）
drivers/ps2/dmac-spr.c      # FSPR/TSPR 中转（后续）
drivers/dma/ps2/ee-dmac.c   # 在上面的 core 外包装 DMAengine provider
```

先让 `gif.c`、`sif.c`、`gs_accel.c` 改成调用 core；等三个消费者稳定后再注册 provider，避免为了满足 dmaengine 的语义做虚假抽象。

### 4.2 明确不要宣称的能力

- **没有通用 RAM→RAM copy 通道**。`DMA_MEMCPY` 只能在“SPR 中转”这种特殊路径下做，且是两次传输；不要作为通用能力。
- 没有 IOMMU；所有地址都是物理地址。用户态永远不能提交物理地址、NEXT/REF/CALL/RET tag。
- 不需要强行套 `DMA_SLAVE` 的全部语义；PS2 的外设侧是 GS/VIF/IPU/SIF，握手在设备寄存器里，`dmaengine` 的 slave caps 只能描述一部分。

### 4.3 通道迁移顺序

1. **GIF（ch2）**：把 `gif.c` 的 `CHCR/MADR/QWC` 直写和 `gif_busy/gif_wait` 改成 core 的 kick + cookie；`gs_drm.c` 的 `IRQ_DMAC_GIF` 交给 core 分发。
2. **SIF0/SIF1（ch5/6）**：`sif.c` 已经在用 chain receive（`RECVC_TIE`）和 SIF0 IRQ；改成 core 后，SIF 的 mailbox 语义保持不变。
3. **VIF1 reverse（ch1）**：`gs_accel.c:459` 的直写改成 core 的一次性 slave 传输；`gs_poll_finish()` 的 FINISH 轮询改为 fence 等待（见 3.7）。
4. **SPR（ch8/9）**：在 scratchpad lease 落地后接。
5. **VIF0/VIF1 forward（ch0/1）、IPU（ch3/4）、SIF2（ch7）**：等 VU/IPU/IOP 消费者出现再接。
6. **MFIFO / interleave / stall**：最后做，只给 VIF1 用；没有 VU1 之前没有收益。

### 4.4 `DMAC_CTRL` 的初始化清单

- master `DMAE=1`；
- 每通道 enable 位按 claim 结果置位；
- `PCR` 优先级：GIF/SIF 高于 VIF（先给显示和控制路径）；
- `RCYC` 设一个保守值（如 16）；
- `STADR` 仅在需要 stall 时配置；
- 读回 `DMAC_CTRL/STAT` 做自检，启动日志打印一次。

---

## 五、Memory Domain 与 dma-buf

### 5.1 现状

| Domain | 现有实现 | 缺口 |
|---|---|---|
| `PS2_MEM_EE` | shmem GEM（DRM GS 的 BO） | 没有统一 allocator；只有 DRM 一条路 |
| `PS2_MEM_GS` | `gs_vram`（drm_mm，8 KiB page） | 不是 GEM；不可 mmap；无迁移 |
| `PS2_MEM_IOP` | `iop_alloc/free`（2 MiB） | 无 owner/配额/handle；OHCI 独占 256 KiB |
| `PS2_MEM_SPU2` | 无 | 无驱动 |
| `PS2_MEM_SPR` | 无 | 无 allocator/lease |
| `PS2_MEM_VU0/VU1` | 无 | 无 VU 驱动；且 VU1 data 不可由 EE mmap |

文档里的 `enum ps2_mem_domain` 和 `ps2_mem_alloc/free/pin/unpin/query/transfer/wait` 作为 **kernel internal API** 是对的；但要在 P1 之前先明确三件事：

1. GS/SPU2 的本地 SRAM **不是普通页**，不应进入 `dma-buf` 的 scatterlist；
2. `dma-buf` 只用于 EE 域（V4L2 ↔ DRM ↔ VU 的中间缓冲）；GS 显存用 resource handle；
3. `PS2_MEM_VU0_CODE/VU1_CODE` 也应单列（各 4 KiB/16 KiB），文档只列了 data，漏了 code memory。

### 5.2 dma-buf 的边界

- EE BO → dma-buf：可行（shmem 通用路径），但要加 fence。
- GS BO → dma-buf：只导出 EE 影子；不能承诺“对方写 dma-buf 就等于写 GS 显存”。
- SPU2 RAM → dma-buf：拒绝；用 sample pool handle。
- GS/SPU2 的 `mmap`：拒绝，避免把本地 SRAM 伪装成系统内存。

---

## 六、VU0 / VU1 与 accel 的现实顺序

### 6.1 VU0 macro 可以先做，而且不依赖 DMAC

需要的工作：

1. `arch/mips/kernel/r5900-cop2.c`：COP2 unusable 的 notifier handler；首次访问时置 `ST0_CU2`，按 task 记录 owner。
2. `r5900-vu0-context.S`：保存/恢复 VF0–VF31、VI、ACC、Q/I/R、MAC/STATUS/CLIP；macro 模式不涉及 VU0 data/code memory。
3. `thread_struct` 增加 VU0 状态；`sigcontext`/ptrace regset 暴露；`HWCAP_MIPS_R5900_VU0`；`prctl` 或 lazy 默认策略。
4. 与 micro mode 的所有权互斥：`vu-core` 必须知道 VU0 当前是 macro 还是 micro；micro 运行中不能把 CU2 交给用户。

这一步与 GS/fence 无关，可以并行；做完之后 Pixman/数学库/ps2gl 的标量数学就能直接用 VU0，收益比 VU1 早。

### 6.2 VU1 的前置条件

- `vu-core.c`（唯一硬件所有者）+ VIF1 正向 DMA + microcode 加载（MPG）+ 数据空间布局；
- `XGKICK` 的输出必须走内核模板/校验，不能让任意微程序直接写 GIF；
- `CONFIG_DRM_ACCEL` 未开，`/dev/accel/accel0` 不存在；如果先走 DRM render node，需要决定 VU1 任务挂在 GS 设备还是独立 accel 设备；
- `DRM_GS_PARAM_VU1` 目前是 0，不能作为能力探测。

建议顺序：VU0 macro → VU1 geometry（先受信模板）→ VU1 compute（通用微程序 + watchdog）。不要先做“通用 VU compute”再补 geometry，因为 GL 的 T&L 是最近的目标。

---

## 七、IOP / SPU2 / IPU / 外设

### 7.1 IOP

已有的是“库 + RPC”，不是“总线”：

- `sif_rpc`/`sif_cmd`：service id 多路复用已经存在；
- `iop_alloc/free`、`iop_phys_to_bus`、`iop_module_request`（request_firmware + SIF 加载）；
- `iop-irq.c`：IOP IRQ → EE IRQ 的 relay；
- 消费者：OHCI（IOP heap DMA）、PATA（ata.irx）、gamepad（gamepad.irx）、DEV9（revision）。

缺的是：

- `ps2_iop_bus_type` / service registry：建议只做“service id + 版本 + 资源”的注册表，不要套 rpmsg/virtio；
- 配额与 owner：`iop_alloc` 目前无 owner，OHCI 拿 256 KiB 是隐式约定；
- `CONFIG_PS2_IOP` 未启用，当前镜像里这些代码都不在；
- 普通用户态不应能加载任意 IRX（现在也没有入口，保持）。

### 7.2 SPU2

- 当前零代码，且 `CONFIG_SND` 未开；
- SPU2 是 IOP 侧设备，ALSA 驱动要么走 IOP RPC（libsd），要么直接映射 IOP 寄存器窗口；前者依赖 IOP service bus；
- 建议先做 PCM + hwdep（voice/sample/pitch/ADSR），**不要**把 SPU2 RAM 当纹理池：2 MiB 与音频采样/混响/流缓冲争用，生命周期和一致性都不划算；
- “SPU2 硬件 voice 对游戏收益大”这个判断是对的，但它是 P3，不是 P2 的前置。

### 7.3 IPU

文档说“IPU 不是现代 VPU，运动补偿/参考帧管理仍需 EE/VU/用户态”，这点是对的；但由此推出的“V4L2 stateless decoder”不成立：

- V4L2 stateless 要求硬件完成包括运动补偿在内的整块解码；IPU 只做 VLD/IQ/IDCT/CSC，没有 MC；
- 因此 IPU 不能作为一个合格的 stateless decoder 节点；
- 可行的是 V4L2 M2M：输入压缩块/系数，输出 YCbCr/RGB，配 dma-buf；或者一个自定义的“IPU CSC/IDCT”mem2mem 设备；
- 先做 CSC + dma-buf 是对的；完整 MPEG2 解码应作为“用户态 + IPU 加速”的库，而不是内核 decoder。

### 7.4 外设现状

| 设备 | 代码 | 配置 | 依赖 |
|---|---|---|---|
| USB OHCI | `ohci-ps2.c` | 未开 | IOP heap + IOP IRQ |
| PATA HDD | `pata_ps2.c` | 未开 | `ata.irx` + IOP heap |
| Gamepad | `gamepad.c` | 未开 | `gamepad.irx` + SIF |
| DEV9 Eth | 无 | — | 需 SMAP 驱动/固件 |
| CD/DVD | 无 | — | cdvdman/SCMD 扩展 |
| Memory Card | 无 | — | mcman/SIO2 |
| i.LINK | 无 | — | 型号探测 |
| PC Card | 无 | — | 型号探测 |

机型探测现在只有 `scmd_read_machine_name()`（`identify.c`），可作为 PC Card/i.LINK 的开关依据，但还没有任何消费者。

---

## 八、源码组织评审

文档建议的目录大方向可以，但有几处应调整：

1. **`drivers/dma/ps2/` 之前先有 `drivers/ps2/dmac.c`**：core 属于 PS2 平台，不属于通用 DMA 子系统；provider 只是包装。
2. **`drivers/ps2/vu-core.c` 与 `drivers/accel/ps2/` 不要同时起步**：VU0 macro 在 `arch/mips/kernel/`，VU1 才需要 `drivers/accel`；先 arch 后 accel。
3. **`gs_fence.c`/`gs_context.c` 可以先合进 `gs_cmd.c`/`gs_drm.c`**，等 fence/context 稳定后再拆文件，避免过早碎片化。
4. **`include/uapi/linux/ps2_resource.h` 暂缓**：内存域 API 先 kernel internal；GS 资源继续用 `gs_drm.h`，VU 用 `ps2_vu_accel.h`。
5. **`arch/mips/ps2/devices.c` 需要按机型条件注册**：现在无条件注册 iop/ohci/pata/gs/gs-drm/rtc；PC Card/i.LINK 必须探测后再 `platform_device_register`。
6. **`sound/ps2/` 与 `drivers/media/platform/ps2/` 在 P3 之前不要建空目录**；配置和依赖（SND/MEDIA）会拖大镜像。

---

## 九、修正后的 P0–P3

### P0（先做，且能独立验证）

1. **DMAC core**
   - `drivers/ps2/dmac.c`：`DMAC_CTRL` 初始化、通道 claim、IRQ 分发、cookie、reset；
   - 迁移 GIF → SIF0/1 → VIF1 reverse；
   - 删除三处直写 `CHCR` 与 `virt_to_phys`；
   - 在 PCSX2 与真机（若可）各跑一次三角形 + 上传 + DOWNLOAD 回读。
2. **GS 完成语义**
   - 内核注入 FINISH；`IRQ_GS_FINISH`；`dma_fence` + `resv`；
   - `WAIT_BO` 真正生效；`WAIT_SEQ` 保持 DMA 语义；
   - 解决 FINISH 合并的定位问题（单 outstanding 或 SIGNAL id）。
3. **单 IRQ owner**
   - 移除/改写 `drivers/ps2/gs.c` 的 `gs_irq_init()` 与 `gif_reset()`；当前 DRM 先 probe 成功、legacy 后 probe 拿 `-EBUSY` 但忽略（`gs.c:304` FIXME）；
   - 只允许一个驱动拥有 `IRQ_INTC_GS` + `IRQ_DMAC_GIF`。
4. **GS 状态契约**
   - 明示“一次 SUBMIT 自带完整状态”，或加 per-fd context；
   - 在此之前不要把多进程并发当作已支持。
5. **配置**
   - 打开 `CONFIG_DMADEVICES`（provider 需要）；其余 MEDIA/SND/DRM_ACCEL 先不开。

### P1（GS 体系与 VU0）

- GS：VRAM-only BO、迁移/驱逐、residency query、bit-plane（PSMT8H/T4HL/T4HH）、PSM UAPI 补全、PRIME 驻留语义；
- 显示：timing 表校验后再启用 `gs_mode_program_timing()`；在此之前明确“依赖 loader 模式”的 quirk；
- VU0 macro：COP2 context、HWCAP、sigcontext/regset、lazy ownership；
- 之后才做 VU1 geometry（VIF1 正向、vu-core、受信模板、XGKICK）。

### P2

- SPR lease（整块 16 KiB 独占起步，退出回收，DMA 未完成禁释放）；
- VU1 compute（通用微程序 + watchdog + 超时）；
- IOP service registry + `CONFIG_PS2_IOP` 启用；先 PATA/gamepad/OHCI 回归；
- SPU2 PCM + hwdep（P3 再谈 voice/sample pool）。

### P3

- IPU M2M（CSC/IDCT）+ dma-buf；
- SPU2 完整 voice/ADSR/effect；
- SMAP/CDVD/Memory Card/型号探测；
- perf tracepoints（DMA queue、VU job、GS FINISH、IOP RPC 延迟）。

---

## 十、需要确认的决策点

1. **DMAC 的归属**：先 `drivers/ps2/dmac.c` core，还是一步到位 `drivers/dma/ps2` provider？
2. **render fence 的定位**：限制单 outstanding FINISH，还是 FINISH+SIGNAL 用 `SIGLBLID`？
3. **GS 多进程契约**：P0 采用“每次 SUBMIT 自带完整状态”，还是直接做 per-fd context + 状态影子？
4. **VU1 的入口**：挂在 `gs-drm` render node 下（复用 `gs_drm.h`），还是独立 `/dev/accel/accel0`？
5. **镜像预算**：32 MiB 是否仍是硬约束？这决定 MEDIA/SND/DRM_ACCEL 能否同时开。
6. **真机验证**：P0 是否要求真机（不是 PCSX2）通过？`DMAC_CTRL` 这类问题只有真机能证伪。

---

## 附录：关键证据索引（HEAD `7b45cf12d`）

- GS UAPI：`include/uapi/drm/gs_drm.h:26-252`
- VU1 参数：`drivers/gpu/drm/gs/gs_ioctl.c:75`
- `WAIT_BO`：`drivers/gpu/drm/gs/gs_ioctl.c:86`
- `BO_MARK`：`drivers/gpu/drm/gs/gs_ioctl.c:113`
- 资源创建/CLUT：`drivers/gpu/drm/gs/gs_ioctl.c:142`
- PSM bpp 表：`drivers/gpu/drm/gs/gs_ioctl.c:28`
- VRAM 4 MiB：`drivers/gpu/drm/gs/gs_vram.c:114`
- 8 KiB page：`drivers/gpu/drm/gs/gs_vram.c:102`
- 允许寄存器表：`drivers/gpu/drm/gs/gs_cmd.c:92`
- SUBMIT 校验：`drivers/gpu/drm/gs/gs_cmd.c:435`
- DMA 完成：`drivers/gpu/drm/gs/gs_cmd.c:889`
- SYNC 等 DMA：`drivers/gpu/drm/gs/gs_cmd.c:1100`
- VIF1 reverse：`drivers/gpu/drm/gs/gs_accel.c:459`
- FINISH 轮询：`drivers/gpu/drm/gs/gs_accel.c:444`
- DISPFB1/2 同 buffer：`drivers/gpu/drm/gs/gs_transfer.c:419`
- modeset no-op：`drivers/gpu/drm/gs/gs_crtc.c:374`
- timing 死代码：`drivers/gpu/drm/gs/gs_crtc.c:381`
- GS IRQ 定义：`drivers/ps2/gs-irq.c:44`
- IMR/CSR unmask：`drivers/ps2/gs-irq.c:24`
- GS IRQ 初始化：`drivers/ps2/gs-irq.c:76`
- legacy gs probe：`drivers/ps2/gs.c:300`
- GIF kick：`drivers/ps2/gif.c:136`
- virt_to_phys：`drivers/ps2/gif.c:154`
- SIF DMAC：`drivers/ps2/sif.c:283`
- DMAC 寄存器：`arch/mips/include/asm/mach-ps2/dmac.h:29-152`
- DMAC_CTRL 定义（全树无写）：`arch/mips/include/asm/mach-ps2/dmac.h:146`
- DMAC IRQ 初始化：`arch/mips/ps2/dmac-irq.c:87`
- 平台设备：`arch/mips/ps2/devices.c:26-130`
- IOP heap：`drivers/ps2/iop-heap.c:49`
- IOP 地址转换：`drivers/ps2/iop-memory.c:26`
- IOP module 加载：`drivers/ps2/iop-module-request.c:710`
- IOP sysfs 只读：`drivers/ps2/iop-module-sysfs.c:165`
- PATA 依赖 ata.irx：`drivers/ata/pata_ps2.c:409`
- OHCI IOP heap：`drivers/usb/host/ohci-ps2.c:28`
- gamepad FF：`drivers/ps2/gamepad.c:125`
- gamepad 加载：`drivers/ps2/gamepad.c:421`
- SCMD 关机/RTC/机型：`arch/mips/ps2/scmd.c:45`、`arch/mips/ps2/reboot.c`
- Timer0 clockevent：`arch/mips/ps2/time.c:150`
- R5900 CPU options：`arch/mips/kernel/cpu-probe.c:1191`
- FPU HWCAP：`arch/mips/kernel/cpu-probe.c:1999`
- `HWCAP_MIPS_R5900_FPU`：`arch/mips/include/uapi/asm/hwcap.h:21`
- prctl 82/83：`include/uapi/linux/prctl.h:421-425`
- FPU lazy/ACC：`arch/mips/include/asm/fpu.h:48`、`arch/mips/kernel/process.c:915`
- MMI 128-bit GPR：`arch/mips/include/asm/processor.h:240`
- MMI ptrace regset：`arch/mips/kernel/ptrace.c:860`
- MMI sigcontext 扩展：`arch/mips/kernel/signal.c:270`
- MMI SA/HI1/LO1 保存：`arch/mips/include/asm/stackframe.h:185`、`:432`
- COP2 notifier：`arch/mips/kernel/traps.c:1549`
- `cop2_present=0`：`arch/mips/include/asm/cop2.h`
- GIF FINISH/NOP 地址：`arch/mips/include/uapi/asm/gs.h:158`
- 配置未开：`.config:308`（PS2_IOP）、`:967`（PATA_PS2）、`:1580`（MEDIA_SUPPORT）、`:1707`（DRM_ACCEL）、`:1873`（USB_OHCI_HCD_PS2）、`:2135`（DMADEVICES）
