# Linux SysLab

> 一套面向 C/C++ 与 Linux 工程师的**系统底层、调试、排障与内核追踪**实战实验室。
>
> **不背命令，不啃干瘪手册** —— 每个实验都从一个“跑起来就出问题”的真实场景出发，带你用 **复现现象 → 收集证据 → 定位根因 → 修复验证** 的工程闭环，从零入门到看懂系统底层。

> 🚧 **V2 重构说明**：本项目正在从早期的 `debug-learning-lab` 全面升级重构为 **Linux SysLab (V2)**（当前位于 `v2` 分支），采用**一站式 Docker + QEMU 靶机**架构，所有实验将按“说人话、有实测输出、有原理图解”的标准全新重写。旧版全部内容已归档在 `archive/v1` 分支、`v1-legacy` 标签以及当前目录的 [`legacy-v1/`](legacy-v1/) 文件夹中供对照参考，随着新模块逐一重写完毕将逐步移除。

---

## 一、这个实验室是怎么跑起来的？（10 秒看懂架构）

很多底层工具（`ftrace`、`eBPF/bpftrace`、`perf`、`Perfetto`、网络故障模拟、设备树）在普通 Docker 容器或 Windows/macOS 本机上**根本跑不通，或者一折腾就把宿主机内核搞炸**。

所以 **Linux SysLab** 把环境清晰地拆成两层，但全部装进**同一个容器**里，让你只开一个入口就能学完从用户态到内核态的全部内容：

```text
┌────────────────────────────────────────────────────────────────────┐
│  你的电脑（Windows / Linux / macOS）                                │
│  只用你最顺手的 VS Code + 浏览器（看 Perfetto UI / 火焰图 SVG）       │
└───────────────────────────────┬────────────────────────────────────┘
                                │ 一条命令启动，无需本机装任何 Linux 工具
                                ▼
┌────────────────────────────────────────────────────────────────────┐
│  统一开发容器：linux-sys-lab（Host 开发机 + 托管 QEMU）              │
│                                                                    │
│  ┌──────────────────────────┐    SSH / GDB    ┌─────────────────┐  │
│  │  Host 工具链 & 用户态实验  │ ◄─────────────► │ QEMU 靶机从机    │  │
│  │  • gcc / cmake / dtc     │                 │ • 独立 Linux 内核│  │
│  │  • aarch64 交叉编译       │                 │ • ftrace / eBPF │  │
│  │  • gdb / asan / valgrind │                 │ • perf/Perfetto │  │
│  │  • strace / ltrace       │                 │ • tcpdump / tc  │  │
│  │  • lab-vm 靶机管家        │                 │ • arm64 设备树  │  │
│  └────────────┬─────────────┘                 └────────┬────────┘  │
│               │          9P 实时共享目录                │           │
│               └────► /workspace/linux-sys-lab ◄────────┘           │
│                      （容器内）  ⇄  （靶机 /mnt/lab）                │
└────────────────────────────────────────────────────────────────────┘
```

**三个让你用得极爽的设计：**
1. **绝不在串口里写代码**：代码在容器（或宿主机 VS Code）里写、在容器里编译，通过 **9P 共享目录**实时同步到靶机 `/mnt/lab`；靶机里直接运行、抓包、追踪，生成的 `.perfetto-trace` / `.pcap` / 火焰图直接落盘回宿主机打开。
2. **一个 Dockerfile 全自动打包**：采用 3 阶段构建，**自动内置 Debian 官方 6.1 内核（原生带 BTF/eBPF、ftrace、perf、9P）与完整靶机系统**，不需要你手动编译内核，也不需要到处找镜像。
3. **随便折腾，1 秒还原**：靶机磁盘基于只读母盘做 `qcow2` 差分快照。哪怕做排障实验把系统、网络、防火墙全玩炸了，敲一条 `lab-vm reset`，**1 秒满血复活**。

---

## 二、3 分钟一键部署

### 前置要求
你电脑上只需要装好 **Docker**（Windows 推荐使用 Docker Desktop + WSL2；Linux / macOS 装好 Docker 与 Compose 即可）。

### 第 1 步：克隆仓库并一键启动

**Linux / macOS / WSL2：**
```bash
git clone https://github.com/STMETO/linux-sys-lab.git
cd linux-sys-lab

# 一键构建并启动（会自动探测 /dev/kvm：有则开启 KVM 硬件加速，无则自动兼容模式）
./scripts/syslab.sh up

# 进入开发容器
./scripts/syslab.sh enter
```

