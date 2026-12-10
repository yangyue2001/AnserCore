# rtl-sim 仿真框架使用指南

`rtl-sim` 是 AnserCore 的 Verilator 仿真框架。它把真实 RTL、C++ 功能模型、外部参考模型和检查点机制组合在一起，既能在开发早期跑通整核，也能在 RTL 逐步完善的过程中持续做差分验证。

本文面向第一次使用该框架的人，内容包括：如何构建和运行、命令行参数、各功能模块的语义，以及怎样接入自己的 DPI 模块、Probe 和顶层。

## 框架概览

当前 `SoC` 仿真的组成如下：

| 部分 | 实现方式 | 说明 |
|---|---|---|
| 前端（BPU、FTQ、IFU、ICache） | 真实 RTL | Verilator 逐拍仿真 |
| 后端 | C++ 软后端（`--ideal`） | 按提交顺序逐条执行 RV64 指令，与前端对拍的取指结果比对 |
| MMU | C++ 软 MMU（`--mmu`） | 地址翻译、PMP 检查，页表从功能 RAM 读取 |
| 主存 | 功能 RAM + 可选 DRAMSim3 | 镜像加载到 RAM 起始地址 `0x8000_0000` |
| CLINT / PLIC / UART | C++ 功能模型 | 由软后端直接访问，不经过 RTL 总线 |
| 差分验证 | 外部参考模型 `.so` | 逐提交比较 GPR/FPR/CSR/PC，MMIO 指令跳过 |
| 波形与检查点 | FST + LightSSS | 失败时可回到最老的 fork 检查点继续记录 |

一次仿真的数据流：

```text
Verilator 顶层 VTop（SoC）
├── Frontend RTL ──► ICacheToAXI ──► AXI4Memory ──► MemoryService（RAM / DRAMSim3）
│        └── SoftMmuDpi ──► mmu_req() ──► SoftMmu
└── SoftBackend ──► IdealBackendDpi ──► ideal_backend_inst()（功能 ISA、MMIO、中断）
                                    └── DiffExt* ──► difftest_probe_push() ──► 参考模型 .so

Session：命令行参数 → services → DPI → platform → tick 主循环
```

## 目录结构

| 路径 | 内容 |
|---|---|
| `rtl-sim/main.cc` | 程序入口：注册参数、构造 `Session`、运行并返回退出码 |
| `rtl-sim/session/` | 参数解析（`options.*`）和主循环（`session.*`） |
| `rtl-sim/platform/` | 平台抽象；`verilator.cpp` 是 Verilator 平台实现 |
| `rtl-sim/service/` | 仿真服务：`memory`（功能 RAM / DRAM）和 `lightsss`（检查点） |
| `rtl-sim/dpi-c/` | 所有 DPI 模块：`difftest`、`softMMU`、`softBackend`、`soft_clint`、`soft_plic`、`soft_uart`、`memory` |
| `rtl-sim/dpi-c/softBackend/instr/` | 软后端的指令实现（I/M/A/F/D/C/特权） |
| `rtl-sim/ext/softfloat/` | Berkeley SoftFloat 子集，编译为 `out/lib/libsoftfloat.a` |
| `rtl-sim/scala/probe/` | Probe 基础设施：`ProbeBundle`、`ProbeModule`、`ProbeExt`、代码生成 |
| `rtl-sim/scala/difftest/` | `DifftestModule` 封装、`DiffArchCommit` 等 bundle |
| `ansercore/src/soc/SoC.scala` | 当前仿真顶层 `SoC` 和 `soc.Main` 生成入口 |

`build.mill` 把 `rtl-sim/scala` 加入 `ansercore` 模块的源码目录，因此设计代码可以直接 `import probe._` 和 `import difftest._`，不需要额外的 Scala 模块。

## 环境准备

### 软件依赖

- `nix develop` 可进入 `flake.nix` 提供的开发环境（Verilator、mill、circt、LLVM/Clang 等）。
- `just` 不在 flake 的 packages 列表里，需要单独安装。
- Verilator 必须支持 FST 波形（构建时使用 `--trace-fst`）。
- 默认使用 GCC/G++；Justfile 顶部也给出了 Clang 的配置注释，改 `SIM_COMPILER`、`SIM_CXX`、`SIM_LINK`、`SIM_AR` 即可切换。
- 构建 DRAMSim3 需要 `git`、`cmake` 和网络（首次会 clone 仓库）。
- 构建文档需要 Sphinx 和 `myst-parser`、`furo`（`docs/requirements.txt`）。

