# 00 - QEMU 靶机与远程工作流

## 写给谁

这是 **Linux SysLab** 的入门模块，假设你刚刚启动了开发容器，此前可能从未接触过 QEMU 或“宿主机—靶机”联合调试模式。

完成本模块后，你将熟悉后续所有底层实验（Linux 排障、网络抓包、`perf`、`ftrace`、`eBPF`、`Perfetto`、设备树）共同依赖的工作方式：
- 在**开发容器（Host）**里编辑、编译和发起远程调试；
- 在**QEMU 靶机（Target）**里运行程序、复现故障和做内核级观测；
- 通过 **9P 共享目录**、**SSH 多终端**、**`qcow2` 快照**和 **GDB 远程端口**把两边串成一体。

## 为什么不只用一个 Docker 容器？

Docker 容器与宿主机共享同一个 Linux 内核，因此在普通容器里直接练习内核与网络底层工具时，常会遇到三类限制：
1. 容器默认隔离或禁用了 `tracefs`、`perf_event_open` 与部分网络/内核参数修改；
2. 在容器里修改内核追踪开关或防火墙规则，可能直接影响宿主机或其他容器；
3. 容器无法模拟另一种 CPU 架构（例如在 x86_64 电脑上研究 ARM64 设备树）。

QEMU 会在容器内部启动一台拥有独立内核与独立文件系统的轻量 Linux 虚拟机，用来承担“靶机”角色；而代码编写与编译仍然留在速度更快、工具更全的开发容器里。

```text
开发容器 (Host)                         QEMU 靶机 (Target)
┌──────────────────────┐                ┌──────────────────────┐
│ 编辑代码 / gcc 编译   │ ── 9P 共享 ──► │ /mnt/lab 直接运行     │
│ lab-vm ssh (多终端)  │ ── SSH:2222 ──► │ ps / strace / ftrace │
│ gdb ./program        │ ── GDB:1234 ──► │ gdbserver :1234      │
│ lab-vm reset         │ ── 重建快照 ──► │ overlay.qcow2 还原    │
└──────────────────────┘                └──────────────────────┘
```

## 实验列表

| 实验 | 主题 | 运行环境 | 预计耗时 |
|---|---|---|---|
| [01-first-boot](01-first-boot/) | 启动靶机与 9P 共享目录：看清宿主机与靶机的边界 | `Host + QEMU` | 15 分钟 |
| [02-multi-terminal](02-multi-terminal/) | 多终端协同：一个终端运行程序，另一个终端实时观测 | `QEMU x86_64` | 15 分钟 |
| [03-snapshot-reset](03-snapshot-reset/) | `qcow2` 差分快照：破坏系统与 1 秒恢复初始态 | `Host + QEMU` | 10 分钟 |
| [04-remote-gdb](04-remote-gdb/) | 远程调试：宿主机 GDB 连接靶机 `gdbserver` 定位 Bug | `Host + QEMU` | 20 分钟 |
| [05-arm64-dtb-preview](05-arm64-dtb-preview/) | 跨架构初探：ARM64 交叉编译与 QEMU 设备树导出 | `Host + QEMU arm64` | 15 分钟 |

建议按编号从 [实验 01](01-first-boot/) 顺序完成。