**Windows (PowerShell)：**
```powershell
git clone https://github.com/STMETO/linux-sys-lab.git
cd linux-sys-lab

# 一键构建并启动（自动探测 WSL2 的 /dev/kvm）
.\scripts\syslab.ps1 up

# 进入开发容器
.\scripts\syslab.ps1 enter
```

> 💡 **网络与镜像源提示**：
> - 默认使用国内北外 HTTPS 镜像源（`APT_MIRROR=cn`），首次构建约需 3~5 分钟（会一并打包好宿主机工具和 QEMU 靶机母盘）；
> - 如果你在海外环境，构建前加环境变量 `APT_MIRROR=global` 即可切回官方源：
>   ```bash
>   APT_MIRROR=global ./scripts/syslab.sh up
>   ```
> - 如果想用 **VS Code Remote-SSH** 连进容器写代码：容器已自动启动 SSH 服务，端口映射为 `127.0.0.1:2228`，用户 `root`，默认密码 `syslab`（可在 `docker-compose.yml` 中通过 `SYSLAB_SSH_PORT` 修改端口）。

### 第 2 步：在容器里拉起 QEMU 靶机

进入容器终端后，敲两条命令就能登录进独立的 Linux 靶机：

```bash
# 1. 启动后台 QEMU 靶机（KVM 模式下约 5 秒就绪）
lab-vm up

# 2. 免密 SSH 进入靶机（自动切到共享目录 /mnt/lab，支持同时开多个终端！）
lab-vm ssh
```

看到 `root@syslab-x86:/mnt/lab#` 提示符，就说明整套环境已经 100% 就绪！

### 验证一次 Host ↔ 靶机 协同闭环
```bash
# 在容器里确认当前目录，并一键检查靶机内核与核心追踪工具
lab-vm exec "uname -r && ls -lh /sys/kernel/btf/vmlinux && bpftrace --version && perf --version"
```

---

## 三、`lab-vm` 靶机日常命令速查

在开发容器内任意路径均可直接运行 `lab-vm`：

| 命令 | 作用 | 什么时候用 |
|---|---|---|
| `lab-vm up` | 后台启动 `x86_64` 靶机（自动 KVM/TCG） | 开始底层实验前 |
| `lab-vm ssh` | 免密登录靶机交互终端（可多开） | 终端 A 跑压测，终端 B 跑 `ftrace`/`bpftrace`/`tcpdump` |
| `lab-vm exec "<命令>"` | 在容器里直接向靶机发一条命令 | 自动化脚本、快速验证 |
| `lab-vm status` | 查看靶机状态、SSH/GDB 端口、差分盘大小 | 确认靶机是否在线 |
| `lab-vm log` | 查看靶机串口启动日志 | 排查内核启动或 panic 信息 |
| `lab-vm reset` | **1 秒重置靶机磁盘回干净出厂态** | 改坏网络/系统配置、想重新开始时 |
| `lab-vm down` | 优雅关闭靶机 | 做完实验释放内存 |
| `lab-vm dump-arm64-dtb` | 导出并反编译 QEMU ARM64 `virt` 设备树 | 设备树（DTS/DTB）专题实验 |

**端口与目录映射一览（容器内部）：**
- 共享目录：容器 `/workspace/linux-sys-lab` ⇄ 靶机 `/mnt/lab`
- 靶机 SSH：`127.0.0.1:2222` → 靶机 `22`（已内置免密密钥；串口默认自动登录，密码 `lab`）
- 靶机 GDB：`127.0.0.1:1234` → 靶机 `1234`（用于 `gdbserver` 远程调试）

---

## 四、V2 学习路线与课程规划

V2 版本遵循**“减量提质、故障驱动”**原则：每个模块精炼为 **5~8 个递进式精品实验**，先学会动手用环境，再从用户态一路打通到内核与硬件抽象层：

