# 实验 05：信号拦截、Core Dump 事后分析与 `gcore` 活体转储

> **目标**：掌握 GDB 对 Linux 信号的控制（`info signals`、`handle`）与事件捕获点（`catch`）；理解为什么宿主机容器默认不落盘 `core` 文件，在 `lab-vm` 靶机上配置 `ulimit -c` 与 `/proc/sys/kernel/core_pattern` 生成真实 Core Dump；联动 [模块 02 实验 06](../../02-elf-and-linking/06-debuginfo-strip-and-addr2line/) 的 `strip` / `.debug` 发布流程在 Host 端离线还原崩溃现场；掌握 `gcore` 在不杀死进程的前提下抓取运行中服务的内存快照。
>
> **预计耗时**：45 ~ 60 分钟
>
> **运行环境**：`Host 开发容器 + lab-vm QEMU 靶机`
>
> **前置实验**：[实验 04：条件断点、自动化断点命令与硬件观察点](../04-conditional-breaks-and-watchpoints/)、[模块 00：QEMU 靶机快速上手](../../00-qemu-lab/01-vm-lifecycle-and-9p/)

---

## 一、小背景与实验代码速览

### 1.1 真实线上崩溃的三个痛点

前四节我们都是在开发机上挂着 GDB 一步步复现问题。但程序真正部署到服务器或嵌入式开发板后，常会遇到三种截然不同的排障场景：

1. **正常业务信号频繁打断调试**：很多服务会用 `SIGUSR1` 通知配置热重载、用 `SIGPIPE` 或定时信号做心跳。一挂上 GDB，程序每次收到 `SIGUSR1` 就停下来，根本没法专心调业务；
2. **线上偶发段错误（`SIGSEGV`），开发机复现不出来**：现场设备没装 GDB，程序还是 `strip` 过的精简发布版，只留下一份崩溃时内核吐出来的 **Core Dump（核心转储）** 文件，怎么靠它离线定位到具体代码行和变量值？
3. **服务卡死或状态异常，但不能重启**：不能杀进程，也不能长时间挂着 GDB 阻塞线上请求，怎么给正在跑的进程拍一张“内存照片”带回本地慢慢查？

本实验的跨环境协作流程如下：

```mermaid
flowchart LR
    subgraph HOST["Host 开发容器（/home/debug-learning-lab）"]
        SRC["crash_lab.c"] -->|"make"| FULL["crash_lab（完整开发版）"]
        FULL -->|"objcopy 提取"| DBG["crash_lab.debug（归档调试文件）"]
        FULL -->|"strip 剥离"| REL["crash_release（精简发布版）"]
        GDB["Host GDB 离线分析"]
    end

    subgraph VM["lab-vm 靶机（/mnt/lab，独立内核）"]
        RUN["运行 crash_release 触发 SIGSEGV"] -->|"ulimit -c + core_pattern"| CORE["生成 core.crash_release"]
    end

    REL -->|"9P 共享目录"| RUN
    CORE -->|"拷回共享目录"| GDB
    DBG -->|"symbol-file 加载符号"| GDB

    style FULL fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style DBG fill:#dcfce7,stroke:#16a34a,color:#14532d
    style REL fill:#fef3c7,stroke:#d97706,color:#78350f
    style RUN fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style CORE fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style GDB fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

### 1.2 编译产物与实验代码速览

先在 Host 开发容器中编译：

```bash
cd /home/debug-learning-lab/labs/03-gdb/05-signals-and-core-dump
make
ls -lh crash_lab crash_lab.debug crash_release
```

[Makefile](Makefile) 一次生成了 3 个文件，对应真实工程的发布归档流程：

| 文件 | 生成方式 | 作用 |
|---|---|---|
| `crash_lab`（约 20K） | `gcc -g -O0` | 带完整符号表与 DWARF 调试信息的开发版 |
| `crash_lab.debug`（约 9K） | `objcopy --only-keep-debug` | 单独提取出来的调试符号文件（留在开发机归档） |
| `crash_release`（约 15K） | `strip --strip-all` | 剥离全部符号与调试信息的生产发布版（部署到靶机运行） |

再快速浏览 [crash_lab.c](crash_lab.c) 的核心结构与关键行号，它通过命令行参数支持三种模式（`sig` / `crash` / `alive`）：

```c
// ① 全局状态变量
 7  static volatile sig_atomic_t g_reload_cnt = 0;  // 记录收到 SIGUSR1 次数
