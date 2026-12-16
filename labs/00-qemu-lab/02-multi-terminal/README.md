# 实验 02：多终端协同 —— 一边运行，一边观测

> 🎯 **目标**：掌握同时开启多个靶机 SSH 终端的方法，学会在不中断运行中程序的前提下，从另一个终端观察其 PID、打开的文件描述符、实时系统调用并发送信号。
>
> 🖥️ **运行环境**：`[Host 容器]` 编译 + `[QEMU x86_64]` 多终端运行与观测
>
> ⏱️ **预计耗时**：约 15 分钟
>
> 📖 **前置要求**：[实验 01](../01-first-boot/)（靶机已处于运行状态）

---

## 1. 为什么需要多终端协同？

做后端或系统排障时，被排查的程序通常是一个一直在跑的服务（比如循环处理请求、监听端口或定时写日志），占住了当前终端。

此时如果用串口控制台，你只有一个交互窗口；但通过 `lab-vm ssh`，你可以在开发容器里打开 **任意多个终端** 同时连进同一台 QEMU 靶机：

```text
终端 A（被观测对象）                     终端 B（排障观测者）
┌───────────────────────────┐           ┌───────────────────────────┐
│ $ lab-vm ssh              │           │ $ lab-vm ssh              │
│ $ ./heartbeat             │           │ $ ps -ef | grep heartbeat │
│ [beat #001] alive (pid=..)│  ◄─观测─  │ $ ls -l /proc/<PID>/fd    │
│ [beat #002] alive (pid=..)│  ◄─追踪─  │ $ strace -p <PID>         │
│ >>> [SIGUSR1 received]    │  ◄─发信号─ │ $ kill -USR1 <PID>        │
└───────────────────────────┘           └───────────────────────────┘
```

后续的 `network`（一边发包一边 `tcpdump`）、`perf` / `ftrace` / `bpftrace`（一边压测一边采样）都会反复用到这个模式。

---

## 2. 编译示例程序

[heartbeat.c](heartbeat.c) 是一个每秒跳动一次的常驻进程：

- 启动时打印自己的 `PID`，并把心跳持续写入 `/tmp/heartbeat.log`；
- 收到 `SIGUSR1` 信号时，打印当前累计跳动次数；
- 收到 `SIGTERM` 或 `Ctrl+C` 时，关闭文件并优雅退出。

在 **开发容器（Host）** 中编译：

```bash
cd labs/00-qemu-lab/02-multi-terminal
make
```

---

## 3. 双终端实战操作

在 VS Code 中打开 **两个开发容器终端**（下文称 **终端 A** 和 **终端 B**），或使用 `tmux` 分屏。

### 第一步（终端 A）：在靶机中启动 `heartbeat`

```bash
lab-vm ssh
cd /mnt/lab/labs/00-qemu-lab/02-multi-terminal
./heartbeat
```

你会看到它持续输出（记下打印出的 `pid`，下面假设是 `306`）：

```text
heartbeat started: pid=306, log=/tmp/heartbeat.log
Send SIGUSR1 to print stats, SIGTERM or Ctrl+C to stop.
[beat #001] alive (pid=306)
[beat #002] alive (pid=306)
[beat #003] alive (pid=306)
```

保持终端 A 不要关闭，切换到 **终端 B**。

### 第二步（终端 B）：从外部观察进程与文件描述符

在 **终端 B** 登录同一台靶机：

```bash
lab-vm ssh
```

1. **查进程状态**（将 `306` 替换为你终端 A 看到的实际 PID，或直接用 `pgrep heartbeat`）：

```bash
PID=$(pgrep -n heartbeat)
ps -o pid,ppid,stat,comm -p "$PID"
```

输出类似：

```text
    PID    PPID STAT COMMAND
    306     305 S    heartbeat
```

`STAT` 列为 `S`（Interruptible Sleep），表示进程大部分时间都在 `sleep(1)` 里休眠等待。

2. **看这个进程打开了哪些文件**：

```bash
ls -l /proc/$PID/fd
```

输出类似：

```text
total 0
lrwx------ 1 root root 64 Dec 15 16:11 0 -> /dev/pts/0
lrwx------ 1 root root 64 Dec 15 16:11 1 -> /dev/pts/0
lrwx------ 1 root root 64 Dec 15 16:11 2 -> /dev/pts/0
l-wx------ 1 root root 64 Dec 15 16:11 3 -> /tmp/heartbeat.log
```

