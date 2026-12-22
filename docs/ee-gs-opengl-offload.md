# 用 EE + GS 实现 OpenGL offload：可行性研究与设计建议

- 代码基线：`/shared/linux-mips` @ `76f744c8e`（`drm/gs: Drop fbdev and add validated command submission`）
- DDX 基线：`/shared/xf86-video-ps2`（EXA，op-based UAPI，配套 `/shared/linux-mips-2d`）
- 日期：2026-11-28

## 0. 结论摘要

1. **GS 是固定功能光栅器，不是 GPU。** 它没有 T&L、没有顶点/片元着色器、没有 stencil、没有 MSAA、没有 MRT。所谓 "OpenGL offload"，能真正 offload 的只有 **GL 1.x 固定功能管线**，并且必须拆成三段：EE 做状态机与命令打包，VU1 做变换/光照/裁剪/投影，GS 做光栅化/纹理/混合。GL 2.0 及以上的可编程管线在这颗芯片上只能软件模拟，等于没有 offload。
2. **现有 `gs-drm` 的校验白名单已经覆盖了 3D 图元所需的绝大部分 GS 寄存器**（`PRIM`、`RGBAQ`、`ST/UV`、`XYZF2/XYZ2`、`TEX0`、`CLAMP`、`FOG`、`TEX1`、`XYOFFSET`、`PRMODE/PRMODECONT`、`TEXCLUT`、`MIPTBP`、`TEXA`、`FOGCOL`、`TEXFLUSH`、`SCISSOR`、`ALPHA`、`DIMX`、`DTHE`、`COLCLAMP`、`TEST`、`PABE`、`FBA`）。**不改内核就能提交一个三角形 display list**（见附录 A）。
3. 现在限制 GL 的不是 GS 的填充率（640×480@60 只需约 0.1–0.5 ms/帧），而是 **EE 侧的命令打包与提交开销**：每次 `DRM_GS_SUBMIT` 都同步等待 DMA、命令被拷贝两遍、每次 plane 更新都整帧上传 1.2 MB。这三处不修，GL 不可能达到可用帧率。
4. **4 MB eDRAM 是硬约束。** 640×480 下 `CT32` 双缓冲 + `Z32` 要 3.6 MB，只剩 0.5 MB 纹理，不可行；`CT16` 双缓冲 + `Z16` 只要 1.9 MB，还能剩 2.2 MB 给纹理，是默认配置的合理选择。
5. 前端选型有一个绕不开的取舍：**Mesa Gallium 用不上 VU1**。Gallium 的契约是 shader-based —— GL 1.x 固定功能在 `st/mesa` 里也已经被 lower 成 ff 顶点/片元 shader，驱动拿到的是 NIR/TGSI，而不是"矩阵 + 光照参数"。GS 没有 shader，VU1 也没有通用寻址和分支能力，无法执行任意 NIR。因此 Gallium 驱动只能把顶点处理退回 `draw` 模块在 EE 上跑，VU1 只能空转。**要用 VU1 做顶点 offload，就必须自己掌握固定功能 GL 前端**（ps2gl / TinyGL 路线）。
6. 建议按 **P0 内核吞吐与 UAPI → P1 EE 固定功能管线（先出画面）→ P2 VU1 T&L → P3 GL 前端（先 EGL/KMS 直连，再接 X）** 四步推进；P0 里的"合并两套 UAPI"应最先做掉。

## 1. 硬件模型与上限

| 单元 | 关键参数 |
| --- | --- |
| EE（R5900） | 294.912 MHz，32 MB RDRAM（约 3.2 GB/s），16 KB I$ / 8 KB D$ / 16 KB SPR；COP1 实际是 VU0 宏模式，只有单精度 |
| VU0 | 4 KB 微码 + 4 KB 数据，4×FMAC + 1×FDIV；与 EE 紧耦合，可作为 4-wide SIMD 使用 |
| VU1 | 16 KB 微码 + 16 KB 数据，4×FMAC + 1×FDIV；独立运行，VIF1 取数，XGKICK 经 PATH2 出图元 |
| GS | 147.456 MHz，16 个 pixel engine，4 MB eDRAM，内部 2560-bit（1024 写 + 1024 读 + 512 纹理读），48 GB/s |
| GS 填充率 | 2.352 Gpx/s（无纹理/无混合）；1.176 Gpx/s（纹理或 Z/alpha）；0.588 Gpx/s（双纹理） |
| 纹理带宽 | 9.6 GB/s；GIF/PATH3 约 1.2 GB/s（64-bit @147 MHz，理论上限） |
| 显示 | PCRTC 从 eDRAM 直接扫描（DISPFB），page flip 只是改基址 |