10  static int g_processed_pkts = 0;                // 记录成功处理的数据包数

// ② SIGUSR1 信号处理函数（正常业务逻辑，绝不该导致崩溃）
13  static void on_sigusr1(int signo) {
16      g_reload_cnt++;
18      const char msg[] = "[signal] caught SIGUSR1 -> reload config\n";
19      write(STDOUT_FILENO, msg, sizeof(msg) - 1); // 信号处理函数里用异步安全的 write()
21  }

// ③ 三层数据处理调用链（最内层第 26 行会在 out_slot == NULL 时段错误）
24  static void write_metric(int *out_slot, int value) {
26      *out_slot = value;                          // 帧 #0：空指针写入触发 SIGSEGV
27  }
30  static void parse_sensor(int sensor_id, int raw, int *out_slot) {
32      int scaled = raw * 2;
34      write_metric(out_slot, scaled);             // 帧 #1
35  }
38  static void dispatch_packet(int packet_id, int raw, int *out_slot) {
40      parse_sensor(packet_id, raw, out_slot);     // 帧 #2
41      g_processed_pkts++;
42  }

// ④ main() 根据参数切换三种实验模式：
//    - ./crash_lab sig   （第 51 ~ 59 行）：调用两次 raise(SIGUSR1) 演示信号处理
//    - ./crash_lab alive （第 61 ~ 72 行）：每秒处理一个包循环 30 秒，供 gcore 抓活体快照
//    - ./crash_lab crash （第 75 ~ 81 行）：101、102 号包正常，第 78 行对 103 号包传入 NULL 触发崩溃
```

先在 Host 终端直接跑一遍 `sig` 模式，记住它的正常行为：

```bash
./crash_lab sig
```

```text
[sig] pid=3993768, raising SIGUSR1 twice...
[signal] caught SIGUSR1 -> reload config
[signal] caught SIGUSR1 -> reload config
[sig] done, g_reload_cnt=2
```

---

## 二、掌控 GDB 的信号处理：`info signals`、`handle` 与 `catch`

在 Linux 下，程序一旦被 GDB 调试，**发给被调试进程的所有信号都会先由内核通知 GDB**，再由 GDB 按内置策略决定三件事：**停不停（Stop）**、**打不打印提示（Print）**、**转不转交给程序自己处理（Pass）**。

```mermaid
flowchart LR
    SIG["进程收到信号（如 SIGUSR1 / SIGSEGV）"] --> GDB["内核暂停进程并交由 GDB 决策"]
    GDB --> S{"Stop = Yes ?"}
    S -->|Yes| PAUSE["停在 (gdb) 等待人工操作"]
    S -->|No| PASS{"Pass = Yes ?"}
    PAUSE -->|"用户输入 continue"| PASS
    PASS -->|Yes| HAND["把信号转交给程序自己的处理函数"]
    PASS -->|No| DROP["直接吞掉信号，程序感知不到"]

    style SIG fill:#fef3c7,stroke:#d97706,color:#78350f
    style GDB fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style PAUSE fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style HAND fill:#dcfce7,stroke:#16a34a,color:#14532d
    style DROP fill:#f1f5f9,stroke:#64748b,color:#334155
```

### 2.1 用 `info signals` 和 `handle` 放行正常的 `SIGUSR1`

在 Host 容器里启动 GDB，看看默认策略下运行 `run sig` 会发生什么：

```bash
gdb -q ./crash_lab
```

```text
(gdb) info signals SIGUSR1
Signal        Stop	Print	Pass to program	Description
SIGUSR1       Yes	Yes	Yes		User defined signal 1

(gdb) run sig
[sig] pid=3994172, raising SIGUSR1 twice...

Program received signal SIGUSR1, User defined signal 1.
__pthread_kill_implementation (no_tid=0, signo=10, threadid=...) at ./nptl/pthread_kill.c:44

(gdb) continue
[signal] caught SIGUSR1 -> reload config

Program received signal SIGUSR1, User defined signal 1.
__pthread_kill_implementation (no_tid=0, signo=10, threadid=...) at ./nptl/pthread_kill.c:44

