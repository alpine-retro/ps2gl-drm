# GS DRM 缺口核对

对照：`/shared/linux-mips`，`ps2-7.4-port`，HEAD `7b45cf12d`。

先纠正前提：**“KMS、Framebuffer、Mode Setting、Page Flip 都完成了”这个判断不成立。**

- Framebuffer/fbcon 是真的完成了（含 damage 行上传）。
- KMS 只有骨架：`gs_crtc.c:412` 的 `enable_vblank` 直接 `return 0`，全树没有 `drm_crtc_vblank_on/off`。
- Mode Setting 是空壳：`gs_crtc.c:374` 的 `gs_mode_program()` 直接 `return 0`，注释写明 timing 未验证、继续用 loader 留下的模式；`gs_mode_program_timing()` 是 `__maybe_unused` 死代码。
- Page Flip 没有 vblank 同步：`gs_plane.c` 在 `atomic_update` 里直接 `drm_crtc_send_vblank_event()`，不等 VSYNC；`gs_vsync_irq` 只调 `drm_crtc_handle_vblank()`，但 vblank 从未 enable。翻转完成事件是“立即”的，可能撕裂。

所以下面的核对，是按“真实代码”而不是按“模块名”做的。

---

## 一、你列的 12 个模块逐条核对

状态：**已有**＝主体可用；**半**＝有路径但缺关键语义；**缺失**＝没有。

| 模块 | 你的优先级 | 现状 | 现有实现 | 真正缺什么 | 修正优先级 |
|---|---|---|---|---|---|
| GEM BO | P0 | 已有 | `gs_gem.c`：`drm_gem_shmem_object`、dumb create、mmap/vmap/pin/get_sg_table、`DRM_GEM_SHMEM_DRIVER_OPS` | 无 per-BO fence；无自有 export op（通用 export 能走，但没有 VRAM 语义）；无 GEM context | P0 补 fence/lifecycle |
| VRAM Manager | P0 | 已有主体 | `gs_vram.c`：`drm_mm` 管 4 MiB、8 KiB 页粒度、CLUT block、free query | 无迁移/驱逐、无 VRAM-only BO、无 bit-plane 复用、无 per-BO residency query | P0 只补 residency+fence；迁移/bit-plane 放 P1 |
| Command Submission | P0 | 已有主体 | `gs_cmd.c`：校验、私有副本、4 个 slot、16 个 kick、可选 SYNC、`submit_lock` | 无 render fence；DMAC 直写；无 scheduler；无 per-fd context | P0 接 DMAC + fence |
| Command Validator | P0 | 已有，较完整 | `gs_cmd.c`：地址白名单、packed/reglist/image 校验、TEX0/bitblt 资源标记、TRX 边界与字节数；FINISH/SIGNAL/LABEL 对用户封禁 | 未校验 local→local 的 `spsm/dpsm` 位深一致；XYZ/UV 范围未查（GS 会 clamp）；无 VU1/XGKICK 路径 | P0 补两处；VU1 验证器 P2 |
| Fence | P0 | 缺失 | 只有 DMA kick 的 `sequence/completed` 和 `WAIT_SEQ`；`WAIT_BO` 等 `dma_resv` 但从不加 fence，实际空等 | 无 `dma_fence`、无 `resv`、无 syncobj、无 FINISH/SIGNAL 完成事件、无 per-BO fence | **P0** |
| Texture Upload | P0 | 已有（有限） | `DRM_GS_OP_UPLOAD` + `gs_upload_fb`（GIF image mode，逐行/差分，`dma_cache_wback`）；raw SUBMIT 也可 | `gs_cpp()` 只认 CT16/其余按 4B；T8/T4/T4HL/T4HH 的 rowbytes/掩码未实现；同步逐块，无 fence | P0 只保证 CT；索引格式 P1 |
| VRAM Blit | P0 | 已有 | `DRM_GS_OP_COPY`：local→local，同 PSM、宽度对齐、边界检查 | GS 本身不支持跨位深；无 fence；无格式转换（不需要） | P0 补 fence，功能上已完成 |
| Texture Readback | P1 | **已实现**，不是待做 | `DRM_GS_OP_DOWNLOAD`：`FINISH` 轮询 + VIF1 反向 DMA + cache invalidate | CT 之外 PSM 行宽算错；同步轮询；无 fence；用户 SUBMIT 的 local→host 被 `-EOPNOTSUPP` 封掉 | 保持 P1，补 fence/PSM |
| Context Management | P1 | 缺失 | 全局 `submit_lock`；GS 寄存器全局；每次 SUBMIT 只重发 FRAME/ZBUF 环境包 | 无 per-fd context、无状态影子/恢复；多进程会串态 | P1 |
| PRIME / DMA-BUF | P1 | 半 | shmem GEM 的 import/export 通用路径可用 | 无 export op/自定义 dma-buf ops；无 GS residency、无 move_notify、无 fence；导出的是 EE 影子，不是 GS 显存 | P1 |
| VIF1 / VU1 Submission | P2 | 缺失（反向已有） | VIF1 反向用于 DOWNLOAD（`gs_accel.c:459`）；`DRM_GS_PARAM_VU1=0` | 无 VIF1 正向、无 VU core/microcode、无 XGKICK 模板、无 DRM accel | P2（若近期目标是 ps2gl T&L，可提前到 P1 后段） |
| DRM Scheduler | P2 | 缺失 | `submit_lock` + slot/kick FIFO | 无 `drm_sched` entity/job、无 timeout/fairness | P2 |