**每帧预算（640×480@60，16.7 ms）：**

| 项目 | 估算 | 占帧时间 |
| --- | --- | --- |
| GS 填充（1 纹理 + Z + 混合） | 0.3–0.5 ms | 2–3% |
| GS 显存带宽（1.2 MB 颜色 + 1.2 MB Z 读改写） | <0.1 ms | <1% |
| 命令流（30k 顶点 × 3 qword ≈ 1.4 MB）@1.2 GB/s | 约 1.2 ms | 7% |
| EE draw call（300 次 × 5 µs） | 1.5 ms | 9% |
| VU1 顶点（30k @ 2–4 Mvert/s） | 7.5–15 ms | 45–90% |

结论：**GS 远不是瓶颈，VU1 顶点吞吐是第一瓶颈，EE 的提交/打包是第二瓶颈。** 60 fps 的现实顶点预算是 30–60k/帧（按 2–4 Mvert/s），建议目标定 30k/帧留余量；30 fps 可做到 60–120k/帧。

**显存预算（GS 以 512 个 8 KB page 管理，`gs_vram_pages()` 按 page 阵列取整）：**

| 模式 | CT32×2 + Z32 | 剩余纹理 | CT16×2 + Z16 | 剩余纹理 |
| --- | --- | --- | --- | --- |
| 640×480 | 450 page = 3600 KiB | 496 KiB | 240 page = 1920 KiB | 2176 KiB |
| 640×448 | 420 page = 3360 KiB | 736 KiB | 210 page = 1680 KiB | 2416 KiB |
| 512×448 | 336 page = 2688 KiB | 1408 KiB | 168 page = 1344 KiB | 2752 KiB |
| 720×480 | **540 page，放不下** | — | 288 page = 2304 KiB | 1792 KiB |

所以默认 GL 配置应当是 **CT16 双缓冲 + Z16**；要用 32 位色，就只能单缓冲 + Z16（2.4 MB）或降分辨率。

## 2. 现有代码基线

### 2.1 内核 `drm/gs`

提交路径：

```
DRM_GS_SUBMIT
  → gs_submit_commands()                 gs_cmd.c:588
     → drm_gem_vmap(cmd BO)              命令缓冲映射
     → vmalloc + memcpy                  第 1 次拷贝（用户 BO → 内核）
     → gs_validate_commands()            白名单 + 资源地址 patch（在私有副本上）
     → gs_stream_commands()              gs_cmd.c:541
        → gs_emit_env()                  gs_cmd.c:481：强制 FRAME=扫描输出、ZBUF zmsk=1
        → 按 GIF 包边界切块 + memcpy      第 2 次拷贝（副本 → 512 KB staging）
        → gif_submit()                   drivers/ps2/gif.c:77
           → gif_wait()                  轮询 DMAC 忙位，最长 1 s
```

现存问题（按对 GL 的杀伤力排序）：

| # | 位置 | 问题 | 对 GL 的影响 |
| --- | --- | --- | --- |
| 1 | `gif_submit()` / `gif_wait()` | 每次提交同步等待 DMA 完成 | 单次 draw call 成本 = 一次 DMA 往返，几十 µs 起 |
| 2 | `gs_submit_commands()` | 命令拷两遍 + 512 KB 单 staging + 全局 `submit_lock` | 大列表带宽减半，所有客户端串行 |
| 3 | `gs_plane.c:84` | 每次 plane 更新都 `gs_upload_fb()` 整帧上传 | 双缓冲 page flip 每次白拷 1.2 MB |
| 4 | `gs_cmd.c:79` `gs_addr_allowed()` | 拒绝 `FRAME_1/2`、`ZBUF_1/2`（0x4c–0x4f） | 不能离屏渲染、不能开深度、不能 FBO |
| 5 | `gs_emit_env()` | 每次提交强制绑定扫描输出且 `zmsk=1` | 同上，深度写被关死 |
| 6 | `gs_cmd.c` TRXDIR | `local_to_host` 返回 `-EOPNOTSUPP` | `glReadPixels` 没有路径 |
| 7 | `gs_drm.c:50` | `DRIVER_GEM|MODESET|ATOMIC`，没有 `DRIVER_RENDER` | GL 客户端没有 render node，只能独占 master |
| 8 | `gs_cmd.c` | 提交不挂 `dma_resv` fence | `DRM_GS_WAIT_BO` 实际无效 |
| 9 | `DRM_GS_PARAM_VU1` | 恒为 0，没有 VIF1/VU1 支持 | 顶点 offload 无处落地 |