(gdb) continue
[signal] caught SIGUSR1 -> reload config
[sig] done, g_reload_cnt=2
[Inferior 1 (process 3994172) exited normally]
```

读懂这几段输出：
- `info signals SIGUSR1` 给出四个属性：`Stop=Yes`（收到就暂停）、`Print=Yes`（打印提示）、`Pass=Yes`（按 `continue` 后把信号交给程序自己的 `on_sigusr1`）；
- 所以每触发一次 `raise(SIGUSR1)`（glibc 底层通过 `pthread_kill` 发信号，信号编号 `signo=10`），GDB 都会把程序拦停一次，直到你敲 `continue` 后程序才执行 `on_sigusr1()` 打印 `[signal] caught SIGUSR1`。

如果服务每秒都会收到十几次业务信号，靠手动按 `continue` 根本没法调试。用 **`handle`** 修改策略，让 GDB 不停、不刷屏，直接把信号透传给程序：

```text
(gdb) handle SIGUSR1 nostop noprint pass
Signal        Stop	Print	Pass to program	Description
SIGUSR1       No	No	Yes		User defined signal 1

(gdb) run sig
[sig] pid=3994175, raising SIGUSR1 twice...
[signal] caught SIGUSR1 -> reload config
[signal] caught SIGUSR1 -> reload config
[sig] done, g_reload_cnt=2
[Inferior 1 (process 3994175) exited normally]
```

输出立刻安静清爽——两次 `SIGUSR1` 全部由 `on_sigusr1` 自动处理完毕，一气呵成。

> **小心 `nopass`（或简写 `ignore`）**：如果你把 `SIGUSR1` 设成 `nopass`，GDB 会彻底吞掉这个信号，程序里的 `on_sigusr1()` 永远不会被调用，`g_reload_cnt` 会变成 `0`。放行业务信号时一定要保留 **`pass`**。

### 2.2 捕获点（`catch`）：拦截特定信号或系统调用

除了“按代码行停”（`break`）和“按内存改写停”（`watch`），GDB 还有第三类停顿机制——**捕获点（Catchpoint）**，专门用于在发生某类系统事件时停下来，例如：
- **`catch signal SIGUSR1`**：捕获指定信号（甚至可以像断点一样配合 `commands` 或条件使用）；
- **`catch syscall write`**：程序每次发起 `write()` 系统调用时停住（在排查“到底哪段代码往终端或文件写了这行字”时非常好用）。

顺手在同一个会话里体验一下 `catch syscall write`（先确认上面已经把 `SIGUSR1` 设成了 `nostop`）：

```text
(gdb) catch syscall write
Catchpoint 1 (syscall 'write' [1])

(gdb) run sig
Catchpoint 1 (call to syscall write), 0x00007ffff7e9f817 in __GI___libc_write (fd=1, buf=0x5555555592a0, nbytes=44) at ../sysdeps/unix/sysv/linux/write.c:26

(gdb) bt 3
#0  0x00007ffff7e9f817 in __GI___libc_write (fd=1, buf=0x5555555592a0, nbytes=44) at ../sysdeps/unix/sysv/linux/write.c:26
#1  0x00007ffff7e15e0d in _IO_new_file_write (...) at ./libio/fileops.c:1182
#2  0x00007ffff7e178d1 in new_do_write (..., data=0x5555555592a0 "[sig] pid=3995483, raising SIGUSR1 twice...\n", ...)
```

读懂这几行输出：
- `Catchpoint 1 (syscall 'write' [1])`：注册了 1 号捕获点，括号里的 `[1]` 是 x86-64 下 `write` 的系统调用号；
- `Catchpoint 1 (call to syscall write)`：每次系统调用其实会触发两次（进入内核前 `call to` 一次、内核返回时 `returned from` 一次）；
- 括号里的 `fd=1, nbytes=44` 直接暴露了文件描述符（`1` 即标准输出 `stdout`）和写入字节数，敲 `bt 3` 连要打印的字符串内容都一览无余。

---

## 三、实时拦截段错误（`SIGSEGV`）并读取 `$_siginfo`

先在 Host 的 GDB 里直接运行 `crash` 模式，看看能复现时的实时现场长什么样（先 `delete` 清掉前面的捕获点）：

```text
(gdb) delete
(gdb) run crash
[parse] sensor=101 raw=25 scaled=50
[parse] sensor=102 raw=48 scaled=96
[parse] sensor=103 raw=72 scaled=144

