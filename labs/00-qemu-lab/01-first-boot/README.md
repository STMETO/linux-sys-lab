# 实验 01：启动靶机与 9P 共享目录

> 🎯 **目标**：学会启动和登录 QEMU 靶机，并通过同一个程序在宿主机容器与靶机中的运行对比，理解 9P 共享目录的工作机制。
>
> 🖥️ **运行环境**：`[Host 容器]` + `[QEMU x86_64]`
>
> ⏱️ **预计耗时**：约 15 分钟
>
> 📖 **前置要求**：已启动开发容器（参考项目根目录 `README.md`）

---

## 1. 先启动靶机

在开发容器（Host）终端里执行：

```bash
lab-vm up
```

输出类似：

```text
[lab-vm] Starting x86_64 target (KVM (hardware accelerated), mem=1024M, smp=2)...
[lab-vm] Ready in 4s! (PID 325, SSH :2222, GDB :1234)
[lab-vm] Shared folder: /workspace/linux-sys-lab <-> /mnt/lab
[lab-vm] Run 'lab-vm ssh' to enter target shell.
```

> 注：如果宿主机未开启 KVM，第一行会显示 `TCG (software emulation)`，启动耗时约 15~30 秒，后续命令完全相同。
> 如果你在当前容器内工作目录位于 `/home/debug-learning-lab`，`Shared folder` 会对应显示为 `/home/debug-learning-lab <-> /mnt/lab`。

用 `lab-vm status` 查看靶机状态：

```bash
lab-vm status
```

输出：

```text
Status : RUNNING (PID 325)
SSH    : yes (127.0.0.1:2222)
GDB    : 127.0.0.1:1234
Shared : /workspace/linux-sys-lab <-> /mnt/lab
Overlay: 50M (backed by base.qcow2)
```

这四行信息分别告诉你：

- 靶机进程在后台运行中，且 SSH 已就绪；
- 容器本地端口 `2222` 转发到靶机 SSH（`22`），`1234` 转发到靶机调试端口；
- 容器里的项目目录已通过 9P 协议挂载到靶机的 `/mnt/lab`。

---

## 2. 编译并在两端运行同一个程序

[env_probe.c](env_probe.c) 会打印当前环境的主机名、内核版本、CPU 架构、进程 PID 与当前路径，并把一行记录追加写入同目录下的 `run_log.txt`。

### 第一步：在开发容器（Host）编译并运行

在 **开发容器** 终端执行：

```bash
cd labs/00-qemu-lab/01-first-boot
make
./env_probe
```

输出类似：

```text
=== Environment Probe ===
Hostname : debug-learning-lab
Kernel   : Linux 6.6.87.2-microsoft-standard-WSL2
Arch     : x86_64
PID      : 28665
CWD      : /home/debug-learning-lab/labs/00-qemu-lab/01-first-boot
Log      : appended to run_log.txt
```

### 第二步：登录靶机，直接运行同一个二进制

继续在开发容器终端里登录靶机：

```bash
lab-vm ssh
```

登录成功后，终端提示符会变成靶机的主机名（例如 `root@syslab-x86:/mnt/lab#` 或 `root@lab-target-x86:/mnt/lab#`），且默认位于 `/mnt/lab`。

在 **靶机** 终端中直接运行刚才在容器里编好的 `env_probe`（无需重新编译，也无需 `scp`）：

```bash
cd /mnt/lab/labs/00-qemu-lab/01-first-boot
./env_probe
```

输出类似：

```text
=== Environment Probe ===
Hostname : lab-target-x86
Kernel   : Linux 6.6.87.2-microsoft-standard-WSL2+
Arch     : x86_64
PID      : 298
CWD      : /mnt/lab/labs/00-qemu-lab/01-first-boot
Log      : appended to run_log.txt
```

### 第三步：退出靶机，在容器里检查日志

在靶机里输入 `exit`（或按 `Ctrl+D`）回到开发容器，查看 `run_log.txt`：

```bash
cat run_log.txt
```

输出：

```text
[debug-learning-lab] kernel=6.6.87.2-microsoft-standard-WSL2 pid=28665 cwd=/home/debug-learning-lab/labs/00-qemu-lab/01-first-boot
[lab-target-x86] kernel=6.6.87.2-microsoft-standard-WSL2+ pid=298 cwd=/mnt/lab/labs/00-qemu-lab/01-first-boot
```