| 阶段 | 模块 | 运行环境 | 你将掌握的核心能力 | V2 状态 |
|---|---|---|---|---|
| **00** | [**QEMU 靶机与远程工作流**](labs/00-qemu-lab/) | `Host + QEMU` | 理解宿主机/靶机分离架构、9P 共享、快照回滚与 `gdbserver` 远程调试 | 🚧 规划中 |
| **01** | [**构建系统与 ELF 二进制**](labs/01-build-elf/) | `Host 容器` | Makefile/CMake 实战、编译链接过程、符号表、`readelf`/`objdump`/动态加载排障 | 🚧 规划中 |
| **02** | [**GDB 源码级与远程调试**](labs/02-gdb/) | `Host + QEMU` | 断点、栈帧、观察点、多线程/死锁、Core Dump 分析与跨机远程调试 | 🚧 规划中 |
| **03** | [**内存故障专题（ASan + Valgrind）**](labs/03-memory/) | `Host 容器` | 越界、UAF、野指针、内存泄漏与未初始化读取的快速定位与原理对比 | 🚧 规划中 |
| **04** | [**用户态边界追踪（strace + ltrace）**](labs/04-syscalls/) | `Host / QEMU` | 不看源码定位卡死、权限失败、配置文件读错、动态库行为异常 | 🚧 规划中 |
| **05** | [**Linux 现场与网络排障**](labs/05-linux-net/) | `QEMU x86_64` | `/proc`、进程/FD/资源现场收集、`ss`、`tcpdump`、`tc netem` 真实丢包延迟排障 | 🚧 规划中 |
| **06** | [**perf 性能剖析与火焰图**](labs/06-perf/) | `QEMU x86_64` | CPU 热点定位、调用栈采样、火焰图解读与调度/IO/网络 Tracepoint 追踪 | 🚧 规划中 |
| **07** | [**ftrace 与 eBPF (bpftrace)**](labs/07-ftrace-ebpf/) | `QEMU x86_64` | 内核函数执行流追踪、微秒级延迟剖析、基于 BTF 的动态 eBPF 观测 | 🚧 规划中 |
| **08** | [**Perfetto 全栈追踪与 SQL 分析**](labs/08-perfetto/) | `QEMU + 浏览器` | 把内核调度、ftrace 与应用埋点放进同一条时间线，用 SQL 精确定位根因 | 🚧 规划中 |
| **09** | [**设备树（DTS/DTB/Overlay）**](labs/09-devicetree/) | `QEMU arm64` | 理解硬件描述机制、反编译与修改 DTB、设备树插件（Overlay）与驱动匹配 | 🚧 规划中 |

---

## 五、常见问题（FAQ）

**Q1：我的电脑（例如 macOS 或未开启虚拟化的机器）没有 `/dev/kvm` 还能用吗？**
可以。`scripts/syslab.sh` 和 `lab-vm` 会自动检测 `/dev/kvm`；如果没有，QEMU 会自动切换为 TCG 软件模拟模式。除了开启全量内核函数追踪时稍慢一些外，所有实验命令完全一致。

**Q2：为什么在 Windows WSL2 里跑 QEMU 时，`perf stat -e cycles` 提示 `<not supported>`？**
因为 Windows 下的路径是 `Hyper-V → WSL2 → QEMU/KVM`（嵌套虚拟化），Hyper-V 默认不透传底层物理 CPU 的硬件性能计数器（PMU）。**这不影响绝大多数实战**：本实验室的 CPU 采样（`cpu-clock`/`task-clock`）、火焰图和全部内核 Tracepoint 事件均基于软件时钟与内核探针，在任何虚拟化环境下都 100% 可复现。

**Q3：实验把靶机里的网络配置或系统文件搞坏了怎么办？**
在开发容器里运行 `lab-vm reset && lab-vm up`，靶机会丢弃差分盘，瞬间回到干净的初始系统；而你写在 `/mnt/lab`（即共享目录）里的代码和笔记**完全不受影响**。

**Q4：宿主机 `2228` 端口已经被占用了怎么办？**
启动前通过环境变量换一个端口即可，例如：
```bash
SYSLAB_SSH_PORT=2233 ./scripts/syslab.sh up
```

---

## 六、仓库目录结构

```text
linux-sys-lab/
├── env/
│   ├── docker/
│   │   ├── Dockerfile          # 3 阶段一体镜像（自动打包宿主机工具 + Debian 6.1 靶机）
│   │   └── entrypoint.sh       # 容器启动脚本（自动初始化靶机卷 + 拉起 sshd）
│   └── qemu/
│       └── scripts/
│           └── lab-vm          # QEMU 靶机一键管理 CLI
├── scripts/
│   ├── syslab.sh               # Linux / macOS / WSL2 一键启动入口
│   └── syslab.ps1              # Windows PowerShell 一键启动入口
├── labs/                       # V2 全新重构的编号实验模块（00 ~ 09）
├── docs/
│   └── LAB_STANDARD.md         # V2 单实验编写规范与验收清单
├── legacy-v1/                  # V1 历史教程参考区（重构完成后逐步清理）
├── lib/                        # 辅助工具子模块（如 FlameGraph）
├── docker-compose.yml          # 通用跨平台编排配置
├── docker-compose.kvm.yml      # KVM 硬件加速叠加配置（脚本自动按需启用）
└── README.md                   # 本说明文档
```

> 📖 参与编写或查阅 V2 质量标准，请查看 [docs/LAB_STANDARD.md](docs/LAB_STANDARD.md)。