另外，`gs_cmd.c` 的校验白名单**已经放行 3D 所需的绝大多数寄存器**（0x00–0x0a、0x0c–0x1c、0x22、0x34–0x37、0x3b、0x3d、0x3f、0x40–0x4b、0x50–0x54）。也就是说 `PRIM`/`RGBAQ`/`UV`/`XYZ2`/`TEX0`/`TEST`/`ALPHA`/`FBA` 都能进，缺的只是上表第 4、5、6 项。

### 2.2 DDX `xf86-video-ps2`

- EXA driver mode，每个 pixmap 都是"GEM shadow + VRAM 块"两份，`cpu_dirty`/`vram_dirty` 记新旧；`PrepareAccess` 时先 `DOWNLOAD` 回 CPU。
- 所有 op（SOLID/COPY/UPLOAD/DOWNLOAD）都是同步 ioctl；`BlockHandler` 里 `ps2_flush_screen()` 整屏上传。
- 没有 GLX/DRI/glamor 钩子，没有 page flip（README 的 known limitations 里也写明）。

这套模型对 2D 是合理的，但对 GL 是**反模式**：GL 必须直接渲染进 VRAM，不能有 shadow 副本，也不能在每次 flip 时整帧回传。GL 接入时要把"屏幕 pixmap"变成 GPU-resident、零上传的扫描输出缓冲。

### 2.3 两套 UAPI 的分裂

| 树 | UAPI | 特点 | 使用者 |
| --- | --- | --- | --- |
| `/shared/linux-mips` HEAD | `DRM_GS_SUBMIT` + `cmd_handle/res_handles` | 通用 display list + 符号化资源，**适合 3D** | 尚无 |
| `/shared/linux-mips-2d` | `DRM_GS_BIND` + `DRM_GS_OP_*` | 定长 2D 操作，内核生成包，简单安全 | 当前 DDX |

两套 API 不能同时存在：DDX 的 2D op 与 3D display list 都在写同一个 GS、同一块 VRAM。建议**以 HEAD 的 display-list UAPI 为唯一基线**，把 2D op 改成：

- 用户态用同一个包构造器生成 4 条小 display list（solid = 2 个三角形；copy = BITBLT 寄存器；upload/download = 专用 ioctl），或
- 保留 2D op ioctl 作为内核快捷方式，但内部走同一套 VRAM/resource 管理。

这样 DDX 和 GL 共享一个资源模型和一套 fence。

## 3. GL → GS 能力映射

| GL 功能 | GS 硬件 | 结论 |
| --- | --- | --- |
| 顶点变换/光照 | **无**，必须 VU1/VU0 或 EE 软件做 | offload 的核心工作 |
| 图元 | point / line / linestrip / triangle / strip / fan / sprite | quad 拆三角形，line loop 拆 strip，polygon 不支持 |
| 近平面裁剪 | **无**（只有 scissor + ±2048 坐标范围） | 必须 VU1 做 near clip + guard band |
| 视口/深度范围 | `XYOFFSET`、`SCISSOR`（11-bit，0–2047） | 最大绘制区 2048×2048 |
| 纹理单元 | 1 个；`TFX` 只有 modulate / decal / highlight / highlight2 | 多纹理 = 多 pass |
| 纹理尺寸 | 2 的幂，`TW/TH` 4-bit，实用上限 1024×1024；`TBW` 6-bit | NPOT 需放进更大的 POT + CLAMP |
| 纹理格式 | CT32/24/16/16S、T8、T4、T8H、T4HL/HH；CLUT ≤256 项 | 调色板纹理可省显存 |
| 过滤 | NEAREST / LINEAR / bilinear / trilinear（mip） | 无各向异性 |
| Mipmap | `MIPTBP1/2` 提供 base + 最多 3 级地址 | 需自己生成 mip 链；最多 4 级 |
| 深度测试 | `ZTST` 只有 NEVER / ALWAYS / GEQUAL / GREATER 四种 | GL_LESS 需在 VU 里把 Z 取反（`1-z`） |
| 深度缓冲 | Z16 / Z24 / Z32 | 常用 Z16；无 depth clamp |
| Alpha test | `ATST` 8 种比较 + `AREF` + `AFAIL`(KEEP/FB/ZB) | **完整**，可直接映射 |
| 混合 | `ALPHA`：`((A-B)*C)>>7 + D`，A/B/D∈{Cs,Cd,0}，C∈{As,Ad,fix} | 常见 6 种可映射；无 SUBTRACT / MIN / MAX / 独立 alpha |
| 目的地 alpha 测试 | `DATE/DATM` | 支持 |
| 雾 | 逐顶点 `FOG` + `FOGCOL` 线性插值 | GL_LINEAR 可；EXP/EXP2 需 VU 预算 fog factor |
| 抗锯齿 | `AA1` 边缘 AA（依赖排序，不是 MSAA） | 无 MSAA/SSAA |
| Stencil | **无** | 只能多 pass/alpha 技巧近似 |
| MRT / 多颜色附件 | **无** | 不支持 |
| FBO / 离屏渲染 | 硬件可以（FRAME 指向任意块，纹理可直接当 RT） | 缺 UAPI，需补 |
| 逻辑操作 / 颜色掩码 | `COLCLAMP`、`FBMSK` | 部分支持 |
| 遮挡查询 | **无** | 不支持 |
| 顶点/片元着色器 | **无** | GL 2+ 不可 offload |

