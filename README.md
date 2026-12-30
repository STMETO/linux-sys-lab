# Linux SysLab

面向 C/C++ 与 Linux 工程师的系统底层、调试、排障与内核追踪实践项目。

每个实验都是一个可独立运行的工程场景，包含源码、构建脚本与分步说明，围绕 **复现现象 → 收集证据 → 定位根因 → 修复验证** 的流程展开。

> **版本说明**：当前分支正在进行 V2 架构升级与课程重写。V1 历史教程保留在 [`legacy-v1/`](legacy-v1/) 目录以及 `archive/v1` 分支、`v1-legacy` 标签中，供对照参考。

---

## 一、环境架构

许多内核与底层工具（`ftrace`、`eBPF/bpftrace`、`perf`、`Perfetto`、`tc netem`、设备树）依赖独立的 Linux 内核环境，在普通容器或非 Linux 宿主机上往往受限。

本项目采用 **开发容器（Host） + 容器内 QEMU 靶机（Target）** 的双层结构：

```text
┌────────────────────────────────────────────────────────────────────┐
│  宿主机（Windows / Linux / macOS）                                  │
│  VS Code（编辑代码） · 浏览器（查看 Perfetto UI / 火焰图 SVG）        │
└───────────────────────────────┬────────────────────────────────────┘
                                │ Docker Compose 启动
                                ▼
┌────────────────────────────────────────────────────────────────────┐
│  开发容器：linux-sys-lab（Host 开发机 + QEMU 宿主）                  │
│                                                                    │
│  ┌──────────────────────────┐    SSH / GDB    ┌─────────────────┐  │
│  │  Host 工具链 & 用户态实验  │ ◄─────────────► │ QEMU 靶机        │  │
│  │  • gcc / cmake / dtc     │                 │ • 独立 Linux 内核│  │
│  │  • aarch64 交叉编译       │                 │ • ftrace / eBPF │  │
│  │  • gdb / asan / valgrind │                 │ • perf/Perfetto │  │
│  │  • strace / ltrace       │                 │ • tcpdump / tc  │  │
│  │  • lab-vm 管理脚本        │                 │ • arm64 设备树  │  │
│  └────────────┬─────────────┘                 └────────┬────────┘  │
│               │           9P 共享目录                   │           │
│               └────► /workspace/linux-sys-lab ◄────────┘           │
│                      （容器内）  ⇄  （靶机 /mnt/lab）                │
└────────────────────────────────────────────────────────────────────┘
```

- **开发与运行分工**：编辑、Git 与编译在容器（或宿主机 VS Code）中完成；需要独立内核的实验在 QEMU 靶机中执行。两侧通过 9P 实时共享项目目录，编译产物与追踪文件（`.perfetto-trace`、`.pcap`、火焰图）无需手动拷贝。
- **内置靶机镜像**：`env/docker/Dockerfile` 采用 3 阶段构建，构建容器镜像时会同时打包好基于 Debian 12 官方内核（含 BTF、`ftrace`、`perf`、`9p`）的 QEMU 靶机母盘，无需单独编译内核。
- **快照隔离**：靶机磁盘基于只读母盘 `base.qcow2` 创建差分层 `overlay.qcow2`，系统或网络配置损坏时可通过 `lab-vm reset` 恢复初始状态，且不影响共享目录中的代码。

---

## 二、快速部署

### 前置依赖
仅需在宿主机安装 **Docker**（Windows 建议使用 Docker Desktop + WSL2；Linux / macOS 安装 Docker 与 Compose 插件）。

### 1. 启动开发容器

**Linux / macOS / WSL2：**
```bash
git clone --recurse-submodules https://github.com/STMETO/linux-sys-lab.git
cd linux-sys-lab

# 构建并启动容器（自动探测 /dev/kvm，存在则启用 KVM 加速）
./scripts/syslab.sh up

# 进入开发容器
./scripts/syslab.sh enter
```