### 外部输入

| 输入 | 用途 | 说明 |
|---|---|---|
| `fw_payload.bin` 等裸二进制 | 功能 RAM 初始镜像 | 从 RAM 起始地址 `0x8000_0000` 开始加载 |
| 参考模型 `.so` | Difftest | 需导出后文列出的 ABI 符号，例如 `librviss_ref.so` |
| DRAMSim3 配置 `.ini` | DRAM 时序 | 仅在 `DRAM_BACKEND=dramsim3` 时需要 |

## 快速开始

```bash
cd AnserCore
nix develop                 # 可选：进入工具链环境

# 方式一：只跑功能仿真，不生成 Difftest 探针
DIFFTEST=false just compile
out/bin/ansercore --image=/path/to/fw_payload.bin --ideal --mmu

# 方式二：打开 Difftest（Justfile 默认 DIFFTEST=true）
just compile
out/bin/ansercore --image=/path/to/fw_payload.bin --ideal --mmu \
  --difftest --difftest-ref=/path/to/librviss_ref.so
```

当前 SoC 的 RTL 始终实例化软后端和软 MMU 的 DPI 口，所以 `--ideal` 和 `--mmu` 是**必填**的，不是可选项。Difftest 则取决于 SV 生成时是否启用探针：默认的 `just compile` 会生成 Difftest 探针，此时运行时必须加 `--difftest`，否则第一次提交就会触发断言；用 `DIFFTEST=false` 生成时则不要加。

带 Difftest 的完整命令示例：

```bash
out/bin/ansercore \
  --image=/path/to/fw_payload.bin \
  --ideal --mmu \
  --difftest --difftest-ref=/path/to/librviss_ref.so \
  --commit-timeout=1000 \
  --dump-wave --wave-path=out/wave.fst
```

`just core-sim` 等价于用 Justfile 顶部的 `SIM_ARGS` 运行 `out/bin/ansercore`。`SIM_ARGS` 里目前写死了本机的镜像和参考模型路径，换机器时需要修改 Justfile，或者直接运行二进制并自行传参。

## 构建

### Justfile 变量

| 变量 | 默认值 | 作用 |
|---|---|---|
| `PRJ_ROOT` | Justfile 所在目录 | 工程根目录 |
| `BUILD_DIR` | `$PRJ_ROOT/out` | 所有构建产物 |
| `DIFFTEST` | `true` | 同时控制 SV 生成时的 `--difftest` 和运行时参数 |
| `DRAM_BACKEND` | `simple` | `simple` 或 `dramsim3`；后者编译 `-DEMU_DRAMSIM3` |
| `DRAMSIM3_HOME` | `third_party/DRAMsim3` | DRAMSim3 源码和库位置 |
| `SIM_ARGS` | 见 Justfile | `just core-sim` 使用的参数 |

环境变量可以在调用时覆盖，例如：

```bash
DIFFTEST=false just compile
DRAM_BACKEND=dramsim3 just compile
DRAMSIM3_HOME=/opt/DRAMsim3 just compile
```

### `just sv`

```bash
just sv
```

- 删除 `out/verilog` 后执行 `mill -i ansercore.runMain soc.Main`；`DIFFTEST=true` 时额外传 `--difftest`。
- `soc.Main` 会把同一份设计生成两次：
  - `out/verilog`：仿真用 SystemVerilog；
  - `out/sta`：面向综合/STA 的 lowering 选项，不允许 local variable、表达式内联端口和 packed array。
- 生成结束后调用 `DifftestModule.collect("dut", "out/verilog")`，写出 `probes.cpp` 和每个 Probe 对应的 `<extPrefix><ModuleName>.sv` 黑盒。
- `ProbeFiles.write` 会清理输出目录里上一次生成的 `probes.cpp`、`difftest_probes.cpp` 和 `DiffExt*.sv`。

### `just softfloat`

```bash
just softfloat
```

把 `rtl-sim/ext/softfloat/*.c` 逐个以 `-O3` 编译，打包为 `out/lib/libsoftfloat.a`，供软后端执行浮点指令时链接。

### `just dramsim3`

```bash
just dramsim3
```