Program received signal SIGSEGV, Segmentation fault.
0x0000555555555309 in write_metric (out_slot=0x0, value=144) at crash_lab.c:26
26	    *out_slot = value;   /* 崩溃现场：当 out_slot == NULL 时触发段错误 */

(gdb) bt
#0  0x0000555555555309 in write_metric (out_slot=0x0, value=144) at crash_lab.c:26
#1  0x000055555555535c in parse_sensor (sensor_id=103, raw=72, out_slot=0x0) at crash_lab.c:34
#2  0x0000555555555388 in dispatch_packet (packet_id=103, raw=72, out_slot=0x0) at crash_lab.c:40
#3  0x0000555555555557 in main (argc=2, argv=0x7fffffffec28) at crash_lab.c:78

(gdb) print out_slot
$1 = (int *) 0x0

(gdb) print $_siginfo.si_signo
$2 = 11

(gdb) print $_siginfo._sifields._sigfault.si_addr
$3 = (void *) 0x0

(gdb) quit
```

拆解最后两条容易被忽略、但极其有用的输出：
- **`$_siginfo`** 是 GDB 提供的内置便捷变量，保存着 Linux 内核传递给进程的完整信号详情结构体（`siginfo_t`）；
- **`si_signo = 11`**：信号编号 `11` 即 `SIGSEGV`；
- **`si_addr = (void *) 0x0`**：真正触发缺页异常的非法内存地址！看到 `0x0`（或像 `0x18` 这样极小的偏移地址），立刻就能断定是 **空指针解引用**（访问 `NULL` 或 `NULL->成员`），而不是野指针踩到了高地址。

---

## 四、在 `lab-vm` 靶机生成真实 Core Dump，并联动 `.debug` 离线破案

现实生产环境里，程序崩掉时并没有挂着 GDB，而且部署上去的是剥离了调试信息的 **`crash_release`**。这时候全靠 **Core Dump** 留住案发现场。

### 4.1 为什么这一步要去 `lab-vm` 靶机做？

先在 Host 开发容器里看一眼内核的 Core Dump 落盘规则：

```bash
cat /proc/sys/kernel/core_pattern
```

你会看到类似 `|/wsl-capture-crash %t %E %p %s`（以 `|` 开头表示内核把崩溃现场通过管道直接交给宿主机/WSL 的接管程序，容器内既没有权限改这个内核参数，也不会在当前目录生成普通 `core` 文件）。

而在 **`lab-vm` QEMU 靶机** 里，你拥有完全独立的 Linux 内核和 `root` 权限，可以像操作真实开发板或 Linux 服务器一样自由配置 `ulimit -c` 与 `/proc/sys/kernel/core_pattern`。

先确认靶机处于运行状态（若未启动，执行 `lab-vm up` 启动）：

```bash
lab-vm status
```

### 4.2 靶机实操：配置 `ulimit -c` 与 `core_pattern` 生成 `core`

登录进 `lab-vm` 靶机，进入 9P 共享目录 `/mnt/lab/labs/03-gdb/05-signals-and-core-dump`：

```bash
lab-vm ssh
```

以下带 `[vm]` 注释的命令均在 **`lab-vm` 靶机终端** 中执行：

```bash
# [vm] 进入共享目录（与 Host 容器里的 /home/debug-learning-lab 实时同步）
cd /mnt/lab/labs/03-gdb/05-signals-and-core-dump

# [vm] 1. 先看默认配置：ulimit -c 默认是 0（禁止生成 core 文件）
ulimit -c
./crash_release crash
```

输出：

```text
0
[parse] sensor=101 raw=25 scaled=50
[parse] sensor=102 raw=48 scaled=96
[parse] sensor=103 raw=72 scaled=144
Segmentation fault
```

注意最后一行只有 `Segmentation fault`，**后面没有 `(core dumped)`**，磁盘上也没有任何 `core` 文件——因为 Linux 默认把单个进程允许生成的 core 文件上限（`ulimit -c`）设为 `0` 防止把磁盘写满。

现在像真实运维排障那样开启 Core Dump，并把命名格式改成生产常用的 `/tmp/core.%e.%p`（`%e` = 程序名，`%p` = PID）：

```bash
# [vm] 2. 修改内核 core 文件命名与落盘路径
echo "/tmp/core.%e.%p" > /proc/sys/kernel/core_pattern
cat /proc/sys/kernel/core_pattern

