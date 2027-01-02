# 04 - 内存故障与并发安全专题（Sanitizers + Valgrind）

> **运行环境**　`Host 开发容器`（全部实验在容器内使用 `gcc` Sanitizers 与 `Valgrind` 工具集完成）
>
> **当前进度**　5 / 7 已完成。先从 [实验 01：为什么越界没崩溃？ASan 影子内存原理与堆/栈/全局越界排障](01-asan-shadow-and-overflow/) 开始。

## 为什么学完 GDB 还要学内存检测工具？

在 [模块 03（GDB）](../03-gdb/) 中，我们学会了在程序崩溃或已知某个变量被篡改时（借助 `watch` 观察点）定位问题。但在真实的 C / C++ 系统与嵌入式开发中，内存与并发缺陷最棘手的地方在于 **第一现场往往静默无声**：

- **越界几字节不会段错误**：Linux 内核按 4 KB 页做内存保护，数组多写 1 ~ 4 字节通常仍落在合法映射页内，当时既不崩溃也不报错，直到几千行后才在毫不相干的函数里炸开；
- **释放后使用（UAF）极难稳定复现**：刚 `free()` 的内存块平时还留在原处可读可写，一上生产高并发被新对象复用就随机写坏数据；
- **未初始化读取、慢性泄漏与瞬时峰值 OOM**：地址本身合法，普通调试器根本不会拦停；
- **多线程数据竞争与锁顺序隐患**：平时测试凑巧没撞上，一上多核高负载就偶发算错账或死锁。

本模块将 **编译期插桩家族（ASan / LSan / UBSan）** 与 **免重编动态二进制插桩家族（Valgrind Memcheck / Massif / DHAT / Helgrind）** 结合，从底层检测机制到报告逐行解读，再到与 GDB 的实时联调，建立完整的内存排障体系。

## 学习路线

整个模块共 7 个递进实验（外加结课总复习词典 `SUMMARY.md`），分为三个阶段：

```mermaid
flowchart TD
    subgraph S1["阶段一：编译期插桩利器（ASan / LSan / UBSan）"]
        L1["01 · ASan 影子内存与堆/栈/全局越界"] --> L2["02 · UAF、作用域悬垂指针与隔离区机制"]
        L2 --> L3["03 · LSan 内存泄漏、UBSan 未定义行为与工程集成"]
    end

    subgraph S2["阶段二：免重编二进制剖析（Valgrind 工具集）"]
        L4["04 · Memcheck 未初始化读取、内存重叠与四类泄漏"] --> L5["05 · Massif 堆栈峰值与 DHAT 访问效率剖析"]
        L5 --> L6["06 · Helgrind 数据竞争与锁顺序死锁预警"]
    end

    subgraph S3["阶段三：GDB 实时联调与工程选型"]
        L7["07 · ASan / Valgrind (vgdb) 联动 GDB 与全场景选型"]
    end

    L3 --> L4
    L6 --> L7

    style L1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L2 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L3 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L4 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L5 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L6 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style L7 fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

## 实验列表

| 实验 | 环境 | 要解决的问题 | 核心内容 | 状态 |
|---|---|---|---|---|
| [01-asan-shadow-and-overflow](01-asan-shadow-and-overflow/) | `Host` | 数组只越界 1 字节程序不崩也不报错，怎么抓第一现场？ | 4 KB 页保护盲区、ASan 红区（Redzone）与 8:1 影子内存（Shadow Memory）原理，逐行拆解三段式报告与影子编码，实战堆/栈/全局缓冲区越界 | ✅ 已完成 |
| [02-uaf-scope-and-double-free](02-uaf-scope-and-double-free/) | `Host` | 内存释放或出作用域后，为什么野指针平时不崩、上线乱踩数据？ | Quarantine 隔离区延迟复用与毒化机制，精读 UAF 三段调用栈，实战 `heap-use-after-free`、`double-free` / `invalid-free`、`stack-use-after-scope` 与 `stack-use-after-return` | ✅ 已完成 |
| [03-lsan-ubsan-and-init-order](03-lsan-ubsan-and-init-order/) | `Host` | 慢性内存泄漏、有符号溢出/非法移位等未定义行为怎么抓？ | LSan 可达性扫描、直接/间接泄漏与 `suppressions` 抑制文件；UBSan 捕获整数溢出/移位/未对齐访问；附 C++ 全局构造顺序检测与 Makefile/CMake 集成 | ✅ 已完成 |
| [04-valgrind-memcheck-and-uninit](04-valgrind-memcheck-and-uninit/) | `Host` | 无源码不能重编，或读了未初始化内存导致分支乱跳怎么办？ | Valgrind VEX 动态二进制插桩、`A bits` / `V bits` 逐位初始化追踪、`--track-origins=yes` 溯源、参数内存重叠检测与 Memcheck 四类泄漏定性 | ✅ 已完成 |
| [05-massif-and-dhat-profiling](05-massif-and-dhat-profiling/) | `Host` | 报告零泄漏却因内存飙高被 OOM 杀掉，或分配利用率极低怎么查？ | `Massif`（含 `--stacks=yes`）堆/栈全周期峰值曲线与 `ms_print` 峰值快照树解读；结合 `DHAT` 剖析冗余分配与高频短命内存块 | ✅ 已完成 |
| `06-helgrind-race-and-lock-order` | `Host` | 多线程偶发算错账或潜藏死锁风险，怎么在没卡死前提前报警？ | `Helgrind`（对比 `DRD`）抓获无锁并发读写的数据竞争（Data Race），以及未真正卡死前的加锁顺序反转预警（Lock Order Violation） | 规划中 |
| `07-gdb-integration-and-selection` | `Host` | 报错瞬间怎么直接停进 GDB 看上下文？不同场景到底选哪个工具？ | ASan + GDB（`abort_on_error=1` / `__asan_report_error`）、Valgrind `vgdb` 联动与运行期 `monitor leak_check`，以及开销/重编译/ARM64 嵌入式选型总表 | 规划中 |

> 注：Valgrind 工具集中的 CPU 指令热点与缓存命中率模拟工具（`Callgrind` / `Cachegrind`）属于 CPU 性能优化范畴，将在后续 [07 - perf 性能剖析与火焰图](../07-perf/) 模块中与硬件 PMU 采样对照讲解。

## 前置衔接

- 阅读工具打印的调用栈与符号依赖 `-g` 调试信息，如需回顾可查看 [模块 02 实验 06：调试信息与符号剥离](../02-elf-and-linking/06-debuginfo-strip-and-addr2line/)。
- 实验 06 的锁顺序死锁预警与实验 07 的 GDB 实时联调会衔接 [模块 03：GDB 源码级与远程调试](../03-gdb/)。

历史旧版实验保留在 [legacy-v1/asan](../../legacy-v1/asan/) 与 [legacy-v1/valgrind](../../legacy-v1/valgrind/) 中供对照参考。