首次运行时 clone `OpenXiangShan/DRAMsim3` 的 `co-simulation` 分支到 `DRAMSIM3_HOME`，然后用 CMake 构建 `libdramsim3.a`。注意 `just compile` 的依赖里包含 `dramsim3`，即使 `DRAM_BACKEND=simple` 也会执行这一步；离线环境下需要提前准备好 `DRAMSIM3_HOME` 下的源码和库。

### `just compile`

```bash
just compile
```

内部顺序：

1. `softfloat`：构建 SoftFloat；
2. `dramsim3`：准备 DRAMSim3 静态库；
3. `sv`：生成 `out/verilog`；
4. 调用 Verilator：
   - `--cc --top-module SoC --prefix VTop`，生成类名固定为 `VTop`；
   - `--trace-fst -DEMU_TRACE_FST`；
   - `-O3 --x-assign fast --x-initial fast --noassert --autoflush`；
   - 编译 `main.cc`、`platform/`、`service/`、`session/`、`dpi-c/` 下的全部 C/C++ 源文件，以及 `out/verilog/probes.cpp`；
   - 链接 `libsoftfloat.a`、DRAMSim3 静态库、`-ldl -pthread`；
5. Verilator 的 `VTop.mk` 用 `g++` 并行编译，产物为 `out/bin/ansercore`。

常用产物的位置：

| 路径 | 内容 |
|---|---|
| `out/verilog/` | 仿真用 SV 和 `probes.cpp` |
| `out/sta/` | 综合/STA 用 SV |
| `out/softfloat/` | SoftFloat 中间对象 |
| `out/lib/libsoftfloat.a` | SoftFloat 静态库 |
| `out/verilator/SoC/` | Verilator 生成的 C++ 和 Makefile |
| `out/bin/ansercore` | 仿真可执行文件 |
| `out/wave.fst` | `just core-sim` 的默认波形路径 |

只修改现有 C++ 源文件时，可以改完后直接 `make -C out/verilator/SoC -f VTop.mk` 增量重编（沿用 Justfile 传入的 `CXX/LINK/AR`）；新增源文件、改 RTL 或改 Probe 都需要重新执行 `just compile`。

### `just clean`

```bash
just clean
```

删除整个 `out` 目录。

## 运行

### 直接运行

```bash
out/bin/ansercore [OPTION...]
```

`-h` / `--help` 会按注册顺序打印所有参数。参数解析基于 `getopt_long`，长参数用 `--name=value` 或 `--name value`，短参数目前只有 `-h`。

### 当前 SoC 的必填参数

| 参数 | 原因 |
|---|---|
| `--image=PATH` | `MemoryService` 构造时必须加载镜像，否则直接抛异常 |
| `--ideal` | RTL 中实例化了软后端 DPI；未启用时调用 `ideal_backend_inst` 会 `abort` |
| `--mmu` | RTL 中实例化了软 MMU DPI；未启用时调用 `mmu_req` 会 `abort` |
| `--difftest` | 若 `just sv` 时 `DIFFTEST=true`，生成的探针会调用 `difftest_probe_push`，运行时未启用 Difftest 会触发断言 |

也就是说，SV 的生成配置和运行时参数必须一致：**带 Difftest 探针的 RTL 必须配 `--difftest` 运行**；反过来，不带探针的 RTL 加 `--difftest` 不会出错，但也不会有任何比较。

### 参数总表

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `-h`, `--help` | 标志 | | 打印帮助 |
| `--reset-cycles=N` | 数字 | 50 | 主循环前保持复位的周期数 |
| `--dump-wave` | 标志 | 关 | 打开波形；默认只记录上升沿 |
| `--dump-wave-full` | 标志 | 关 | 同时记录下降沿，需配合 `--dump-wave` |
| `--wave-path=PATH` | 文本 | 空 | 波形路径；为空时使用 `wave.fst` |
| `--ram-size=SIZE` | 文本 | `256MB` | 功能 RAM 大小，后缀支持 `B/KB/MB/GB`，必须是 8 字节的倍数 |
| `--image=PATH` | 文本 | 空 | 必填；从 RAM 起始地址加载的裸二进制 |
| `--dramsim3-ini=PATH` | 文本 | 空 | DRAMSim3 配置；仅 `-DEMU_DRAMSIM3` 构建中存在 |
| `--dramsim3-outdir=PATH` | 文本 | 空 | DRAMSim3 输出目录；同上 |
| `--lightsss` | 标志 | 关 | 打开 LightSSS 检查点 |
| `--lightsss-slots=N` | 数字 | 2 | 最多保留的检查点进程数 |
| `--lightsss-interval=N` | 数字 | 1 | 检查点间隔，单位秒，范围 1 到 86400 |
| `--commit-timeout=N` | 数字 | 0 | 连续 N 拍没有提交则失败；0 表示关闭 |
| `--difftest` | 标志 | 关 | 打开 Difftest 并加载参考模型 |
| `--difftest-ref=PATH` | 文本 | 空 | 参考模型共享库路径 |
| `--mmu` | 标志 | 关 | 打开软 MMU |
| `--ideal` | 标志 | 关 | 打开软后端 |

