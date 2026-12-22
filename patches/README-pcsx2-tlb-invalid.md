# PCSX2 2.8.2：EE 侧 TLB Invalid（0x180）补丁

## 为什么要这个补丁

PCSX2 的 `R5900.cpp:cpuException()` 对 ExcCode 2/3（TLBL/TLBS）只会走 `offset = 0x0`（TLB Refill），
永远不产生 TLB Invalid（`0x180`）。真实 R5900 的行为是**两步**：

1. 第一次访问某个还没进 TLB 的页 → Refill（`0x000`）→ `tlb_refill_handler` 取 PTE、`tlbwr`、`eret`；
2. 再次执行同一条指令 → 命中的表项 `V=0` → **Invalid（`0x180`）** → `handle_tlbl/handle_tlbs` → `do_page_fault()`。

Linux 的 `vmalloc` 依赖第 2 步才能走到 `vmalloc_fault()`（先同步内核页表、再重新执行）。
PCSX2 少了第 2 步，所以 `vmalloc` 地址第一次访问后永远停在 Refill 循环里。

## 补丁内容

`pcsx2-tlb-invalid-2.8.2.patch`（83 行，动 `pcsx2/R5900.cpp` + `pcsx2/COP0.cpp`）：

- 把 `cpuException()` 的实体拆成 `cpuExceptionVectored(code, bd, forced_offset)`，原签名保留
  （`R5900OpcodeImpl.cpp` 等 5 处仍在调 `cpuException`）；
- 新增 `cpuTlbEntryInvalid(addr)`：遍历 `tlb[48]`，只匹配 **4K 页**（`Mask()==0`）、按 `VPN2` 比对，
  再按 `addr bit12` 选 even/odd，检查对应 `EntryLo.V`；
- `cpuTlbMiss()` 先算出 `invalid`，再以 `forced_offset = invalid ? 0x180 : ~0u` 调 `cpuExceptionVectored`。

**只按 VPN2 匹配、不比对 ASID**：内核线程/异常上下文的 ASID 可能和刚写入条目的 ASID 不一致，
带上 ASID 会漏判（v1 就是这么失败的）。

### 第二块：`Random` 递减修复（同一补丁文件的 `COP0.cpp` 段）

单有 Invalid 还不够：PCSX2 的 `TLBWR()` 把 `cpuRegs.CP0.n.Random & 0x3f` 当索引，却**从不更新 Random**。
Random 恒为 0 → 每次 refill 都写 TLB 第 0 项 → 代码页取指和用户栈页 store 互相驱逐，
`[MISS]` 严格成对交替（`ent=-1`、`invalid=0`、`vec=80000000`），形成 2800 万条异常的风暴。
修法按 R5900 语义：每次 `TLBWR` 后递减，低于 `Wired` 回绕到 47。

```c
u32 newrand = (j == 0) ? 47u : ((u32)j - 1u);
if (newrand < (cpuRegs.CP0.n.Wired & 0x3fu))
    newrand = 47u;
cpuRegs.CP0.n.Random = newrand;
```

修后 `COP0_TLBWR` 索引 46,45,44,43,42,41,40,47,46… 正常轮转，`[MISS]` 降到个位数，
内核在 EE 解释器下跑过 DRM GS probe + fbcon + 用户态 `/init`。

注意递减必须写在 `TLBWR()` 里（refill handler 用的是 `tlbwr`）；`TLBWI()` 虽然代码形状相同，
改到那里等于没修——第一版干净补丁就踩了这个坑，干净构建立刻复现 1.1 亿条 TLBWR 风暴。

## 关键前提：必须用 EE 解释器

这条是本轮实测结论，比补丁本身更重要：

`vtlb.cpp:vtlb_Miss()` 只有 `Cpu == &intCpu`（解释器）时才调 `cpuTlbMiss()` 抛异常；
JIT 分支（`Cpu == recCpu`）只打一条 `TLB Miss, pc=… addr=…` 就 `return`，**写操作被静默丢弃**。
2026-11-30 用带探针的自编译 PCSX2（写文件而不是 Console，绕开控制台限流）验证：

- JIT 三次构建（v1/v2/v4）：`[EXC]` 0 条、`[MISS]` 0 条、所有 `[VMISS]` 的 `Cpu` 都不是 `intCpu`；
  内核最后跳到 `pc=0x00000060`（异常向量页的物理别名）执行 `tlbwr`，形成每秒 ~25 万条的 TLBWR 洪水
  （`COP0_TLBWR 0:0,1,0,0`，EntryHi=1/V=0）——这是内核跑飞后的症状，不是 vmalloc 的根因。
- 打开解释器后：`[MISS] addr=c0002000 pc=80497b2c code=c invalid=0` →
  `COP0_TLBWR 0:0,c0002000,687df,…`（`EntryLo0=0x687df`，V=1，页表项真的装进去了）；
  紧接着 `[MISS] addr=00000200 … invalid=1` → `[TLBDBG] vector=180 code=8`。

所以：**补丁只在 `EnableEE = false` 时才可能生效**。JIT 的 fault 投递是另一件事
（JIT 块内没法安全调 `CancelInstruction`，需要块级"内存访问后检查 pending fault 并跳 dispatcher"的设计，尚未实现）。

## 构建

```sh
export PATH=/nix/var/nix/profiles/per-user/root/profile/bin:$PATH
nix-build -E 'with import <nixpkgs> {}; pcsx2.overrideAttrs (old: { patches = (old.patches or []) ++ [ /shared/ps2gl-drm/patches/pcsx2-tlb-invalid-2.8.2.patch ]; })' \
  --out-link /tmp/pcsx2-tlb
```

全量编译约 10–12 分钟（clang 21，依赖走 mirror.sjtu.edu.cn）。产物在 `/tmp/pcsx2-tlb/bin/pcsx2-qt`，
真正的可执行文件是同目录的 `.pcsx2-qt-wrapped`（`pkill -9 -x pcsx2-qt` 杀不到它，要按 comm 匹配 `.pcsx`）。

## 打开 EE 解释器

`~/.config/PCSX2/inis/PCSX2.ini` 追加：

```ini
[EmuCore/CPU/Recompiler]
EnableEE = false
```

测完记得改回去（默认是 JIT）。

## 判据

- 解释器 + 本补丁：串口/调试通道里能看到 `vector=180`，且 TLB 条目出现 `V=1` 的合法映射；
- JIT + 本补丁：**预期无效**，不要拿 JIT 的结果判断补丁好坏；
- 端到端（2026-11-30 已验）：干净构建（`/tmp/pcsx2-clean3`，无任何调试探针）跑
  `/tmp/kl-full-s95.elf`，约 5 分钟后 fbcon 上出现 `/init` 的 `init: alive, console write loop` 刷屏，
  截图 `pcsx2/shots/init-userspace-fbcon-clean.png`。

## caveat

- 目前只处理 4K 页；大页（16K/64K）的 Invalid 还没有实现。
- 解释器速度约为实时的 17–18%，只适合正确性验证。
- 调试版（带 `[TLBDBG]` stderr / `/tmp/tlbdbg.txt` 输出）在 `/tmp/pcsx2-dbg4`、`/tmp/pcsx2-dbg5`；
  仓库里的这份是干净版，不含调试输出。