**数一下：12 项里已有 7 项（GEM、VRAM、Submission、Validator、Upload、Blit、Readback），半 1 项（PRIME），缺 4 项（Fence、Context、VU1、Scheduler）。**

所以你的 P0 不是“补 7 个模块”，而是：

- 补 1 个真模块：**Fence**；
- 补 1 个集成：**DMAC provider 接管 GIF/SIF/VIF1**；
- 补 2 个 KMS 正确性问题：**vblank/page flip、modeset**；
- 补 1 个 UAPI/生命周期问题：**BO residency/fence、GET_CAPS/QUERY_BO/PSM 常量**。

---

## 二、表里没列、但 DRM 必须补的东西

### 2.1 单一 IRQ owner

`drivers/ps2/gs.c:300` 的 legacy probe 仍调 `gs_irq_init()` 和 `gif_reset()`；`gs_drm.c:157` 也调 `gs_irq_init()`。当前是 DRM 先 probe 成功、legacy 后 probe 拿 `-EBUSY` 但忽略错误（`gs.c:304` FIXME）。结果：

- `IRQ_INTC_GS` 的 cascade 只能有一个 owner；
- legacy 的 `gif_reset()` 可能在 DRM 已经启动后复位 GIF 通道；
- 一旦以后要加 FINISH/SIGNAL IRQ，会再撞一次。

P0 必须先收敛成“GS 中断只属于 gs-drm”。

### 2.2 vblank / page flip

缺三件事：

1. `gs_crtc.enable_vblank/disable_vblank` 是空函数；没有 `drm_crtc_vblank_on/off`；
2. `gs_vsync_irq` 只 `drm_crtc_handle_vblank()`，不处理 `crtc->state->event`；
3. `gs_plane_atomic_update()` 直接 `drm_crtc_send_vblank_event()`，翻转完成不是 VSYNC 时刻。

修法：在 CRTC enable/disable 里调 `drm_crtc_vblank_on/off`；VSYNC IRQ 里 `drm_crtc_handle_vblank()` 后检查并发送 `crtc->state->event`；plane 的 atomic_update 不再直接发事件。否则 `modetest`/`page_flip` 的完成时序和 vblank timestamp 都不可信。

### 2.3 Mode Setting

`gs_mode_program()` 是 no-op，`gs_mode_valid()` 对任何 mode 返回 `MODE_OK`（FIXME）。这导致：

- 任何 modeset 都不会真正改 timing，只是换 DISPFB；
- 依赖 loader 的 SMODE/SYNCH/PMODE；
- `gs_mode_program_timing()` 的 timing 表未验证，一开就黑屏（注释已写明）。

P0 不建议直接打开 timing；先在 `gs_mode_valid()` 里限制到“当前 loader 模式”，并把这个 quirk 写进 UAPI/文档；P1 再校验 timing 表。

### 2.4 UAPI 完整性

- `include/uapi/drm/gs_drm.h` 只导出了 5 个 PSM 常量（CT32/CT16/Z32/Z24/Z16），但内核实际接受 T8/T8H/T4/T4HL/T4HH/CT24/CT16S 等；用户只能传魔数。
- 没有 `GET_CAPS`（VU1、render fence、PSM 支持位）。
- 没有 `QUERY_BO`（residency、VRAM offset、fence 状态）。
- 没有 `WAIT_FENCE`/syncobj。
- `WAIT_BO` 语义目前是假的；在 P0-5 之前应标 experimental 或返回 `-EOPNOTSUPP`。

### 2.5 缓存一致性与 DMA mapping

现状是手工 cache 操作：

- `gif.c:154`：`virt_to_phys()` + `dma_cache_wback()`；
- `gs_accel.c:459`：`virt_to_phys()` + `dma_cache_wback_inv()` / `dma_cache_inv()`；
- `gs_transfer.c`：`dma_cache_wback()`（上传路径）。