# [vm] 3. 放开当前 Shell 的 core 文件大小限制
ulimit -c unlimited

# [vm] 4. 再次运行剥离后的发布版，触发真实崩溃
./crash_release crash

# [vm] 5. 查看生成的 core 文件，拷回共享目录供 Host 离线分析
ls -lh /tmp/core.crash_release.*
cp /tmp/core.crash_release.* /mnt/lab/labs/03-gdb/05-signals-and-core-dump/core.crash_release
rm -f /tmp/core.crash_release.*

# [vm] 6. 顺手恢复靶机默认 core_pattern 并退出靶机
echo "core" > /proc/sys/kernel/core_pattern
exit
```

第 4、5 步的关键输出：

```text
Segmentation fault (core dumped)
-rw------- 1 root root 428K ... /tmp/core.crash_release.5194
```

看到 **`(core dumped)`** 和 428K 的 `core.crash_release.5194`（权限为 `0600`，因为 core 里含进程内存敏感数据，内核默认只给属主可读），说明内核已把崩溃瞬间的全部内存页、栈和 CPU 寄存器完整拍成了一张静态快照！

> **常用 `core_pattern` 占位符**：`%e`（可执行文件名）、`%p`（PID）、`%s`（导致崩溃的信号编号，如 11）、`%t`（Unix 时间戳）。生产环境通常指定到独立目录如 `/var/crash/core.%e.%p.%t` 并定期清理，避免占满根分区。

### 4.3 回到 Host 离线破案：裸发布版 vs 加载 `.debug`

回到 **Host 开发容器**，先用 `file` 确认这份跨机拿回来的 `core.crash_release` 到底是什么：

```bash
cd /home/debug-learning-lab/labs/03-gdb/05-signals-and-core-dump
file core.crash_release
```

输出：

```text
core.crash_release: ELF 64-bit LSB core file, x86-64, version 1 (SYSV), SVR4-style, from './crash_release crash', ...
```

**Core 文件本身就是一个 ELF 格式文件**（`ET_CORE` 类型）！它的作用与 `.debug` 文件的配合关系如下：

```mermaid
flowchart TD
    CORE["core.crash_release（来自靶机）"] --> C1["记录崩溃瞬间的全部寄存器（RIP / RSP / RBP）"]
    CORE --> C2["记录栈、堆、全局变量内存页快照"]
    DBG["crash_lab.debug（开发机归档）"] --> D1["记录指令地址到函数名、源码行号的映射"]
    DBG --> D2["记录参数与局部变量的类型和栈偏移"]
    C1 --> GDB["Host GDB 离线拼接还原"]
    C2 --> GDB
    D1 --> GDB
    D2 --> GDB
    GDB --> RES["精准定位：write_metric(out_slot=0x0, value=144) at crash_lab.c:26"]

    style CORE fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style DBG fill:#dcfce7,stroke:#16a34a,color:#14532d
    style GDB fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style RES fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

先体验 **不加载调试符号** 时直接用 `crash_release` 打开 `core.crash_release`：

```bash
gdb -q ./crash_release core.crash_release
```

```text
Core was generated by `./crash_release crash'.
Program terminated with signal SIGSEGV, Segmentation fault.
#0  0x000056040cc2b309 in ?? ()