无需看源码，光看 `/proc/$PID/fd` 就知道：文件描述符 `3` 是写向 `/tmp/heartbeat.log` 的日志文件。

### 第三步（终端 B）：实时挂载 `strace` 观察系统调用

```bash
strace -p "$PID"
```

观察 2~3 秒后按 `Ctrl+C` 脱离（不会杀死 `heartbeat`），你会看到类似输出：

```text
strace: Process 306 attached
restart_syscall(<... resuming interrupted read ...>) = 0
getpid()                                = 306
write(3, "beat=3 pid=306\n", 15)        = 15
getpid()                                = 306
write(1, "[beat #003] alive (pid=306)\n", 28) = 28
clock_nanosleep(CLOCK_REALTIME, 0, {tv_sec=1, tv_nsec=0}, ...
```

对照刚才查到的文件描述符表，每一行都一目了然：

- `write(3, "beat=3 pid=306\n", 15)` —— 往 `fd=3`（`/tmp/heartbeat.log`）写日志；
- `write(1, "[beat #003] alive ...", 28)` —— 往 `fd=1`（标准输出）打印终端心跳；
- `clock_nanosleep(..., {tv_sec=1, tv_nsec=0})` —— 休眠 1 秒。

### 第四步（终端 B）：发送信号控制进程

给 `heartbeat` 发送 `SIGUSR1`：

```bash
kill -USR1 "$PID"
```

立刻看 **终端 A**，会出现一条实时响应：

```text
[beat #004] alive (pid=306)
>>> [SIGUSR1 received] total beats so far: 4 <<<
```

再回到 **终端 B**，发送 `SIGTERM` 让它优雅退出，并检查日志文件：

```bash
kill -TERM "$PID"
cat /tmp/heartbeat.log
```

**终端 A** 会打印：

```text
heartbeat exiting cleanly after 5 beats.
```

**终端 B** 看到日志已完整落盘：

```text
beat=1 pid=306
beat=2 pid=306
beat=3 pid=306
beat=4 pid=306
beat=5 pid=306
```

---

## 4. 📝 本节命令小结

| 命令                                      | 作用                                                        |
| ----------------------------------------- | ----------------------------------------------------------- |
| `pgrep -n heartbeat`                    | 按进程名快速找到最新启动的 PID                              |
| `ps -o pid,ppid,stat,comm -p $PID`      | 查看指定进程的父进程与运行状态                              |
| `ls -l /proc/$PID/fd`                   | 查看进程当前打开的所有文件/Socket                           |
| `strace -p $PID`                        | 动态挂载运行中进程，实时查看系统调用（`Ctrl+C` 安全脱离） |
| `kill -USR1 $PID` / `kill -TERM $PID` | 向进程发送自定义信号或优雅退出信号                          |

---

## 5. 🧪 动手试试看

1. 在终端 B 挂着 `strace -p $PID` 的同时，再开第三个终端 C 执行 `kill -USR1 $PID`，观察 `strace` 输出里信号是如何被递送并打断 `clock_nanosleep` 的。
2. 试试用 `tail -f /tmp/heartbeat.log` 实时追踪终端 A 的日志写入。
3. 如果给 `heartbeat` 发送 `kill -9 $PID`（`SIGKILL`），终端 A 还会打印 `heartbeat exiting cleanly` 吗？思考 `SIGTERM` 和 `SIGKILL` 的区别。

---

## 6. 🚧 常见错误

| 现象                                | 原因                                                                          | 解决方法                                     |
| ----------------------------------- | ----------------------------------------------------------------------------- | -------------------------------------------- |
| `pgrep heartbeat` 返回空          | 终端 A 的程序还没跑起来，或终端 B 忘了执行 `lab-vm ssh`（留在了 Host 容器） | 检查终端 B 提示符确认已登录靶机              |
| `strace: Operation not permitted` | 在未加 `SYS_PTRACE` 权限的旧容器里直接运行                                  | 确认已通过 `lab-vm ssh` 进入 QEMU 靶机执行 |

---

## 下一步

学会多终端观测后，接下来进入 [实验 03：快照与重置](../03-snapshot-reset/)——了解为什么在靶机里可以放心做破坏性系统实验，以及如何 1 秒还原靶机。
