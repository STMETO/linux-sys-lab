# 03 - GDB 源码级与远程调试

> **运行环境**　`Host 容器 + QEMU 靶机`（实验 01 ~ 04、06 ~ 07 在开发容器完成；实验 05 的 Core Dump 生成与实验 08 的 `gdbserver` 远程调试配合 `lab-vm` 靶机完成）
>
> **当前进度**　8 / 8 已全部完成。先从 [实验 01：第一次 GDB 会话、断点管理与 `int3` 底层原理](01-first-session-and-breakpoints/) 开始；学完后可通读 [模块 03 知识总览与核心概念词典](SUMMARY.md) 系统复盘。

## 为什么学 GDB？

在 [模块 01](../01-build-systems/) 和 [模块 02](../02-elf-and-linking/) 中，我们已经能够从构建产物和 ELF 静态信息里分析程序布局、符号、动态库与崩溃地址。

但很多问题发生在程序 **运行过程** 中，只靠静态检查或反复加 `printf` 重编很难定位：

- **逻辑分支走偏了**：循环跑了几百次，某一次计算结果突然不对，想知道出错那一刻各个变量的真实值。
- **内存被暗中改坏了**：某个全局状态或结构体字段莫名其妙变成非法值，却找不到是哪行代码动的手。
- **程序卡死或偶发崩溃**：多线程互相持锁死锁，或者程序在目标设备上崩溃后只留下一份 Core Dump。
- **目标设备资源受限**：嵌入式开发板或靶机上只放了 `strip` 瘦身后的程序，无法在本地安装完整 GDB，需要从宿主机远程调试。

本模块围绕上述真实排障场景，从第一条断点命令一路推进到多线程死锁、Core Dump 事后分析与 `gdbserver` 跨机远程调试。

## 学习路线

整个模块共 8 个递进实验，分为三个阶段：

```mermaid
flowchart TD
    subgraph S1["阶段一：控制执行与观测数据（Host 容器）"]
        L1["01 · 第一次 GDB 会话、断点与 int3 原理"] --> L2["02 · 单步控制、TUI 分屏与调用栈"]
        L2 --> L3["03 · 透视变量、结构体、数组与裸内存"]
    end

    subgraph S2["阶段二：复杂故障精准定位（Host + QEMU）"]
        L4["04 · 条件断点、自动命令与硬件观察点"] --> L5["05 · 信号处理与 Core Dump 事后破案"]
        L5 --> L6["06 · 多线程调试、死锁排查与 attach"]
    end

    subgraph S3["阶段三：底层优化与远程调试（Host + QEMU）"]
        L7["07 · 汇编调试、-O2 优化排障与 .gdbinit"] --> L8["08 · gdbserver 远程调试与跨架构配置"]
    end

    L3 --> L4
    L6 --> L7

    style L1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L2 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L3 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L4 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style L5 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style L6 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style L7 fill:#fef3c7,stroke:#d97706,color:#78350f
    style L8 fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

## 实验列表

| 实验 | 环境 | 要解决的问题 | 核心内容 | 状态 |
|---|---|---|---|---|
| [01-first-session-and-breakpoints](01-first-session-and-breakpoints/) | `Host` | 怎么让程序停在指定位置，断点底层靠什么生效？ | `-g` 调试信息、`run`/`break`/`continue`/`info b`/`disable`/`delete`，跨文件设断点，以及软件断点 `0xcc`（`int3`）触发暂停的底层机制 | ✅ 已完成 |
| [02-stepping-and-call-stack](02-stepping-and-call-stack/) | `Host` | 单步总钻进库函数出不来，多层调用怎么往上追？ | `next`/`step`/`finish`/`until`、TUI 分屏（`layout src`/`split`）、`bt`/`bt full`/`frame`/`up`/`down` 与 `RBP`/`RSP`/`RIP` 栈帧结构 | ✅ 已完成 |
| [03-inspect-data-and-memory](03-inspect-data-and-memory/) | `Host` | 指针指飞、数组越界、结构体字段错乱怎么看？ | `print` 格式化与数组切片（`*ptr@N`）、`ptype`/`display`/`info locals`、`x/` 查看裸内存、`set var` 与 `call` 现场验证假设 | ✅ 已完成 |
| [04-conditional-breaks-and-watchpoints](04-conditional-breaks-and-watchpoints/) | `Host` | 循环几百次才出错、变量不知被谁改坏怎么抓？ | 条件断点（`break ... if`）、`ignore`、`commands` 自动执行脚本，以及硬件/软件观察点（`watch`/`rwatch`/`awatch`）追踪内存写改凶手 | ✅ 已完成 |
| [05-signals-and-core-dump](05-signals-and-core-dump/) | `Host + QEMU` | 线上偶发段错误无法复现，怎么靠 Core Dump 破案？ | `info signals`/`handle` 信号控制、`catch` 捕获点，在 QEMU 靶机配置 `ulimit -c` 与 `core_pattern` 生成真实 `core`，联动 `strip`/`.debug` 离线还原现场（含 `gcore` 快照） | ✅ 已完成 |
| [06-threads-and-deadlock](06-threads-and-deadlock/) | `Host` | 多线程程序卡死不动，怎么查出谁锁死了谁？ | `info threads`/`thread`/`thread apply all bt`、`scheduler-locking` 防切线程、定位 AB-BA 互斥锁死锁（查看 `__data.__owner`）与 `gdb -p` 附着运行中进程 | ✅ 已完成 |
| [07-asm-optimization-and-gdbinit](07-asm-optimization-and-gdbinit/) | `Host` | `-O2` 优化下变量显示 `<optimized out>` 怎么办？ | `disassemble /s`、`stepi`/`nexti`、`layout regs` 查寄存器传参、对比 `-O0` 与 `-O2` 行为差异，编写 `.gdbinit` 与自定义 `define` 宏提升效率 | ✅ 已完成 |
| [08-remote-gdbserver-and-arm64](08-remote-gdbserver-and-arm64/) | `Host + QEMU` | 目标板只有瘦身程序没装 GDB，怎么源码级调试？ | RSP 双端架构、QEMU 靶机 `gdbserver` 启动与 `--attach` 模式、宿主机加载完整符号/`target remote` 远程调试，以及 ARM64 `gdb-multiarch` 与 `set sysroot` 跨架构配置 | ✅ 已完成 |

## 总结与复盘

- 完成全部 8 个实验后，建议通读 [模块 03 知识总览与核心概念词典](SUMMARY.md)，按实验顺序系统复盘 `ptrace`/`int3`、栈帧 `CFA`、对齐空洞与小端序、硬件观察点 `DR0~DR3`、Core Dump、`LWP` 与死锁 `__owner`、`-O2` 汇编调用约定以及 `gdbserver` RSP / ARM64 `sysroot` 等核心概念、12 组易混对比与排障命令检索表。

## 前置衔接

- 如果还不熟悉 `-g` 调试符号、PIE 地址与 `strip`/`.debug` 分离，建议先回顾 [模块 02 知识总览](../02-elf-and-linking/SUMMARY.md)。
- 实验 05 与实验 08 需要用到 QEMU 靶机（`lab-vm up` / `lab-vm ssh` / 9P 共享目录），如需复习操作可查看 [模块 00：QEMU 靶机与远程工作流](../00-qemu-lab/)。

历史旧版实验保留在 [legacy-v1/gdb](../../legacy-v1/gdb/) 中供对照参考。