(gdb) bt
#0  0x000056040cc2b309 in ?? ()
#1  0x000056040cc2b35c in ?? ()
#2  0x000056040cc2b388 in ?? ()
#3  0x000056040cc2b557 in ?? ()
```

因为 `crash_release` 被 `strip` 过了，GDB 只知道崩溃在信号 `SIGSEGV` 和这四个地址，连函数名都叫不出来，全是 `?? ()`。

> **关于启动时看到的 `libc.so.6` 警告**：加载跨机 Core 时，GDB 可能会打印 `warning: .dynamic section for "/lib/x86_64-linux-gnu/libc.so.6" is not at the expected address`。这是因为靶机（Debian 12，glibc 2.36）与 Host 容器（Ubuntu 22.04，glibc 2.35）的系统 `libc.so.6` 版本不同，属于跨机分析时的正常现象——只要我们自己的程序 `crash_release` 与归档的 `crash_lab.debug` Build ID 一致（可用 `readelf -n crash_release` 与 `readelf -n crash_lab.debug` 核对），我们自己代码的每一层栈帧都会精确还原。（跨系统库符号可通过 `set sysroot` 指定靶机根文件系统解决，实验 08 会展开。）

现在在同一个 `(gdb)` 提示符下，用 **`symbol-file ./crash_lab.debug`** 装入开发机归档的调试符号，见证奇迹：

```text
(gdb) symbol-file ./crash_lab.debug
Reading symbols from ./crash_lab.debug...

(gdb) bt full
#0  0x000056040cc2b309 in write_metric (out_slot=0x0, value=144) at crash_lab.c:26
No locals.
#1  0x000056040cc2b35c in parse_sensor (sensor_id=103, raw=72, out_slot=0x0) at crash_lab.c:34
        scaled = 144
#2  0x000056040cc2b388 in dispatch_packet (packet_id=103, raw=72, out_slot=0x0) at crash_lab.c:40
No locals.
#3  0x000056040cc2b557 in main (argc=2, argv=0x7fffa5270888) at crash_lab.c:78
        mode = 0x7fffa5271e8e "crash"
        result_slot = 96

(gdb) print g_processed_pkts
$1 = 2

(gdb) quit
```

逐项读懂这份事后“尸检报告”：
- **崩溃原因**：`Program terminated with signal SIGSEGV, Segmentation fault.`；
- **案发第一现场**：`#0 write_metric (out_slot=0x0, value=144) at crash_lab.c:26`——空指针写入 `144`；
- **案发前历史状态**：`g_processed_pkts = 2` 且 `main` 中的 `result_slot = 96`，证明第 101、102 号包都已成功处理（`48 * 2 = 96`），是在处理第 `103` 号包（`raw = 72`、`scaled = 144`、`out_slot = 0x0`）时崩掉的！

（如果开发机保存的是未剥离的完整二进制 `crash_lab`，也可以直接一行命令 `gdb -q ./crash_lab core.crash_release` 一步到位。）

---

## 五、不杀进程抓现场：`gcore` 活体内存快照

如果线上服务没有崩溃，而是出现“逻辑卡死、内存持续增长、或者某个状态变量不对劲”，又不能直接重启或长时间挂着 GDB 阻塞业务，可以用 **`gcore`** 给正在运行的进程瞬间拍一张 Core 快照，拍完立即放手让进程继续跑！

在 Host 容器里把 `alive` 模式放到后台跑起来，用 `gcore` 拍快照并离线查看：

```bash
# 1. 启动后台运行的服务并记录它的 PID
./crash_lab alive > /tmp/alive.out 2>&1 &
ALIVE_PID=$!
sleep 2

# 2. 用 gcore 给运行中的进程拍一份活体快照（生成 live.core.<PID>）
gcore -o live.core "$ALIVE_PID"

# 3. 确认进程拍完后依然活着，然后结束这个演示进程
ps -p "$ALIVE_PID"
kill -TERM "$ALIVE_PID"
```

`gcore` 的典型输出：

```text
0x000079b74d19768a in clock_nanosleep () from /lib/x86_64-linux-gnu/libc.so.6
Saved corefile live.core.3995029
[Inferior 1 (process 3995029) detached]
```

拆解这三行输出：
1. `gcore` 底层短暂用 `ptrace` 暂停目标进程（此时进程正停在 `sleep(1)` 对应的 `clock_nanosleep()` 里）；
2. `Saved corefile live.core.3995029`：把当前所有内存和寄存器写成一个标准 Core 文件；
3. `[Inferior 1 (process ...) detached]`：立刻脱离目标进程，让原服务继续运行，对业务只有极短暂的停顿。

现在离线分析这份活体快照（把文件名里的 PID 换成你终端实际生成的数字）：

```bash
gdb -q ./crash_lab live.core.3995029
```