**Windows (PowerShell)：**
```powershell
git clone --recurse-submodules https://github.com/STMETO/linux-sys-lab.git
cd linux-sys-lab

# 构建并启动容器（自动探测 WSL2 中的 /dev/kvm）
.\scripts\syslab.ps1 up

# 进入开发容器
.\scripts\syslab.ps1 enter
```

- 默认使用国内北外 HTTPS 镜像源（`APT_MIRROR=cn`），首次构建约 3~5 分钟；海外网络可指定官方源：
  ```bash
  APT_MIRROR=global ./scripts/syslab.sh up
  ```
- 如需使用 **VS Code Remote-SSH** 连接容器：容器默认启动 `sshd`，端口为 `127.0.0.1:2228`，用户 `root`，默认密码 `syslab`（可通过环境变量 `SYSLAB_SSH_PORT` 修改映射端口）。

### 2. 启动并进入 QEMU 靶机

进入容器终端后：

```bash
# 启动后台 x86_64 靶机
lab-vm up

# 免密 SSH 登录靶机（默认进入共享目录 /mnt/lab，支持多终端同时登录）
lab-vm ssh
```

验证靶机内核与核心工具状态：

```bash
lab-vm exec "uname -r && ls -lh /sys/kernel/btf/vmlinux && bpftrace --version && perf --version"
```

---

## 三、`lab-vm` 常用命令

| 命令 | 说明 |
|---|---|
| `lab-vm up` | 后台启动 `x86_64` 靶机（自动选择 KVM 或 TCG） |
| `lab-vm ssh` | 免密 SSH 登录靶机交互终端 |
| `lab-vm exec "<命令>"` | 在靶机内执行单条命令并返回输出 |
| `lab-vm status` | 查看运行状态、端口映射与差分盘占用 |
| `lab-vm log` | 查看靶机串口启动日志 |
| `lab-vm reset` | 重置靶机差分盘为干净初始状态 |
| `lab-vm down` | 关闭靶机 |
| `lab-vm dump-arm64-dtb` | 导出并反编译 QEMU ARM64 `virt` 设备树（`.dtb` / `.dts`） |

**默认端口与目录映射（容器内部）：**
- 共享目录：容器 `/workspace/linux-sys-lab` ⇄ 靶机 `/mnt/lab`
- 靶机 SSH：`127.0.0.1:2222` → 靶机 `22`（默认免密；串口登录密码 `lab`）
- 靶机 GDB：`127.0.0.1:1234` → 靶机 `1234`（用于 `gdbserver` 远程调试）

---

## 四、学习路线