启用 `--difftest` 时必须同时提供 `--difftest-ref`，否则加载参考模型时会报 `missing --difftest-ref`。

### 退出状态与输出

- 只有 `SessionState::kNormal` 返回 0；Difftest 不一致、提交超时、内存越界、LightSSS 报错等都会返回非 0。
- 启用 Difftest 时会打印 `difftest reference: <path>`。
- 结束时打印 `simulation time: N`。当前 `tick()` 每拍调用两次 `timeInc(1)`，所以这个数值约为周期数的 2 倍（包含 `--reset-cycles` 的复位阶段）。
- Difftest 失败时会先把参考模型和 DUT 的完整架构状态分别打印，再逐项打印不一致的字段。

## 运行时机制

`Session` 的构造顺序是有约束的：

1. **services**：`memory` 先于 `lightsss`。`MemoryService` 分配 RAM 并加载镜像。
2. **DPI 模块**：`clint`、`plic`、`uart`、`difftest`、`mmu`、`ideal`。`Difftest` 构造时会通过 `current_memory()` 把镜像复制进参考模型，因此 memory service 必须先构造。
3. **platform**：创建 `VerilatedContext` 和 `VTop`，保持复位 `--reset-cycles` 拍。

主循环每次迭代：

1. `--commit-timeout` 非 0 时 `idle += 1`；
2. `platform->tick()`：先 `clock=0; eval()`，再 `clock=1; eval()`；所有 DPI 调用发生在 `eval()` 内；
3. 依次执行各 service 的 `on_posedge()`；返回 `false` 表示出错；
4. `idle >= commit_timeout` 则报错退出。

`session_fail()` 把当前 Session 标为错误；`session_progress()` 把 `idle` 清零。**目前只有 Difftest 的提交探针会调用 `session_progress()`**，所以 `--commit-timeout` 只能和 `--difftest` 一起使用，否则即使核在正常执行也会被判超时。

`finish()` 先调用平台的 `finish()` 打印仿真时间，再调用每个 service 的 `finish(error)`；LightSSS 在这里决定是唤醒检查点还是清理子进程。

## 功能模块

### 内存与镜像

- `MemoryService` 维护一份按 8 字节字存储的功能 RAM，大小由 `--ram-size` 决定，默认 256 MB。
- 镜像是裸二进制，从 RAM 偏移 0（物理地址 `0x8000_0000`）开始整段加载；镜像必须能放进 RAM。
- `--ram-size` 应与 RTL 顶层 `SoC` 的 `memBytes` 保持一致（当前默认 256 MB）。AXI4Memory 只接受 `[memBase, memBase + memBytes)` 范围内的突发，超出返回 DECERR；而功能 RAM 越界会直接把仿真标错。
- AXI4Memory 把一个突发拆成 8 字节字调用 `memory_read`/`memory_write`，读取按小端拼接；所有偏移必须 8 字节对齐。
- `memory_request` 只负责把时序请求交给 DRAM 模型并返回一个布尔值，表示是否接受；请求里携带的 id 由 `memory_response` 在完成时返回。

DRAM 模型两种：

- `simple`（默认）：`accept` 永远成功，请求进入 FIFO 后就视为完成，没有时序延迟；读写在后续的 `memory_response` 调用中按 FIFO 返回。
- `dramsim3`：编译时加 `-DEMU_DRAMSIM3`，运行时必须提供 `--dramsim3-ini` 和 `--dramsim3-outdir`。AXI4Memory 会根据 `will_accept` 反压，同一 ID 的读写保序，不同 ID 可以乱序完成。

