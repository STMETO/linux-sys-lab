# 07 - perf 性能剖析与火焰图

> 运行环境： **`QEMU x86_64` + `Host 容器`**
>
> 状态：🚧 **V2 重构筹备中**

## 模块目标

CPU 热点采样、调用栈还原、火焰图解读、调度/IO/网络 Tracepoint 分析，以及与 Valgrind `Callgrind` / `Cachegrind`（无硬件 PMU 环境下的确定性指令调用图与 CPU 缓存未命中模拟）的对比实战。

本模块将按照 [V2 实验编写规范](../../docs/LAB_STANDARD.md) 全新编写。历史旧版实验暂存于仓库根目录的 `legacy-v1/`（及 `archive/v1` 分支）供对照参考。