**结论：GL 1.1 固定功能主体可以映射；GL 1.4 的大部分可以；GL 2.0+ 不行。** 这也决定了前端只能是固定功能实现（见第 6 节）。

## 4. 目标架构

### 4.1 分层

```
  ┌─────────────┐   GL 调用
  │  GL 应用     │ ───────────────►  GL 状态机（EE，固定功能）
  └─────────────┘                   - 矩阵栈 / 光照 / 纹理 / 混合状态
                                    - 顶点数组 / 显示列表 / 立即模式缓冲
                                          │                    │
                              VIF1 UNPACK │                    │ GIF PATH3（状态包）
                                          ▼                    ▼
                                    ┌──────────────┐      ┌──────────────┐
                                    │ VU1 微程序    │      │ GS 寄存器     │
                                    │ T&L/裁剪/投影 │      │ TEST/ALPHA/… │
                                    └──────┬───────┘      └──────┬───────┘
                                           │ XGKICK（PATH2）      │
                                           ▼                     ▼
                                    ┌─────────────────────────────────┐
                                    │ GS：光栅 / 纹理 / Z / 混合       │
                                    │ 4 MB eDRAM（RT + Z + 纹理）      │
                                    └──────────────┬──────────────────┘
                                                   │ DISPFB
                                                   ▼
                                                 CRTC → 视频
```

三层职责：

1. **GL 状态机（EE）**：把 GL 状态翻译成 GS 寄存器包；维护矩阵栈、光照参数、纹理对象；把顶点数组/立即模式顶点打包成 VIF1 UNPACK 流；决定 VU1 程序变体。
2. **VU1 顶点管线**：对象空间 → 裁剪空间 → 光照 → 近平面/guard-band 裁剪 → 透视除法 → 视口映射 → 打包 `RGBAQ/UV/XYZ2`，每 64–128 个顶点 XGKICK 一次直发 GS。
3. **GS**：固定功能光栅化。状态包与几何包的顺序由 PATH2/PATH3 的仲裁决定，必须实测（见 4.4）。

### 4.2 一帧的数据流（延迟模式）

```
glDrawArrays(...)  → 顶点写入 qword 对齐的 EE 缓冲（能直接引用就不拷贝）
                   → 生成 VIF1 packet（UNPACK V4-32 + MSCAL）
                   → 放入"待提交"环形缓冲
glFlush()          → 交换 DMA 缓冲、kick VIF1 + 状态包
glFinish()         → 等 fence
SwapBuffers()      → page flip（改 DISPFB 基址）+ vblank 等待
```

这是 Ubi Soft GLPS2 总结出的关键经验：**立即模式把 EE 和 VU1 串行化了，必须用延迟模式（glFlush 交换双 DMA 缓冲并启动传输，glFinish 才等待）**，否则 VU1 与 EE 无法并行。ps2gl 同样把显示列表优化到"编译成 DMA 链、渲染时只 kick"。

### 4.3 VU1 程序

- 输入：`V4-32` 顶点（x, y, z, w），可选 normal / uv / rgba；VIF1 UNPACK 直接写入 VU1 数据内存。
- Uniform（VU1 数据内存固定区）：MVP、MV、法线矩阵、光照（方向/颜色/环境，最多 3–4 盏）、材质、雾参数、视口 scale/offset、深度范围。
- 阶段：变换 → 光照（可选）→ 近平面 + guard band 裁剪 → `DIV` 透视除法 → 视口映射 → 打包 `RGBAQ/UV/XYZ2` → 批量 XGKICK。
- **变体而不是分支**：VU 的分支代价高，按 GL 状态选 2–3 个入口（fast：无光/无纹理；general：1 平行光 + 纹理；可选 specular），各变体共享公共尾部。ps2gl 有 13 个 renderer 变体，就是这条路。
- 双缓冲：VIF1 `BASE/OFFSET` + `DBF`，VU1 用 `XTOP` 读另一块，EE 可以准备下一批。
- 代码预算：16 KB 微码 ≈ 2048 条指令，够 2–3 个变体 + 公共代码。

