# EE DMAC / GS render fence 实施状态

基线：`/shared/linux-mips`，分支 `ps2-7.4-port`，HEAD `6884d3bf9`。

## 已提交的五个改动

1. `d1411d654 drm/gs: retire render fences from FINISH+SIGNAL`
   - SUBMIT 允许 `SYNC | FENCE`。
   - `struct gs_signal` 改为 `mask:32 + id:32`，SIGNAL 的 `SIGID` 能真正写入。
   - `gs_fence_*`、`DRM_GS_PARAM_RENDER_SEQUENCE`、FINISH/SIGNAL IRQ。
   - legacy `gs_irq_init()` 幂等，避免二次写回 IMR。
2. `c284f8514 dma: add PS2 EE DMAC provider`
   - `drivers/dma/ps2/ee-dmac.c`、`include/linux/ps2-dmac.h`。
   - GIF 的 `gif_submit_async()/gif_busy()` 改走 provider。
3. `a2833a4a1 dma: own PS2 DMAC channel IRQs`
   - provider 在 `subsys_initcall` 直接持有 VIF0..TSPR 共 10 条通道 IRQ。
   - 持久 client 注册接口；GIF/SIF0/GS 不再各自 `request_irq()`。
4. `fd53cbb48 dma: add GIF tag helper and migrate VIF1/SIF channels`
   - `ps2_ee_dma_prep_tag()`，`gs_emit_tag()`、`gs_emit_env()`、render fence 包统一用它。
   - `gs_vif1_receive()` 改用 `ps2_ee_dmac_busy/start/stop`，删除本地 VIF1 DMAC 宏。
   - SIF0/SIF1 的 busy/start/restart/stop 改走 provider；SIF0 用 `ps2_ee_dmac_restart()` 重新 arm，SIF1 用 `DMAC_CHCR_SENDN`。
   - `PS2_IOP`、`PS2_GS`、`DRM_GS` 加 `select PS2_EE_DMAC`。
5. `6884d3bf9 drm/gs: run VIF1 downloads beside the GIF packet`
   - `gs_device` 增加独立 `download` DMA buffer，不再与 GIF packet 共用 `package.buffer`。
   - DOWNLOAD 改为先异步 kick GIF packet，再 arm VIF1，最后等 VIF1 DMA 完成并回收 GIF sequence。
   - `VIF1_STAT` 用 KSEG1 别名访问，修正误把 `FQC` 当 busy 的掩码；去掉 PCSX2 不建模的 CSR FINISH 轮询。

## 已验证

- s163 内核（上述四个改动之后）在 PCSX2 上启动，kernelloader 的 SIF0/SIF1 加载链正常，GIF 提交正常。
- `init32`：先提交红三角，轮询 `DRM_GS_PARAM_RENDER_SEQUENCE`，读到非 0 后提交绿三角；s163 截图同时出现红、绿，说明 FINISH+SIGNAL fence 已由用户态读回。
- 更早的 s161/s162 证明 provider 打印 `ps2-dmac: 10 channel IRQs claimed`，且红+绿仍在。
- `GS_ACCEL SOLID`（op=3）在 PCSX2 上返回 0，资源创建返回 0，`gs-resource off=1228800 size=16384`。
- s180（`6884d3bf9`）在 PCSX2 上实测 DOWNLOAD：`gs-download: commit=0`、`start=0`、`wait=0`，`first=00000000ff000000`；用户态 `p` 的低字节为 `0xff`，说明 GS local-to-host 数据已经由 VIF1 落到独立 buffer 并复制回用户 mapping。
- s181（`init37`）把下载后的标记改成不透明白色：最终 `GS_SUBMIT` 返回 `f0`，但白色三角形仍未出现。这排除了“最后一笔提交被拒绝”，将问题缩小到下载后的 GS 状态/PRIM 或显示路径，而不是 VIF1 数据搬运。

## 未闭环

- VIF1 DOWNLOAD 的 DMA 路径已在 s180 跑通；但 s180/s181 的最后一步标记三角形没有出现在截图里。s181 已证明该 `GS_SUBMIT` 返回 0，问题不在提交 ioctl 本身，仍需查下载后的 GS 状态/PRIM 或显示路径。
- `init36` 的 `p` 值为带 alpha 的 CT32 像素（低字节 `0xff`），不是纯 `0xff`；原始成功判据只看低字节，保持宽容。
- `WAIT_BO` 已不是空实现：`gs_wait_bo_ioctl()` 使用 `dma_resv_wait_timeout(..., DMA_RESV_USAGE_WRITE, ...)`；`gs_submit_render_fence()` 会把 fence 加到 target/zbuf 的 `DMA_RESV_USAGE_WRITE` 和 resource 的 `DMA_RESV_USAGE_READ`。已写好 `init38`（批量三角形 + FENCE-only submit + 1 ms/1 s 两次 WAIT_BO），但 PCSX2 在 38–40 s 处两次停在早期启动，未拿到 `w1/w2` 结果；WAIT_BO 仍不能算实测。
- SIF2 在当前树中没有直接寄存器消费者，provider 只覆盖了它的 IRQ；没有实际迁移点。
- provider 仍是私有 `ps2_ee_dmac_*` API，没有注册完整 `dma_device` / 10 个 vchan。
- 未测试 fence 序号回绕、大 sequence、`SIGLBLID` 只取低 32 位的边界。