统一 DMAC 后应改为 `dma_map_sg()`/`dma_sync_sg_for_device/cpu()`（PS2 无 IOMMU，但 cache 维护仍需要），并且所有 BO 的 DMA 映射要有 owner 和生命周期。

### 2.6 错误恢复

- `gs_wait_sequence()` 默认 2 s，超时只返回 `-ETIMEDOUT`，不复位 GIF/GS；
- `gif_wait()` 1 s 后 `gif_reset()`，但 GS 的 FRAME/ZBUF/TEX0 状态不会重建；
- ACCEL 的 SOLID/COPY/UPLOAD 只等 DMA，不等 GS 绘制（`gs_pkg_commit` 用 `sync=true` 等的是 DMA kick）；只有 DOWNLOAD 等 FINISH。

fence 落地时要把“超时→fence error→通道复位→下一次提交重建状态”定义清楚，否则一次超时会让后续所有提交读到脏状态。

---

## 三、修订后的 P0 / P1 / P2

### P0（DRM 侧，按提交顺序）

1. **DMAC provider**（`drivers/dma/ps2/ee-dmac.c`）：`DMAC_CTRL` 初始化、10 通道 claim、per-channel IRQ/cookie、`ps2_ee_dma_prep_tag()` 私有 API；先不接消费者。
2. **GIF 转 provider**：`gif.c` 不再直写 `CHCR/MADR/QWC`；保留 GIF 包构造在 `drivers/ps2/gif.c`，provider 只搬字节。
3. **SIF 转 provider**：SIF0/1 的 chain receive 保持 mailbox 语义。
4. **VIF1 reverse 转 provider**：`gs_accel.c` 的 DOWNLOAD 路径改 client。
5. **Fence**：FINISH+SIGNAL + `dma_fence` + `resv`；`WAIT_BO` 真起来；`WAIT_SEQ` 不变；按需发 FINISH，不是每个 SUBMIT 都发。
6. **单 IRQ owner + vblank/page flip**：去掉 legacy `gs_irq_init/gif_reset`；enable vblank；VSYNC 发 flip event。
7. **UAPI**：`GET_CAPS`、`QUERY_BO`、PSM 常量；`WAIT_BO` 标 experimental 直到 5 完成。

### P1

- Context Management：per-fd `gs_file` + 状态影子/恢复（或先维持“每次 SUBMIT 自带完整状态”的契约）。
- VRAM：迁移/驱逐、VRAM-only BO、bit-plane（PSMT8H/T4HL/T4HH）、residency query。
- PRIME：dma-buf ops + residency/move_notify + fence；导出只对未绑定 BO 开放。
- Texture upload/readback：补 T8/T4 的 rowbytes/掩码；T4HL/T4HH 的 local→host 按硬件限制拒绝。
- syncobj/timeline。
- Modeset timing 校验。

### P2

- `drm_sched`：per-file entity、job timeout、fairness。
- VIF1/VU1 submission：VIF1 正向 + vu-core + microcode + XGKICK 模板。

---

## 四、DMAC 放 `drivers/dma` 做 provider：可以，但有两个前提

你的决定没问题，`drivers/dma/ps2/ee-dmac.c` 作为 provider 是正确的位置。但要注意：

1. **dmaengine 表达不了 PS2 的 tag chain**。`NEXT/REF/CALL/RET`、ASP、TTE、SPR 双通道都不是标准 `slave_sg` 能描述的。provider 旁边必须保留 PS2 私有客户端 API（例如 `ps2_ee_dma_prep_tag()`、`ps2_ee_dma_spr_copy()`），消费者用这个，不直接碰寄存器。
2. **不要 advertise `DMA_MEMCPY`**。EE DMAC 没有通用 RAM→RAM copy；SPR 中转是两次传输，最多作为 quirk，不作为通用能力。
3. **通道 caps 要诚实**：ch0/1 VIF、ch2 GIF、ch3/4 IPU、ch5/6 SIF、ch7 SIF2、ch8/9 SPR；方向、chain、cyclic 能力各不相同。`dma_device` 可以一个，`dma_chan` 十个。
4. **IRQ 归属**：`IRQ_C0_DMAC` 的 cascade 仍由 `arch/mips/ps2/dmac-irq.c` 持有；provider 只 request 每通道的 `IRQ_DMAC_*`，不要抢 cascade。
5. **`CONFIG_DMADEVICES` 当前是关的**（`.config:2135`），打开会引入 dmaengine core；这属于 P0 的配置变更。
6. `DMAC_CTRL` 在 `dmac.h:146` 只有地址、没有位定义；provider 要补 master DMAE、per-channel enable、`RCYC`、`PCR`，并在 probe 时读回自检。