### 4.4 状态与几何的顺序（必须先验证的硬件行为）

有三条可行方案：

| 方案 | 做法 | 优点 | 代价/风险 |
| --- | --- | --- | --- |
| A | 状态走 PATH3（GIF），几何走 PATH2（VU1 XGKICK） | 状态包小、可用现有校验路径 | PATH2/PATH3 的仲裁顺序没有严格 FIFO 保证，可能状态晚到 |
| B | 状态也由 VU1 输出流开头发出（TEX0/ALPHA/TEST 等） | 顺序天然保证，全部走 PATH2 | 占 VU1 周期，微码变复杂 |
| C | 每批前写 GS `FINISH`/`SIGNAL` 同步 | 简单、确定 | 每批 stall，draw call 成本高 |

已知的硬约束（`uapi/asm/gif.h` 注释）：**PATH1 与 PATH3 并行时，PATH3 不能用 A+D 打包格式，否则可能把 GS 挂死。** 另外 ps2tek 记载：`VIF1 DIRECT` 走 GIF PATH2，PATH2 抢不到 GIF 时 VIF 会 stall；`DIRECTHL` 不会打断 PATH3 的 IMAGE 传输。这说明 PATH2/PATH3 至少共享 GIF 出口，但跨路径的严格顺序仍需实测。

**建议**：P1 用方案 A + 每帧一次同步（够用且简单）；P2 做 A/B 的 A-B 对比测试（同一场景交替发状态和几何，检查是否出现状态串帧），再决定。

### 4.5 资源与显存管理

- 双缓冲颜色 + Z + 纹理 LRU；纹理用 4-bit/8-bit + CLUT 省显存（GS 的 6:1 / 3:1 压缩比是真实优势）。
- `render-to-texture` 零拷贝：GS 的 FRAME 基址和 TEX0 的 TBP 可以指向同一块，渲染完直接采样。
- 纹理上传走 GIF IMAGE（TRXDIR host→local）或 VIF1；每帧纹理上传预算约 1–2 MB（受 1.2 GB/s 和 4 MB 显存限制）。
- mip 链必须 page 对齐（TBP 以 8 KB 为单位），一个 resource 分配一整条链，内核负责算各级偏移。

### 4.6 前端接入的三个层次

| 层次 | 形态 | 需要的内核能力 | 适用 |
| --- | --- | --- | --- |
| Tier 0 | 全屏 KMS/EGL 直连，应用自己是 DRM master | 现有 + P0 | **先跑通管线、测性能** |
| Tier 1 | X + DRI2 直接渲染 | render node、GEM 共享、VRAM 地址共享、fence、DDX `dri2_init_screen` | 最终形态（窗口化 GL） |
| Tier 2 | X + 间接渲染（自定义 libGL ↔ X/GL 引擎） | 基本不需要 DRI | 兼容性优先、性能次要 |

Tier 1 的难点不是 DRI2 协议，而是 **GS 地址共享**：GS 的 FRAME/TEX0 用的是物理页号，两个进程各自 `RESOURCE_CREATE` 同一个 dma-buf 会得到两块不同的 VRAM。可行做法是 GEM flink（同一 `drm_device` 内 flink 出的是同一个 `drm_gem_object`，`gs_resource` 随之共享），或者 UAPI 增加"按已有 resource id 绑定"的接口。这一点必须在 P3 之前定下来。

## 5. 内核 UAPI 改造清单

### P0（不做就无法达到可用帧率）

| 项 | 现状 | 提案 |
| --- | --- | --- |
| P0-1 异步提交 + fence | `gif_submit()` 内部 `gif_wait()` | 2–4 个 512 KB DMA 槽组成命令环；`DRM_GS_SUBMIT` 只入队并返回 `sequence`；GIF 完成中断唤醒等待者；新增 `DRM_GS_WAIT_SEQ`；提交时给 cmd/target/纹理 BO 挂 `dma_resv` fence |
| P0-2 flip 不重传 | `gs_plane.c:84` 无条件 `gs_upload_fb()` | 内核记录每个 BO 的 `gpu_resident`/`cpu_dirty`；带 `DRM_GS_BO_MARK` ioctl；plane 更新时 GPU-resident 且 CPU 未写就跳过上传 |
| P0-3 渲染目标绑定 | `FRAME/ZBUF` 被白名单拒绝（0x4c–0x4f），`gs_emit_env()` 强制扫描输出 | `drm_gs_submit` 增加 `target_handle`/`zbuf_handle`；内核据此发 `FRAME_1/2`、`ZBUF_1/2`（有 Z 时 `zmsk=0`）；列表里继续禁止 0x4c–0x4f |
| P0-4 render node | `driver_features` 无 `DRIVER_RENDER` | 加 `DRIVER_RENDER`，暴露 `/dev/dri/renderD128`；按 file 统计 VRAM 配额 |