### 软后端与 MMIO

`--ideal` 创建 `SoftBackend`。前端每送来一条已提交指令，`ideal_backend_inst` 就在 C++ 中完成：

- 用 `pc` 和功能 RAM 中的指令核对前端送来的 `inst`；不一致直接 `session_fail()`；
- 处理页错误、访问错误、非对齐取指等异常；
- 执行 RV64 I/M/A/F/D/C 和特权指令（浮点用 SoftFloat）；
- 维护 CSR、中断和异常状态；
- 把执行后的 GPR/FPR/CSR/PC 通过 DPI 输出回 RTL，供 Difftest 探针采样。

MMIO 地址窗口由软后端直接解码，不经过 AXI：

| 设备 | 基地址 | 说明 |
|---|---|---|
| CLINT | `0x0200_0000` | hart 0 的 `msip`、`mtimecmp`、`mtime`；`mtime` 由软后端按执行步数驱动，每 128 步加一 |
| PLIC | `0x0c00_0000` | 32 个 source（ID 0 保留），2 个 context（M/S） |
| UART | `0x1000_0000` | 16550 风格，按字节访问；发送写 stdout，接收从 stdin 非阻塞轮询 |

- UART 的中断接到 PLIC source 10；软后端每步更新设备状态并把中断按 `mip & mie`、特权级和委托位送给核。
- 只要访问落在 RAM 之外且设备解码失败，就按 load/store access fault 处理。
- 设备访问的提交在 Difftest 中标记为 `skip`：参考模型不执行这条指令，而是直接接收 DUT 的架构状态，避免 MMIO 副作用进入参考模型。

### 软 MMU

`--mmu` 创建 `SoftMmu`。前端每次取指都会通过 `SoftMmuDpi` 调用 `mmu_req`，参数包括特权级、`satp`、PMP 配置、访问类型和虚拟地址；返回值是物理地址、页错误和访问错误。

- 支持 Bare、Sv39、Sv48、Sv57；默认参数为 Sv48（`MMUParameters.svMode`）。
- 页表遍历通过 `memory_read` 读取功能 RAM，因此页表必须位于 RAM 窗口中。
- 同一次翻译会做 PMP 检查；PMP 的配置来源是请求里携带的 `pmpcfg0/pmpcfg2` 和 16 个 `pmpaddr`。
- `useSoftMmu` 默认为 `true`。把它改为 `false` 会走硬件 MMU 分支，但该分支目前是 `require(false, "hardware MMU is not implemented")`。

### Difftest

`--difftest` 通过 `dlopen` 加载 `--difftest-ref` 指定的共享库，要求导出以下 C 符号：

| 符号 | 语义 |
|---|---|
| `void difftest_init(void)` | 初始化参考模型 |
| `void difftest_memcpy(uint64_t addr, void* buf, size_t n, bool direction)` | 在 DUT/参考模型之间搬运内存；`direction=1` 表示写入参考模型 |
| `void difftest_regcpy(void* state, bool direction)` | 搬运架构状态 |
| `void difftest_exec(uint64_t n)` | 让参考模型执行 n 条指令 |
| `void difftest_raise_trap(uint64_t cause, uint64_t tval)` | 保留的注入接口 |

加载后框架会把 RAM 里的镜像复制到参考模型的 `0x8000_0000`，长度等于镜像文件大小。**这个基地址目前是写死的**，与 `SoC` 的默认内存基址一致。

`DiffArchCommit` 探针每次提交送出：

- 1 个提交槽的 `valid`/`skip`；
- 32 个 GPR、32 个 FPR；
- 19 个 CSR：`privilege`、`mstatus`、`sstatus`、`mepc`、`sepc`、`mtval`、`stval`、`mtvec`、`stvec`、`mcause`、`scause`、`satp`、`mip`、`mie`、`mscratch`、`sscratch`、`mideleg`、`medeleg`、`fcsr`；
- `pc`。

C++ 侧的处理规则：

- 只要有一个提交槽标记 `skip`，就把 DUT 状态整体 `regcpy` 到参考模型，不执行、不比较；
- 否则对有效且非 `skip` 的提交调用 `exec(steps)`，再比较 GPR/FPR/CSR/PC；
- 比较不一致时打印双方状态和字段差异，并 `session_fail()`。