| 阶段 | 模块 | 运行环境 | 内容范围 | 状态 |
|---|---|---|---|---|
| **00** | [**QEMU 靶机与远程工作流**](labs/00-qemu-lab/) | `Host + QEMU` | 双层架构、9P 共享目录、多终端协同、快照重置、`gdbserver` 远程调试与 ARM64 交叉编译初探 | ✅ 已完成（5 个实验） |
| **01** | [**构建系统（Makefile 与 CMake）**](labs/01-build-systems/) | `Host 容器` | Makefile 自动依赖/目录分离/交叉编译/多模块，以及现代 CMake Target/生成器表达式/安装导出/Presets | ✅ 已完成（10 个实验） |
| **02** | [**ELF、符号与动态链接**](labs/02-elf-and-linking/) | `Host 容器` | ELF 结构、符号表、静态/动态库、RPATH 与动态加载器、`strip`/`addr2line` 现场还原 | ✅ 已完成（6/6） |
| **03** | [**GDB 源码级与远程调试**](labs/03-gdb/) | `Host + QEMU` | 断点、栈帧、观察点、多线程与死锁、Core Dump 分析与跨机远程调试 | ✅ 已完成（8/8） |
| **04** | [**内存故障与并发安全（Sanitizers + Valgrind）**](labs/04-memory/) | `Host 容器` | ASan/LSan/UBSan、Valgrind Memcheck/Massif/DHAT/Helgrind 与 GDB 联动排障 | 🔄 编写中（01 ~ 02 已完成） |
| **05** | [**用户态边界追踪（strace + ltrace）**](labs/05-syscalls/) | `Host / QEMU` | 系统调用与库调用追踪：定位阻塞、权限失败、路径异常与动态库行为 | 🚧 规划中 |
| **06** | [**Linux 现场与网络排障**](labs/06-linux-net/) | `QEMU x86_64` | `/proc`、进程与文件描述符排查、`ss`、`tcpdump` 与 `tc netem` 丢包延迟模拟 | 🚧 规划中 |
| **07** | [**perf 性能剖析与火焰图**](labs/07-perf/) | `QEMU x86_64` | CPU 热点采样、调用栈还原、火焰图解读与调度/IO/网络 Tracepoint 分析 | 🚧 规划中 |
| **08** | [**ftrace 与 eBPF (bpftrace)**](labs/08-ftrace-ebpf/) | `QEMU x86_64` | 内核函数执行流追踪、微秒级延迟剖析与基于 BTF 的动态 eBPF 观测 | 🚧 规划中 |
| **09** | [**Perfetto 全栈追踪与 SQL 分析**](labs/09-perfetto/) | `QEMU + 浏览器` | 内核调度、ftrace 与应用埋点时间线对齐，以及 SQL 根因关联分析 | 🚧 规划中 |
| **10** | [**设备树（DTS / DTB / Overlay）**](labs/10-devicetree/) | `QEMU arm64` | 硬件描述机制、反编译与修改 DTB、设备树插件（Overlay）与驱动匹配实战 | 🚧 规划中 |

---

## 五、常见问题

**Q1：宿主机没有 `/dev/kvm`（如 macOS 或未开启虚拟化）能否运行？**
可以。启动脚本与 `lab-vm` 会自动检测 `/dev/kvm`，不可用时回退至 QEMU TCG 软件模拟模式。命令与功能一致，仅在开启全量内核追踪时速度较慢。

**Q2：在 Windows WSL2 嵌套虚拟化下，`perf stat -e cycles` 提示 `<not supported>`？**
Windows 下的调用链为 `Hyper-V → WSL2 → QEMU/KVM`，Hyper-V 默认不透传底层物理 CPU 的硬件性能计数器（PMU）。项目中的 CPU 采样（`cpu-clock`/`task-clock`）、火焰图与内核 Tracepoint 均基于软件时钟和内核探针，可在嵌套虚拟化环境下正常复现。

**Q3：靶机内系统配置或网络规则改坏了怎么办？**
在容器内执行 `lab-vm reset && lab-vm up` 即可重建干净差分盘，共享目录 `/mnt/lab` 中的项目文件不受影响。

**Q4：宿主机 `2228` 端口已被占用怎么办？**
启动前通过环境变量指定其他端口：
```bash
SYSLAB_SSH_PORT=2233 ./scripts/syslab.sh up
```

---

## 六、目录结构

```text
linux-sys-lab/
├── env/
│   ├── docker/
│   │   ├── Dockerfile          # 3 阶段一体镜像（宿主机工具 + Debian 6.1 靶机）
│   │   └── entrypoint.sh       # 容器入口（初始化靶机卷 + 启动 sshd）
│   └── qemu/
│       └── scripts/
│           └── lab-vm          # QEMU 靶机管理 CLI
├── scripts/
│   ├── syslab.sh               # Linux / macOS / WSL2 启动脚本
│   └── syslab.ps1              # Windows PowerShell 启动脚本
├── labs/                       # V2 编号实验模块（00 ~ 10）
├── docs/
│   └── LAB_STANDARD.md         # V2 单实验编写规范与验收清单
├── legacy-v1/                  # V1 历史教程参考目录
├── lib/                        # 外部依赖子模块（如 FlameGraph）
├── docker-compose.yml          # 通用编排配置
├── docker-compose.kvm.yml      # KVM 设备挂载配置
└── README.md                   # 项目说明
```

编写新实验请参考 [docs/LAB_STANDARD.md](docs/LAB_STANDARD.md)。