> 为什么不用 `GS_RES_MARK` 标记 FRAME/ZBUF：`FRAME.FBP` 和 `ZBUF.ZBP` 都只有 9 bit（页号 0–511），放不下 `0x2000` 这类哨兵值；TEX0 的 `TBP` 才是 14 bit。所以渲染目标必须用显式 handle，而不是地址哨兵。

### P1（让 3D 可用、可读回、可贴图）

| 项 | 提案 |
| --- | --- |
| P1-1 读回 | `DRM_GS_READBACK{res, x, y, w, h, dst_ptr, dst_pitch}`：内核用 GS `FINISH` + `TRXDIR local→host` + VIF1 `BUSDIR` 接收（2D 分支的 `gs_vif1_receive` 已经验证过这条路），按行拷贝到用户缓冲 |
| P1-2 纹理上传 | `DRM_GS_UPLOAD{src_handle, src_offset, src_pitch, res_handle, x, y, w, h}`：内核从 shmem BO 直接生成 GIF IMAGE 包，避免用户把像素拷进命令缓冲 |
| P1-3 mip 链 | `drm_gs_resource_create` 增加 `levels`，一个 resource 分配 base + 各级（page 对齐），内核按级计算偏移并 patch `MIPTBP1/2` |
| P1-4 补齐寄存器结构体 | UAPI 只有地址枚举、没有位域结构：`FBA`、`PABE`、`COLCLAMP`、`FOGCOL`、`DIMX`、`MIPTBP1/2`、`FOG`、`TEXCLUT`、`HWREG`。用户态现在只能手搓，容易错 |
| P1-5 trusted 提交 | `DRM_GS_SUBMIT_TRUSTED`：仅 master/受信客户端可用，跳过逐寄存器白名单校验（仍做资源地址 patch 和边界检查），把大列表的校验开销降到 O(1) per packet |

### P2（VU1 顶点 offload）

推荐形态：**内核内置一套标准 T&L 微程序 + 版本化 env blob**，用户只提交"顶点数组 + env + 图元类型"。

```c
struct drm_gs_draw {
	__u32 vertex_handle;    /* V4-32 顶点数组（x,y,z,w） */
	__u32 vertex_offset;
	__u32 vertex_count;
	__u32 vertex_stride;    /* 16 或 32 字节 */
	__u32 index_handle;     /* 0 = 非索引 */
	__u32 index_count;
	__u32 env_handle;       /* 矩阵/光照/材质/视口，布局由微程序版本定义 */
	__u32 env_size;
	__u32 prim;             /* gs prim 枚举 */
	__u32 flags;
	__u32 sequence;         /* out */
};
```

- 内核把 `env` DMA 到 VU1 数据内存固定区，把顶点 UNPACK 到数据内存，`MSCAL` 启动，VU1 自己 XGKICK 到 GS；
- 完成用 VU1 结束中断 + fence；
- `DRM_GS_PARAM_VU1_VERSION` 报告微程序版本，`libgs3d` 必须匹配；
- 自定义微码只对 master 开放（`DRM_GS_VU1_LOAD`），因为 VU1 能写任意 GS 寄存器，绕过所有校验。

这样 P2 的 ABI 很小、校验面很小，代价是微程序灵活性有限（够 GL 1.x 固定功能用）。

## 6. 前端选型

| 方案 | GL 兼容 | 顶点 offload | 内存/构建 | 工作量 | 评价 |
| --- | --- | --- | --- | --- | --- |
| A. Mesa Gallium `gs` 驱动 | GL 1.x–2.x（软件 VS/FS 兜底） | **只能用 EE 的 `draw` 模块**，VU1 用不上 | 高（32 MB 机器上要实测） | 高（Mesa 交叉构建 + winsys + DRI2） | 兼容性最好，但丢掉了 VU1 offload |
| B. 自研 GL 1.x 固定功能引擎 + VU1 | GL 1.1 主体 + 常用扩展 | **VU1** | 低 | 中高（状态机 + 前端接入） | **性能最优，推荐主线** |
| C. 移植 ps2gl 到 DRM | ps2gl API（类 GL，不是真 GL） | VU1（现成 13 个 renderer） | 低 | 中 | 最快出 3D 画面，可作 P2 的参考实现 |