提交槽宽度目前在 C++ 中固定为 1（`kCommitWidth`）。如果修改 `DiffArchCommit` 的 `commitWidth`，需要同步更新 `difftest.cpp` 里的 `kCommitWidth`（字数校验 `kArchWords` 由它推导）。

### 波形

- 构建时固定加 `-DEMU_TRACE_FST`，所以运行时只支持 FST（不是 VCD）。
- `--dump-wave` 打开波形；默认只在 `clock=1` 的上升沿后记录，`--dump-wave-full` 才记录两个半周期。
- `--wave-path` 为空时输出到当前目录的 `wave.fst`。
- 与 LightSSS 同时使用时，正常结束的进程**不会**产生波形；只有检查点子进程被唤醒后才打开波形并继续记录。这是为了不让 fork 共享的 trace 文件句柄互相干扰。

### LightSSS

- `--lightsss` 打开基于 `fork()` 的检查点机制。
- 每隔 `--lightsss-interval` 秒 fork 一次，最多保留 `--lightsss-slots` 个进程；超过时杀掉最老的。
- 仿真失败时唤醒最老的检查点，杀掉其余子进程，子进程从 fork 点继续执行并打开波形，因此可以看到失败前的现场。
- 子进程恢复后会调用 `at_clone()` 重建 Verilator 的线程池，然后打开波形。
- 每次 fork 都会复制整个进程地址空间，内存占用随槽位数增加；间隔太小会明显拖慢仿真。
- 依赖 POSIX `fork()`，不支持没有该机制的平台。

### 提交超时

`--commit-timeout=N` 在连续 N 拍没有收到提交时结束仿真并报错：

```text
no commit for N cycles
```

如前面所述，提交进度由 Difftest 探针上报，因此该参数只在启用 Difftest 时有效。它适合捕捉死锁、前端卡死或后端不再推进的情况。

## Probe 与 DPI 二次开发

### Probe 机制

Probe 用来把 RTL 内部的一拍数据导出到 C++。它在 Chisel 侧生成一个 `ExtModule` 黑盒，黑盒在 `posedge clock` 且 `enable` 有效时调用一个 DPI 函数；DPI 函数把扁平化后的字段打包成 `uint64_t[]`，再交给 C++ sink。

关键类型：

| 类型 | 作用 |
|---|---|
| `ProbeBundle` | 探针数据基类；子类加字段 |
| `ProbeModule.apply` | 注册一个探针并返回可驱动的 Wire |
| `ProbeExt` | 自动生成并实例化的 Verilog 黑盒 |
| `ProbeFiles.write` | 生成 `probes.cpp` 和每个探针的 `.sv` 文件 |
| `DifftestModule` | `ProbeModule` 的 Difftest 特化，`kind = "difftest"` |

字段扁平化规则（`ProbeDpi.flatten`）：

- 支持 `Bool`、`UInt`、`Vec`、`Bundle`；
- `Bundle` 按源码顺序展开，`Vec` 元素加 `_0`、`_1` 后缀；
- 每个字段宽度必须在 1 到 64 位之间；
- 单个探针除 `valid` 外最多 160 个字段；
- 名为 `valid` 的 `Bool` 字段被当作 `enable`，不进入数据字；没有 `valid` 时 `enable = !reset`；
- `delay > 0` 会把数据和 `valid` 一起打拍；
- `dontCare = true` 会把探针置为 `DontCare` 且 `valid = false`。

同名探针（`kind.moduleName`）只注册一次；若两次注册的字段不同会直接报错。

### 添加自定义 Probe

以导出一个提交事件为例：

```scala
import chisel3._
import probe._

class CommitEvent extends ProbeBundle {
  val valid = Bool()
  val pc = UInt(64.W)
  val inst = UInt(32.W)
}

class MyModule extends Module {
  // ...
  val ev = ProbeModule(
    gen = new CommitEvent,
    kind = "commit",
    sink = "commit_probe_push",
    extPrefix = "CommitExt",
  )
  ev.valid := fire
  ev.pc := pc
  ev.inst := inst
}
```

在生成入口的末尾调用一次收集函数（如果同时用了 Difftest，`DifftestModule.collect` 已经包含这一步）：

```scala
ProbeModule.collect("dut", "out/verilog")
```

生成的 `probes.cpp` 会声明并调用：

```cpp
extern "C" void commit_probe_push(
    const char* name, const uint64_t* words, int nwords);
```