消费者迁移顺序：GIF → SIF0/1 → VIF1 reverse；之后再 VIF1 forward/IPU/SPR。GIF 包构造、SIF mailbox、VIF unpack 这些协议层留在各自驱动，provider 只负责搬运和完成事件。

---

## 五、FINISH fence：用后者，但完成点放在 SIGNAL

你问“FINISH fence 用后者？”——**是，用 FINISH+SIGNAL 的组合；但要把 fence 的完成点放在 SIGNAL IRQ 的 `SIGLBLID.sigid` 上，而不是直接拿 FINISH 电平中断当完成事件。**

### 5.1 为什么不能只用 FINISH IRQ

`IRQ_GS_FINISH` 是电平中断，而且会合并：多次 FINISH 在 handler 之前发生，只会看到一次 `CSR.finish=1`；ack 之后，后面已经执行完的 FINISH 事件可能不会再补一次中断。于是：

- 不知道这次 IRQ 对应哪一批提交；
- 如果一次完成多个 fence，可能漏掉后面的；
- 如果只完成最老的一个，后面那个可能永远等不到第二次 IRQ。

### 5.2 为什么不用“单 outstanding FINISH”

单 outstanding 可以规避归属问题，但每个 batch 都要等 GS 排空才能提交下一批，CPU/GIF 喂数据的流水线会被打断；对 ps2gl 的帧提交不划算。只在“需要 fence”的提交上发 FINISH 也不够，因为仍然可能有两个 fence 同时在飞。

### 5.3 推荐的实际序列

每个需要 render fence 的提交，在用户包之后由内核追加：

```
... user packets ...
FINISH   (0x61, data 0)      // 等 GS 把之前的绘制排空
SIGNAL   (0x60, id = seq)    // 记录这是哪一批
```

- `FINISH` 负责“绘制完成”；
- `SIGNAL` 负责“身份”，写入 `SIGLBLID.sigid`；
- GS 的 GIF path 按 FIFO 处理，SIGNAL 在 FINISH 之后执行，所以 `sigid` 对应的批次一定已经 drain。

### 5.4 IRQ 处理

- request `IRQ_GS_SIGNAL`（不是只 request FINISH）；
- handler 先读 `SIGLBLID.sigid`，再 ack `CSR.signal`；
- 所有 `seq <= sigid` 的 pending fence 全部 `dma_fence_signal()`；
- `IRQ_GS_FINISH` 可选：只作为超时/诊断，或者在同一 handler 里读一次 `siglblid` 做兜底；
- 如果 SIGNAL IRQ 合并，读取的是最新 id，按“≤ id 全部完成”处理，顺序正确。

### 5.5 需要先验证的两件事

1. **PCSX2 是否实现 SIGNAL→SIGLBLID→IRQ_GS_SIGNAL**。`GSRegs.h` 有 `GIF_A_D_REG_SIGNAL` 和 `SIGLBLID`，但要用一个最小 init/ioctl 测试确认 `sigid` 会更新、IRQ 会到。
2. **FINISH 是否真的“排空绘制”而不是“只处理命令”**。用一个长三角形列表 + FINISH + 立即读回像素来验证；如果 FINISH 不保证 drain，则退回“单 outstanding FINISH”，fence 完成点放 FINISH IRQ，并用序号串行化。

### 5.6 UAPI/实现细节

- `union gif_reg` 目前没有 `signal` 字段（`gif.h:107`），要加 `struct gs_signal { u64 id : 32; ... }`，或者用 raw u64 写 A+D data。
- `gs_emit_ad()` 可以发 SIGNAL/FINISH；`gs_stream_commands()` 之后再追加，避免用户包影响。
- fence 按需发：`DRM_GS_SUBMIT_FENCE` 标志（或 target 需要 readback/复用的时候）；默认提交只返回 DMA-completion 的 `WAIT_SEQ`，避免每批都 drain。
- 目标 BO 挂 `DMA_RESV_USAGE_WRITE`，纹理/源 BO 挂 `READ`；`WAIT_BO` 才有意义。
- 错误路径：超时/复位时 `dma_fence_set_error(-ETIMEDOUT)`，并把后续提交的 GS 状态重建标记置位。

---

## 六、一句话结论

你的 12 项表里，**7 项已经有主体**，真正要新写的是 **Fence**（以及 P1 的 Context、P2 的 VU1/Scheduler）；P0 的重点是把 **DMAC provider、FINISH/SIGNAL fence、单 IRQ owner、vblank/page-flip** 这四件事接进现有代码。DMAC 放 `drivers/dma` 没问题，但要配 PS2 私有 tag-chain API；FINISH fence 用后者，完成点放 SIGNAL 的 `SIGLBLID`，FINISH 只负责 drain。