关键论证：Gallium 驱动收到的永远是编译后的 shader（GL 1.x 固定功能在 `st/mesa` 里也会 lower 成 ff shader），而 GS 没有 shader、VU1 不能执行任意 NIR。**所以"Mesa + VU1"这条路不成立**，除非自建 NIR→VU1 静态编译器（只对固定功能的规则代码可行，工作量另算）。如果目标是把顶点也 offload 掉，就必须走 B（或先用 C 验证）。

推荐组合：

1. **P1/P2 用 B 的核心**（`libgs3d`：GS 包构造、VRAM 管理、EE/VU1 顶点管线），它与前端无关，可以先用手写测试程序驱动。
2. **P2 参考 C** 的 VU1 renderer/延迟模式/显示列表优化，避免从零摸索。
3. **P3 再决定前端**：要 GL 兼容性就上 A（接受 EE 顶点），要性能就用 B（自研 GL 1.x + 自制 GLX/EGL 接入）；两者可以共存（不同 `LIBGL_ALWAYS_SOFTWARE` 式的开关）。

另外：**glamor 走不通**。glamor 需要 GL 2.1 + GLSL shader，固定功能 GS 引擎满足不了；2D 继续用 EXA 更划算。

## 7. 性能目标（640×480@60）

| 指标 | 目标 | 说明 |
| --- | --- | --- |
| 顶点 | ≥ 30k/帧 @60 fps（≈1.8 Mvert/s） | VU1，含变换 + 1 平行光 + 裁剪 |
| draw call | ≤ 300/帧，单次 ≤ 5 µs | 命令环 + 延迟提交 |
| 填充 | ≤ 0.5 ms/帧 | 1 纹理 + Z + 混合 |
| 纹理上传 | ≤ 1 MB/帧 | LRU + CLUT |
| 命令流 | ≤ 1.5 MB/帧 | 控制每顶点 qword 数 |
| 帧时间 | ≤ 16.7 ms（含 X/应用） | GS 3%，VU1 ~50%，EE ~20% |

## 8. 分阶段计划

| 阶段 | 内容 | 产出 | 验收标准 |
| --- | --- | --- | --- |
| P0 | 合并两套 UAPI；异步提交/fence；flip 不重传；target 绑定；render node | 内核 patch + 更新后的 DDX | 300 次提交 ≤ 2 ms；page flip 无整帧上传；离屏 RT + 读回像素正确 |
| P1 | EE 固定功能管线（VU0 宏模式 + GS 包构造） | `libgs3d` + 三角/纹理/深度/混合/alpha test | 640×480@60 简单场景；像素测试通过；代码可跑通 10k 三角形 |
| P2 | VU1 T&L + VIF1 双缓冲 + XGKICK | 内核内置微程序 + `DRM_GS_DRAW` | 顶点 ≥ 2 Mvert/s；EE 占用下降 ≥ 50%；与 P1 像素结果一致 |
| P3 | GL 前端：先 Tier 0（EGL/KMS），再 Tier 1（X/DRI2）或 Tier 2 | libGL/EGL 接口 | glxgears/简单 GL 1.x demo 可跑；窗口化不撕裂 |
| P4 | 可选：2D 统一、EXA 迁到新资源模型、性能调优 | — | — |

## 9. 风险与待验证假设

1. **PATH2/PATH3 顺序**（最高风险）：状态包与 VU1 几何包可能乱序。必须在真机上做交替发包测试；不行就退回方案 B/C。
2. **VU1 是独占资源**：多个 GL 客户端不能同时用 VU1；要么单客户端（全屏）、要么 X server 代理、要么租约（`DRM_GS_VU1_LEASE`）。
3. **4 MB 显存**：CT32 双缓冲 + Z32 放不下；纹理稍大就要换 CT16/Z16 或降分辨率。
4. **32 MB 主存**：Mesa 路线的真正门槛在这里，必须先做构建产物大小/RSS 的 spike，再决定 A 是否可行。
5. **DRI2 的 GS 地址共享**：dma-buf 导入会得到新 VRAM 块，必须用 flink 或新增"绑定已有 resource"接口，否则客户端和 X server 画的不是同一块。
6. **无硬件裁剪**：近平面裁剪必须在 VU 里做对，否则三角形穿到相机后面会整片糊掉；坐标范围只有 ±2048，guard band 不能无限大。
7. **深度精度**：Z16 在远距离有 z-fighting；Z32 吃 1.2 MB。默认 Z16，提供配置项。
8. **R5900 短循环 errata**：内核已 `-mfix-r5900`；用户态（libgs3d、DDX）的轮询循环也要加同样的汇编 workaround。
9. **两棵树的漂移**：`linux-mips-2d` 不是 git 仓库、UAPI 已分叉；不先合并，后面的 patch 会反复冲突。