因此需要在 `rtl-sim` 的 C++ 源码里实现这个符号，例如新增一个 DPI 模块：

```cpp
#include <cstdint>
#include <cstdio>

#include "dpi-c/dpi.h"

namespace {
class CommitProbe final : public DpiModule {
 public:
  CommitProbe() { /* 初始化 */ }
  ~CommitProbe() override { /* 清理 */ }
};
}  // namespace

extern "C" void commit_probe_push(const char* name, const uint64_t* words,
                                  int nwords) {
  if (nwords < 2) return;
  const uint64_t pc = words[0];
  const uint64_t inst = words[1];
  // 在这里记录、统计或打印
  (void)name;
  (void)pc;
  (void)inst;
}

std::unique_ptr<DpiModule> create_commit_probe() {
  return std::make_unique<CommitProbe>();
}
```

然后把 `create_commit_probe` 加入 `rtl-sim/dpi-c/dpi.cpp` 的 `kModules` 表（不需要参数时 `register_options` 填 `nullptr`）。Justfile 会自动把 `dpi-c/` 下的新 `.cpp` 加入编译。

注意：

- DPI 调用只应发生在 `always @(posedge clock)` 中，不要在组合逻辑里调用；
- 有副作用的 C++ 接口应把输出打一拍再返回（参考 `AXI4MemoryDpi` 的写法），避免 Verilator 对组合锥的重复求值造成多次调用；
- Probe 黑盒不会给 CPU 增加端口，但会出现在层次结构中；
- 自定义 `extPrefix` 的过期 `.sv` 不会被 `ProbeFiles.write` 自动清理（它只清理 `DiffExt*.sv`），换名字时请手动删掉旧文件。

### 添加 DPI 模块

以新增一个带参数的 DPI 模块为例，步骤是：

1. **Chisel 侧**：写一个 `ExtModule`（或直接 `setInline` 一段 SV），用 `import "DPI-C" function ...` 声明 C 函数，并保证端口宽度和 C 签名一致。参考 `ansercore/src/soc/device/axi/AXI4Memory.scala`、`ansercore/src/mmu/softMMU/softMMU.scala`、`ansercore/src/backend/softBackend/softBackend.scala`。
2. **C++ 侧**：新增 `.cpp`，实现 `extern "C"` 入口函数；如果需要生命周期和状态，再实现一个 `DpiModule` 子类和 `create_xxx()` 工厂。
3. **注册**：把 `{register_xxx_options, create_xxx}` 加入 `dpi.cpp` 的 `kModules` 表；参数用 `options.add(...)` 注册。
4. **构建**：`rtl-sim` 根目录已经在 include path 中，头文件按 `dpi-c/...` 引用；`dpi-c/` 下的源文件会被自动收集。
5. **错误与进度**：需要终止仿真时调用 `session_fail()`；需要喂提交超时的模块调用 `session_progress()`。

如果新模块依赖内存服务，注意它会在 `MemoryService` 之后构造；如果依赖 Difftest 的初始化结果，则要放在 `difftest` 之后。

### 添加 Service

Service 是每个周期在主循环里执行一次的 C++ 组件，适合做统计、检查点、外部激励等。

```cpp
#include "service/service.h"

class MyService final : public SimService {
 public:
  const char* name() const override { return "my-service"; }
  bool on_posedge() override { return true; }   // false 表示仿真失败
  void finish(bool error) override { /* 收尾 */ }
};

std::unique_ptr<SimService> create_my_service() {
  return std::make_unique<MyService>();
}
```

把 `{register_my_options, create_my_service}` 加入 `rtl-sim/service/service.cpp` 的 `kModules`。`on_posedge()` 在每次 `platform->tick()` 之后执行，各 service 按注册顺序依次执行；`finish(error)` 在仿真结束时执行。

### 更换或新增顶层

如果要把一个不同的顶层接到仿真框架：

1. 新增一个 Chisel `App`（或者在现有 `Main` 里换 `gen`），把 SV 输出到 `out/verilog`；调用 `DifftestModule.configure(args.contains("--difftest"))`（在 elaborating 之前）和 `DifftestModule.collect("dut", "out/verilog")`（在之后）。
2. 修改 Justfile：
   - `sv` recipe 里的 `mill ... runMain` 换成新的 App；
   - `compile` 的 `_compile` 目标名换成新的顶层名；
   - 保持 `--top-module {{target}}` 和 `--prefix VTop`，或者在 `verilator.cpp` 里同步修改类名。