```text
(gdb) bt
#0  0x000079b74d19768a in __GI___clock_nanosleep (...) at ../sysdeps/unix/sysv/linux/clock_nanosleep.c:78
#1  0x000079b74d19c577 in __GI___nanosleep (...) at ../sysdeps/unix/sysv/linux/nanosleep.c:25
#2  0x000079b74d19c4ae in __sleep (seconds=0) at ../sysdeps/posix/sleep.c:55
#3  0x00005b5e2af404ff in main (argc=2, argv=0x7ffd5efb66d8) at crash_lab.c:69

(gdb) print g_processed_pkts
$1 = 3

(gdb) quit
```

清清楚楚看到：拍照那一刻，程序正睡在 `crash_lab.c:69`（`sleep(1)`），且全局变量 `g_processed_pkts` 已经累计处理了 `3` 个数据包。

> 如果你本来就已经在 GDB 会话里停住了程序，想顺手把当前现场保存下来发给同事分析，直接在 `(gdb)` 提示符下敲 **`generate-core-file snap.core`**（简写 `gcore snap.core`）即可。

实验结束后可以清理本目录的临时 `core` 文件：

```bash
rm -f core.crash_release live.core* /tmp/alive.out
```

---

## 六、高频命令速查与动手练习

### 6.1 本节高频命令速查

| 命令 | 场景 / 作用 |
|---|---|
| `info signals [信号名]` | 查看信号当前的 `Stop`、`Print`、`Pass` 三项处理策略 |
| `handle <信号> nostop noprint pass` | 放行正常业务信号（不暂停、不刷屏、透传给程序） |
| `catch signal <信号>` / `catch syscall <名>` | 在发生特定信号或系统调用时停住 |
| `print $_siginfo._sifields._sigfault.si_addr` | 查看触发 `SIGSEGV` 的具体非法访问内存地址 |
| `ulimit -c unlimited` | 放开当前 Shell 下进程生成 Core Dump 的体积限制 |
| `echo "/tmp/core.%e.%p" > /proc/sys/kernel/core_pattern` | 在靶机设置内核生成 Core 文件的路径与命名模板 |
| `gdb -q ./app_release core.xxx` + `symbol-file ./app.debug` | 用剥离发布版 + Core 文件 + 独立 `.debug` 离线还原完整现场 |
| `gcore -o live.core <PID>` | 不杀死进程，对运行中的服务瞬间抓取一份活体 Core 快照 |

### 6.2 动手练习

1. **体验 `nopass` 吞掉信号的后果**：在 GDB 里对 `./crash_lab` 执行 `handle SIGUSR1 nostop noprint nopass`，再执行 `run sig`，观察程序输出的 `g_reload_cnt` 变成了多少，为什么？
2. **核对 Build ID 防配错符号**：执行 `readelf -n crash_release | grep -A1 "Build ID"` 与 `readelf -n crash_lab.debug | grep -A1 "Build ID"`，确认两者的 40 位十六进制 Build ID 完全一致；想一想，如果只改了代码重新编译却拿旧的 `core` 去配新的 `.debug`，会发生什么？
3. **在 GDB 内部使用 `generate-core-file`**：启动 `gdb -q ./crash_lab`，在 `parse_sensor` 设断点并 `run crash`，停在第 2 包（`sensor_id=102`）时执行 `generate-core-file mid.core`，退出后再用 `gdb -q ./crash_lab mid.core` 打开，验证能否看到当时停在第 102 号包的全部变量。
4. **用 `catch signal SIGUSR1` 配合 `commands`**：先设 `handle SIGUSR1 nostop noprint pass`，再加 `catch signal SIGUSR1` 并绑定 `commands`（打印 `g_reload_cnt` 后 `continue`），运行 `run sig` 观察效果。

---

## 下一步

前面 5 节调试的都是单线程程序——同一时间只有一条执行流、一条调用栈。但真实 Linux 服务端和嵌入式应用大多是 **多线程并发**：十几个线程同时跑、互相抢同一把互斥锁、某一天程序突然彻底卡死（死锁）不动了，既没崩溃也没日志，该怎么看每个线程都在干嘛、又是谁死死占着锁不放？

下一节 **实验 06 · 多线程调试、死锁排查与 `gdb -p` 现场附着** 将带你直击并发排障实战。

返回模块首页：[03 - GDB 源码级与远程调试](../README.md)