## 10. 立即可执行的下一步

1. **不改内核的"hello triangle"**：用 `tests/gs_triangle.c`（针对 HEAD 的 display-list UAPI）在 PS2 上向当前扫描输出提交一个全屏清除 + 一个三角形，确认坐标、`PRIM`、GIF 包、校验路径全部正确。这是最有信息量的一步。
2. **量提交延迟**：同一程序循环 1000 次 `DRM_GS_SUBMIT`（每次一个小包），用 `clock_gettime` 统计每次 ioctl 的往返，得到 P0-1 的基线数字。
3. **改 flip 路径**：在 `gs_plane_atomic_update()` 里对 `gpu_resident` 的 BO 跳过 `gs_upload_fb()`，用两个 BO 交替 `drmModePageFlip`，测 flip 帧率。
4. **合并 UAPI**：把 `DRM_GS_BIND/OP_*` 迁到 HEAD 的 resource + display list，DDX 先跑通 2D 回归。
5. **VU1 可行性实验**：先用 ps2sdk 的 `draw_3D.vsm`（`/usr/local/ps2dev/ps2sdk/samples/draw/vu1/`）在裸机/ps2sdk 环境跑通 XGKICK 直发 GS，确认 VU1 程序与 GS 包的配合，再搬进内核。

## 附录 A：一个最小三角形 display list

640×480、CT32 扫描输出、不启用深度。GIF PACKED 模式，`NREG=1`（每个 qword 是 A+D），`NLOOP=9`，`EOP=1`：

| # | 寄存器 | 值 |
| --- | --- | --- |
| 1 | `PRMODECONT` (0x1a) | `AC=1`（用 PRIM 控制属性） |
| 2 | `PRIM` (0x00) | `prim=triangle(3)`，`iip=0`（flat），其余 0 |
| 3 | `TEST_1` (0x47) | `ZTE=1`，`ZTST=PASS(1)`，`ATE=0` |
| 4 | `XYOFFSET_1` (0x18) | `ofx=0`，`ofy=0` |
| 5 | `SCISSOR_1` (0x40) | `(0,0)-(639,479)` |
| 6 | `RGBAQ` (0x01) | `r=0xff,g=0,b=0,a=0x80,q=0` |
| 7 | `XYZ2` (0x05) | `(1600,1600,0)` = (100.0, 100.0) |
| 8 | `XYZ2` (0x05) | `(4800,1600,0)` = (300.0, 100.0) |
| 9 | `XYZ2` (0x05) | `(1600,4800,0)` = (100.0, 300.0) |

要点：X/Y 是 4-bit 小数定点（`x*16`）；`TEST` 的 `ZTE` 必须恒为 1，关深度测试要用 `ZTST=PASS`；驱动会在列表前自动插入 `FRAME/ZBUF`（扫描输出、`zmsk=1`），所以列表里不要写 0x4c–0x4f（会被白名单拒绝）。

## 附录 B：参考

- ps2gl（Sony SCEA，OpenGL-like API，13 个 VU1 renderer，延迟模式/显示列表优化）：https://ps2dev.github.io/ps2gl/
- Ubi Soft GLPS2 事后总结（delay-mode、VU1 path selection、双 DMA 缓冲）：https://www.gamasutra.com/programming/tool-postmortem-ubi-soft-entertainment-s-gl-for-playstation-2
- PS2Tek VIF 命令（`DIRECT`/`DIRECTHL` 走 GIF PATH2、`FLUSH` 语义）：https://israpps.github.io/ps2tek/PS2/VIF/Commands.html
- ps2sdk packet2 VIF opcode 文档：https://akuhak.github.io/ps2sdk/group__packet2__types.html
- GS 规格（147.456 MHz、16 pixel engine、4 MB eDRAM、48 GB/s、填充率）：TechPowerUp GPU Database "Sony Playstation 2 GPU"；Wikipedia "PlayStation 2 technical specifications"
- SPS2（PS2 Linux 下直接访问 DMAC/VU/GS 寄存器内核模块的先例）：https://ps2-linux.tensioncore.com/softwaremap/trove_listbd06.html?form_cat=357