---

## 3. 刚刚发生了什么？

对比这两行输出，能清楚看到“两台机器共享同一份文件”的边界：

```text
开发容器 (Host)                               QEMU 靶机 (Target)
┌──────────────────────────────┐             ┌──────────────────────────────┐
│ Hostname : debug-learning-lab│             │ Hostname : lab-target-x86    │
│ PID 空间 : 容器独立 PID       │             │ PID 空间 : 完整 Linux 虚拟机  │
│ 路径     : .../01-first-boot │             │ 路径     : /mnt/lab/...      │
└──────────────┬───────────────┘             └──────────────┬───────────────┘
               │                                            │
               └──────────► 同一份物理目录（9P 协议）◄────────┘
                                  run_log.txt
```

1. **进程与内核完全隔离**：靶机里运行 `env_probe` 时，它由靶机自己的 Linux 内核调度，拥有独立的 `/proc`、`/sys`、网络栈和 PID 空间。
2. **文件通过 `virtio-9p` 实时同步**：`lab-vm up` 启动 QEMU 时传入了 `-device virtio-9p-pci`，把容器里的项目目录透传进靶机；靶机开机时根据 `/etc/fstab` 自动挂载到 `/mnt/lab`。因此：
   - 在容器里用 VS Code 改代码、执行 `make`，靶机 `/mnt/lab` 立刻看到最新二进制；
   - 在靶机里用 `tcpdump` / `perf` / `Perfetto` 采集到的文件只要保存到 `/mnt/lab/...`，容器和宿主机立刻就能读取。

---

## 4. 不进交互终端：用 `lab-vm exec` 快速执行单条命令

如果只是想在靶机里跑一条命令看输出，不必每次都 `lab-vm ssh` 再 `exit`：

```bash
lab-vm exec "cd /mnt/lab/labs/00-qemu-lab/01-first-boot && ./env_probe"
```

命令会在靶机执行完毕后自动把结果打印回当前容器终端。

---

## 5. 📝 本节命令小结

| 命令                     | 执行位置  | 作用                                    |
| ------------------------ | --------- | --------------------------------------- |
| `lab-vm up`            | Host 容器 | 后台启动 `x86_64` 靶机并等待 SSH 就绪 |
| `lab-vm status`        | Host 容器 | 查看靶机状态、端口映射和共享目录路径    |
| `lab-vm ssh`           | Host 容器 | 免密进入靶机交互式终端                  |
| `lab-vm exec "<命令>"` | Host 容器 | 在靶机执行单条命令并返回结果            |
| `exit`                 | QEMU 靶机 | 退出 SSH 会话（不会关闭靶机）           |

---

## 6. 🧪 动手试试看

1. 在靶机里执行 `mount | grep 9p`，观察 `/mnt/lab` 的挂载参数。
2. 在开发容器里运行 `echo "hello" > test_sync.txt`，立刻用 `lab-vm exec "cat /mnt/lab/labs/00-qemu-lab/01-first-boot/test_sync.txt"` 验证同步，然后删掉 `test_sync.txt`。
3. 对比开发容器与靶机里 `ls /sys/kernel/tracing` 的输出，看看为什么后续的 `ftrace` 实验必须在靶机里做。

---

## 7. 🚧 常见错误

| 现象                                          | 原因                                     | 解决方法                                             |
| --------------------------------------------- | ---------------------------------------- | ---------------------------------------------------- |
| `lab-vm ssh` 提示 `Target is not running` | 靶机尚未启动                             | 先在容器内执行 `lab-vm up`                         |
| 在靶机里找不到刚编好的程序                    | 没进 `/mnt/lab` 目录，停在了 `/root` | 执行 `cd /mnt/lab/labs/00-qemu-lab/01-first-boot`  |
| `lab-vm up` 长时间卡在等待 SSH              | 可能是首次启动慢或内核启动异常           | 新开容器终端执行 `lab-vm log` 查看靶机串口启动日志 |

---

## 下一步

现在你已经能在宿主机和靶机之间自如切换。下一节进入 [实验 02：多终端协同](../02-multi-terminal/)——学习在靶机里同时打开多个终端，一边运行目标程序，一边实时观测它的进程状态与系统调用。