3. `VerilatorPlatform` 假定顶层有 `clock` 和 `reset` 两个端口（Chisel `Module` 默认提供），并且可执行文件从 `VTop.h` 构造。若端口名或层次变了，需要改 `rtl-sim/platform/verilator/verilator.cpp`。
4. 如果新顶层的内存基址或大小变化，同步修改 `MemoryService` 的镜像基址、`SoC` 的 `memBase/memBytes` 和参考模型 ABI 里的复制地址。

`SimTop` 这个封装用于"CPU 就是仿真顶层"的场景：它把 CPU 的所有端口原样暴露出来，跳过 `clock/reset`，并在构建结束后自动执行 `collect`（默认目录是 `build/generated-src`，接入现有 Justfile 时要改成 `out/verilog` 或同步修改构建脚本）。当前 SoC 流程没有使用它，因为 Probe 黑盒直接挂在 CPU 层次内部，顶层叫什么名字不影响采样。

## 常见问题

**`mmu_req called without --mmu` / `ideal_backend_inst called without --ideal`**

RTL 里实例化了对应 DPI，但运行时没有加 `--mmu` 或 `--ideal`。这两个参数在当前 SoC 上是必填的。

**`difftest_probe_push` 触发断言**

SV 生成时启用了 Difftest 探针（`just sv` 时 `DIFFTEST=true`），但运行时没有 `--difftest`。要么加参数，要么用 `DIFFTEST=false just compile` 重新生成不带探针的 RTL。

**`missing --image` / `image path does not exist` / `failed to load image`**

`--image` 必填且路径必须存在；镜像大小不能超过 `--ram-size`。

**`no commit for N cycles`**

提交超时。确认启用了 `--difftest`（只有它会上报提交进度），或者把 `--commit-timeout` 设为 0。也可能是前端确实卡死，结合波形定位。

**`difftest mismatch`**

输出会包含参考模型和 DUT 的完整状态以及逐字段差异。先确认 RTL 的 MMIO/中断行为与参考模型一致；MMIO 指令本来就不会在参考模型里执行。若只改了 `DiffArchCommit` 的字段，检查 C++ 的 `kArchWords` 和 `handle_arch_commit` 是否同步。

**`memory request/write/read is not 8-byte aligned`**

AXI4Memory 和功能 RAM 都要求 8 字节对齐访问。检查 AXI 地址和 burst 的起点。

**内存越界**

`--ram-size` 与顶层 `SoC` 的 `memBytes` 不一致，或者镜像超过了 RAM。两者应保持一致。

**没有生成波形**

- 确认加了 `--dump-wave`；
- 与 `--lightsss` 同时使用时，只有失败的检查点被唤醒后才会有波形；想看正常运行的波形，先关掉 LightSSS；
- 确认构建时保留了 `-DEMU_TRACE_FST`。

**DRAMSim3 相关错误**

`--dramsim3-ini` 指向的配置文件必须存在，`--dramsim3-outdir` 必须可创建；这些参数只有在 `DRAM_BACKEND=dramsim3` 编译出的二进制里才存在。

**Probe elaboration 报错**

字段超过 64 位、探针超过 160 个字、同名探针字段不一致，都会在 Chisel 生成阶段报错。按提示缩短字段或拆分探针。

## 当前限制

- 只有前端（含 ICache）是真实 RTL；后端、MMU、设备都是功能模型。性能分析不能直接用于后端。
- 硬件 MMU 分支未实现，必须使用 `useSoftMmu = true`。
- `SoC` 的 AXI 只有 RAM 一个从设备；UART/PLIC/CLINT 是软后端的功能模型，没有 RTL 版本参与仿真。
- 参考模型镜像固定复制到 `0x8000_0000`。
- 单 hart；CLINT 只建模 hart 0，PLIC 有 M/S 两个 context。
- Difftest 快照不包含 PMP、PMA、`mhartid`、周期/指令计数器等只读状态，这些字段不参与比较。
- 提交宽度在 Difftest 的 C++ 处理器里固定为 1。
- LightSSS 依赖 POSIX `fork()`；检查点间隔过小会显著拖慢仿真并增加内存占用。
