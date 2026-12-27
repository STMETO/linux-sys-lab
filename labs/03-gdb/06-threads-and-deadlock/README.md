# 实验 06：多线程调试、死锁排查与 `gdb -p` 现场附着

> **目标**：学会用 `gdb -p <PID>` 附着到正在运行但已卡死的进程并安全 `detach` 脱离；掌握 `info threads`、`thread <N>` 与 `thread apply all bt` 快速扫描全员线程状态；学会查看 `pthread_mutex_t` 内部 `__data.__owner` 实锤 AB-BA 死锁闭环；掌握 `scheduler-locking` 与线程专属断点，在多线程单步调试时不被其他线程抢走焦点。
>
> **预计耗时**：40 ~ 55 分钟
>
> **前置实验**：[实验 05：信号拦截、Core Dump 事后分析与 `gcore` 活体转储](../05-signals-and-core-dump/)

---

## 一、小背景与实验代码速览

### 1.1 先把实验程序编出来感受“卡死现场”

实际工作中，比段错误（直接崩掉）更让人头疼的是 **程序既不崩溃、CPU 占用几乎为 0%，但就是一动不动卡死了**——甚至后台心跳线程还在正常运行，只有核心业务彻底停摆。最常见的元凶就是 **多线程互斥锁死锁（Deadlock）**。

进入本实验目录并编译（注意 [Makefile](Makefile) 中必须带上 `-pthread`）：

```bash
cd /home/debug-learning-lab/labs/03-gdb/06-threads-and-deadlock
make
```

先试一下安全模式（`step`），看看正常跑完是什么样子：

```bash
./deadlock_lab step
```

输出：

```text
[main] pid=371122, mode=step
[worker_1] round 1: shared_data=1
[worker_2] round 1: shared_data=2
[worker_1] round 2: shared_data=4
[worker_2] round 2: shared_data=6
[worker_1] round 3: shared_data=9
[worker_2] round 3: shared_data=12
[main] all done: shared_data=12, heartbeat=2
```

现在不带参数运行默认模式（**注意：它会卡死，看到输出停住后按 `Ctrl+C` 结束即可**）：

```bash
./deadlock_lab
```

输出停在下面五行就彻底不动了：

```text
[main] pid=371444, mode=deadlock
[worker_ab] acquiring lock A...
[worker_ba] acquiring lock B...
[worker_ab] holding lock A, waiting for lock B...
[worker_ba] holding lock B, waiting for lock A...
```

程序没有崩，也没有退出——假设这是一个已经在后台跑着的线上服务，我们怎么在不重启它的情况下，用 GDB 切进去看清所有线程分别卡在什么地方、谁死死占着哪把锁？

### 1.2 先看懂实验代码与关键行号

开始调试前，先看一遍 [deadlock_lab.c](deadlock_lab.c) 的两把锁、4 个线程和关键行号：

```c
// ① 两把全局互斥锁与共享计数器
 8  static pthread_mutex_t g_lock_a = PTHREAD_MUTEX_INITIALIZER;
 9  static pthread_mutex_t g_lock_b = PTHREAD_MUTEX_INITIALIZER;
12  static volatile int g_heartbeat = 0;   // heartbeat 线程每 200ms 自增一次
14  static int g_shared_data = 0;

// ② 线程 2（heartbeat）：不抢 A/B 锁，即使业务线程死锁它依然正常跳动
17  static void *heartbeat_thread(void *arg) {
20      pthread_setname_np(pthread_self(), "heartbeat");   // 给线程起名，方便 GDB 识别
22      while (g_running) { g_heartbeat++; usleep(200000); }   // 第 24 行
26  }

// ③ 线程 3（worker_ab）：先锁 A（第 37 行） -> 停 100ms -> 再申请锁 B（第 44 行）
30  static void *worker_ab(void *arg) {
33      pthread_setname_np(pthread_self(), "worker_ab");
37      pthread_mutex_lock(&g_lock_a);
40      usleep(100000);
44      pthread_mutex_lock(&g_lock_b);     // 卡死点：等待锁 B
...
50  }

// ④ 线程 4（worker_ba）：顺序相反！先锁 B（第 60 行） -> 停 100ms -> 再申请锁 A（第 66 行）
53  static void *worker_ba(void *arg) {
56      pthread_setname_np(pthread_self(), "worker_ba");
60      pthread_mutex_lock(&g_lock_b);
62      usleep(100000);
66      pthread_mutex_lock(&g_lock_a);     // 卡死点：等待锁 A
...
72  }

// ⑤ 安全模式（./deadlock_lab step）：worker_1 与 worker_2 都统一“先锁 A 再锁 B”（第 80 ~ 89 行）
75  static void *worker_safe(void *arg) { ... }

// ⑥ 主线程（线程 1）：第 101 ~ 109 行拉起 3 个线程，第 111 ~ 112 行调用 pthread_join 等待结束
```

> **工程好习惯**：代码里对每个子线程都调用了 Linux 扩展函数 `pthread_setname_np(pthread_self(), "...")`（名字最长 15 个字符）。在只有几个甚至上百个线程的服务里，给线程起清名字后，GDB 的 `info threads`、`top -H`、`perf` 都会直接显示线程名，排障效率提升一大截。

默认死锁模式下，4 个线程的启动与阻塞关系如下：

```mermaid
flowchart TD
    M["线程 1：main（deadlock_lab）"] -->|"pthread_create"| HB["线程 2：heartbeat（每 200ms 递增 g_heartbeat）"]
    M -->|"pthread_create"| WAB["线程 3：worker_ab（先锁 A 再锁 B）"]
    M -->|"pthread_create"| WBA["线程 4：worker_ba（先锁 B 再锁 A）"]
    M -.->|"pthread_join 一直苦等"| WAB

    style M fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style HB fill:#dcfce7,stroke:#16a34a,color:#14532d
    style WAB fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style WBA fill:#fef3c7,stroke:#d97706,color:#78350f
```

---

## 二、`gdb -p` 现场附着与全员线程扫描

这次我们不再从 GDB 里 `run` 启动程序，而是模拟真实的线上排障流程：**先把已经卡死的程序放到后台跑起来，再用 `gdb -p <PID>` 临时切入现场诊断！**

### 2.1 启动卡死进程并用 `gdb -p` 附着

在终端执行：

```bash
# 1. 后台启动死锁程序，等待 1 秒让死锁稳定形成，并记下它的 PID
./deadlock_lab > /tmp/dl.out 2>&1 &
DL_PID=$!
sleep 1
echo "DL_PID=$DL_PID"
cat /tmp/dl.out

# 2. 用 gdb -p 直接附着到这个正在运行的进程
gdb -q -p "$DL_PID"
```

进入 GDB 后会看到类似输出：

```text
Attaching to process 371444
[New LWP 371446]
[New LWP 371447]
[New LWP 371448]
[Thread debugging using libthread_db enabled]
Using host libthread_db library "/lib/x86_64-linux-gnu/libthread_db.so.1".
__futex_abstimed_wait_common64 (...) at ./nptl/futex-internal.c:57
```

读懂这几行附着输出：
- `Attaching to process 371444`：GDB 通过 `ptrace(PTRACE_ATTACH)` 接管了 PID 为 `371444` 的进程，且会自动暂停进程里的 **所有线程**；
- `[New LWP 371446/371447/371448]`：**LWP** 是 Lightweight Process（轻量级进程）的缩写，在 Linux 内核里，每个线程都对应一个独立的内核调度实体，这个数字就是线程的 **内核线程 ID（TID）**；
- GDB 自动根据 `/proc/<PID>/exe` 找到了可执行文件 `deadlock_lab` 并加载了 `-g` 调试符号。

### 2.2 `info threads`：一眼看清所有线程在干嘛

第一时间输入 **`info threads`**（简写 `i thr`）：

```text
(gdb) info threads
  Id   Target Id                                         Frame
* 1    Thread 0x715bfdcab740 (LWP 371444) "deadlock_lab" __futex_abstimed_wait_common64 (..., expected=371447, ...)
  2    Thread 0x715bfdcaa640 (LWP 371446) "heartbeat"    __GI___clock_nanosleep (...) at ../sysdeps/unix/sysv/linux/clock_nanosleep.c:78
  3    Thread 0x715bfd4a9640 (LWP 371447) "worker_ab"    futex_wait (..., expected=2, futex_word=0x5625b5a5d080 <g_lock_b>)
  4    Thread 0x715bfcca8640 (LWP 371448) "worker_ba"    futex_wait (..., expected=2, futex_word=0x5625b5a5d040 <g_lock_a>)
```

逐列拆解 `info threads` 这张核心表格：

| 列名 | 内容示例 | 含义 |
|---|---|---|
| 前导 `*` | `* 1` | 星号标明 **当前 GDB 聚焦的线程**（此刻执行 `bt`、`info locals` 看的都是 1 号线程） |
| `Id` | `1` / `2` / `3` / `4` | GDB 给线程编的短序号（后面切线程用 `thread 3` 就是用这个序号） |
| `Target Id` | `Thread 0x... (LWP 371447) "worker_ab"` | 依次是：`pthread_t` 地址、**内核线程 ID（LWP）**、以及代码里设置的线程名 |
| `Frame` | `futex_wait (..., futex_word=... <g_lock_b>)` | 该线程当前最顶层（`#0`）正停在哪个函数——这里已经露出端倪：`worker_ab` 卡在等 `<g_lock_b>`，`worker_ba` 卡在等 `<g_lock_a>`！ |

### 2.3 `thread apply all bt`：一口气拉出全部线程调用栈

`info threads` 只显示每个线程的第 `#0` 帧（经常停在 glibc 底层 `futex_wait` 或 `clock_nanosleep` 里）。想知道每个线程在 **我们自己代码里** 卡在哪一行，立刻敲多线程排障第一神技 **`thread apply all bt`**（简写 **`t a a bt`**）：

```text
(gdb) thread apply all bt

Thread 4 (Thread 0x715bfcca8640 (LWP 371448) "worker_ba"):
#0  futex_wait (private=0, expected=2, futex_word=0x5625b5a5d040 <g_lock_a>) at ../sysdeps/nptl/futex-internal.h:146
#1  __GI___lll_lock_wait (futex=0x5625b5a5d040 <g_lock_a>, private=0) at ./nptl/lowlevellock.c:49
#2  0x0000715bfdd45ef2 in lll_mutex_lock_optimized (mutex=0x5625b5a5d040 <g_lock_a>) at ./nptl/pthread_mutex_lock.c:48
#3  ___pthread_mutex_lock (mutex=0x5625b5a5d040 <g_lock_a>) at ./nptl/pthread_mutex_lock.c:93
#4  0x00005625b5a5a46f in worker_ba (arg=0x0) at deadlock_lab.c:66
#5  0x0000715bfdd429b3 in start_thread (...) at ./nptl/pthread_create.c:442
#6  0x0000715bfddd4720 in clone3 () at ../sysdeps/unix/sysv/linux/x86_64/clone3.S:81

Thread 3 (Thread 0x715bfd4a9640 (LWP 371447) "worker_ab"):
#0  futex_wait (private=0, expected=2, futex_word=0x5625b5a5d080 <g_lock_b>) at ../sysdeps/nptl/futex-internal.h:146
...
#3  ___pthread_mutex_lock (mutex=0x5625b5a5d080 <g_lock_b>) at ./nptl/pthread_mutex_lock.c:93
#4  0x00005625b5a5a3ad in worker_ab (arg=0x0) at deadlock_lab.c:44
...

Thread 2 (Thread 0x715bfdcaa640 (LWP 371446) "heartbeat"):
#0  0x0000715bfdd936f8 in __GI___clock_nanosleep (...)
...
#3  0x00005625b5a5a30e in heartbeat_thread (arg=0x0) at deadlock_lab.c:24
...

Thread 1 (Thread 0x715bfdcab740 (LWP 371444) "deadlock_lab"):
#0  __futex_abstimed_wait_common64 (..., expected=371447, ...)
...
#3  0x0000715bfdd44514 in __pthread_clockjoin_ex (...)
#4  0x00005625b5a5a6cd in main (argc=1, argv=...) at deadlock_lab.c:111
```

四个线程的真实状态瞬间全透明：
- **Thread 1（`main`）**：卡在 `deadlock_lab.c:111` 的 `pthread_join(t_1, NULL)`，甚至参数 `expected=371447` 直接标明了它在苦等 `LWP 371447`（`worker_ab`）退出；
- **Thread 2（`heartbeat`）**：正常停在 `deadlock_lab.c:24` 的 `usleep(200000)`，压根没被锁住；
- **Thread 3（`worker_ab`）**：卡在 `deadlock_lab.c:44` 的 `pthread_mutex_lock(&g_lock_b)`；
- **Thread 4（`worker_ba`）**：卡在 `deadlock_lab.c:66` 的 `pthread_mutex_lock(&g_lock_a)`。

---

## 三、查互斥锁 `__data.__owner`，实锤 AB-BA 死锁闭环

刚才我们已经看到两个线程分别卡在等 `g_lock_b` 和 `g_lock_a`。但在真实复杂工程里，可能有十几个线程都会操作这两把锁——**怎么 100% 确定此刻究竟是哪个线程正霸占着 `g_lock_a` 和 `g_lock_b` 不放？**

答案藏在 glibc 互斥锁结构体 `pthread_mutex_t` 内部的 **`__data.__owner`** 字段里！

### 3.1 切换线程视角并检查两把锁的内部状态

在同一个 `(gdb)` 会话里，先分别切到线程 3 和线程 4 核对代码行，再直接打印两把锁：

```text
(gdb) thread 3
[Switching to thread 3 (Thread 0x715bfd4a9640 (LWP 371447))]
#0  futex_wait (..., futex_word=0x5625b5a5d080 <g_lock_b>) ...

(gdb) frame 4
#4  0x00005625b5a5a3ad in worker_ab (arg=0x0) at deadlock_lab.c:44
44	    pthread_mutex_lock(&g_lock_b);   /* 卡死点：B 已被 worker_ba 占住 */

(gdb) thread 4
[Switching to thread 4 (Thread 0x715bfcca8640 (LWP 371448))]
(gdb) frame 4
#4  0x00005625b5a5a46f in worker_ba (arg=0x0) at deadlock_lab.c:66
66	    pthread_mutex_lock(&g_lock_a);   /* 卡死点：A 已被 worker_ab 占住 */

(gdb) print g_lock_a
$1 = {__data = {__lock = 2, __count = 0, __owner = 371447, __nusers = 1, ...}, ...}

(gdb) print g_lock_b
$2 = {__data = {__lock = 2, __count = 0, __owner = 371448, __nusers = 1, ...}, ...}

(gdb) print g_lock_a.__data.__owner
$3 = 371447

(gdb) print g_lock_b.__data.__owner
$4 = 371448

(gdb) print g_heartbeat
$5 = 6
```

拆解 `pthread_mutex_t` 输出里的三个关键字段（Linux glibc NPTL 实现）：

| 字段 | 当前值 | 含义 |
|---|---|---|
| **`__lock`** | `2` | 锁状态：`0` 表示空闲、`1` 表示已被加锁且无人争抢、**`2` 表示已被加锁且有其他线程正在内核 futex 队列里苦等** |
| **`__owner`** | `371447` / `371448` | **当前持有这把锁的线程内核 ID（LWP）**！直接拿去和 `info threads` 的 `LWP` 对号入座 |
| **`__nusers`** | `1` | 正在使用该锁的计数 |

同时 `print g_heartbeat` 输出了 `6`——证明心跳线程一直在默默计数，完全印证了“局部死锁、进程未死”的典型线上症状。

把上面查到的四个事实拼在一起，死锁闭环证据链 100% 闭合：

```mermaid
flowchart LR
    T3["Thread 3: worker_ab（LWP 371447）"]
    T4["Thread 4: worker_ba（LWP 371448）"]
    LA["g_lock_a（__owner = 371447）"]
    LB["g_lock_b（__owner = 371448）"]

    LA -->|"已被持有"| T3
    T3 -->|"第 44 行等待加锁"| LB
    LB -->|"已被持有"| T4
    T4 -->|"第 66 行等待加锁"| LA

    style T3 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style T4 fill:#fef3c7,stroke:#d97706,color:#78350f
    style LA fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style LB fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

**根治办法**：破坏循环等待——让所有线程严格按照 **统一的全局加锁顺序** 获取多把锁（例如都必须先锁 `g_lock_a` 再锁 `g_lock_b`，就像本程序 `worker_safe()` 里做的那样）。

### 3.2 诊断完毕：用 `detach` 安全脱离并清理演示进程

排查完生产进程后，如果直接 `quit`，GDB 会提示并默认问你是否保留运行或脱离；最稳妥的习惯是先显式输入 **`detach`**：

```text
(gdb) detach
[Inferior 1 (process 371444) detached]

(gdb) quit
```

`detach` 会把进程恢复为不受 GDB 控制的状态继续运行（注意：由于这只是我们刻意制造的死锁演示进程，退出 GDB 后再手动结束它并清理临时文件）：

```bash
kill -KILL "$DL_PID"
rm -f /tmp/dl.out
```

> **提示**：如果你在自己的普通 Linux 宿主机（非 root 用户）上执行 `gdb -p <PID>` 遇到 `ptrace: Operation not permitted`，通常是内核安全策略 `kernel.yama.ptrace_scope` 设为 `1`（只允许父进程附着子进程），需要 `sudo gdb -p <PID>` 或临时放开该内核参数。在本实验容器内默认是 `root` 用户，可直接附着。

---

## 四、多线程单步防切走：`scheduler-locking` 与线程专属断点

排查完死锁后，再来看多线程单步调试里最让人崩溃的现象：你本来只想在 `worker_1` 里一行行按 `next` 看逻辑，结果按了两下 `next`，GDB 突然跳出一行 `[Switching to Thread ... "worker_2"]`，焦点被另一个线程抢走了；而且后台线程 `heartbeat` 还在偷偷改共享变量！

用本程序的安全模式（`./deadlock_lab step`）来亲手演练如何掌控线程调度。

### 4.1 `scheduler-locking` 的三种模式

GDB 用 `scheduler-locking` 控制“当你单步或继续运行当前线程时，其他线程能不能跟着一起跑”，共有三档常用设置：

```mermaid
flowchart LR
    M["执行单步 (next/step) 或继续 (continue)"] --> OFF["off / replay（默认）"]
    M --> STEP["step（折中推荐）"]
    M --> ON["on（完全锁定）"]

    OFF --> R1["单步和 continue 时，所有线程都自由运行"]
    STEP --> R2["单步时锁住其他线程；continue 时全部放行"]
    ON --> R3["无论单步还是 continue，只允许当前线程跑"]

    style M fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style OFF fill:#f1f5f9,stroke:#64748b,color:#334155
    style STEP fill:#dcfce7,stroke:#16a34a,color:#14532d
    style ON fill:#fef3c7,stroke:#d97706,color:#78350f
```

启动 GDB 并停在 `worker_safe` 的第 80 行实测一遍：

```bash
gdb -q ./deadlock_lab
```

```text
(gdb) show scheduler-locking
Mode for locking scheduler during execution is "replay".

(gdb) break 80
Breakpoint 1 at 0x14d2: file deadlock_lab.c, line 80.

(gdb) run step
[main] pid=371195, mode=step
[New Thread 0x7ffff7d87640 (LWP 371208)]
[New Thread 0x7ffff7586640 (LWP 371209)]
[New Thread 0x7ffff6d85640 (LWP 371210)]
[Switching to Thread 0x7ffff7586640 (LWP 371209)]

Thread 3 "worker_1" hit Breakpoint 1, worker_safe (arg=0x55555555611d) at deadlock_lab.c:80
80	    for (int i = 1; i <= 3; i++) {

(gdb) print g_heartbeat
$1 = 1

(gdb) set scheduler-locking on
(gdb) next
81	        pthread_mutex_lock(&g_lock_a);
(gdb) next
82	        pthread_mutex_lock(&g_lock_b);
(gdb) next
83	        g_shared_data += i;

(gdb) print g_heartbeat
$2 = 1

(gdb) set scheduler-locking step
(gdb) continue
[worker_1] round 1: shared_data=1
[Switching to Thread 0x7ffff6d85640 (LWP 371210)]

Thread 4 "worker_2" hit Breakpoint 1, worker_safe (arg=0x555555556126) at deadlock_lab.c:80
80	    for (int i = 1; i <= 3; i++) {
```

拆解这段输出里的三个关键点：
1. **为什么默认显示 `"replay"`？** 现代 GDB 默认模式是 `replay`：在正常向前调试时它等价于 `off`（所有线程自由并发），只在逆向回放调试时才锁定其他线程；
2. **`set scheduler-locking on` 的效果**：切到 `on` 之后，连敲三次 `next` 跨过加锁与计算，`worker_2` 和 `heartbeat` 全部冻结在原地，`g_heartbeat` 始终纹丝不动保持为 `1`，你可以安心只看 `worker_1` 这一条执行流；
3. **切到 `set scheduler-locking step` 后敲 `continue`**：`step` 模式下，单步期间其他线程冻结，一旦敲 `continue` 就放开全员运行，于是 `worker_1` 完成第 1 轮后，`Thread 4 "worker_2"` 顺利命中断点 1。

> **必须警惕的 `on` 模式自锁坑**：如果处于 `set scheduler-locking on` 时，你单步执行的线程恰好要 `pthread_mutex_lock` 一把 **正被另一个已被冻结的线程持有的锁**，当前线程就会永远等不到对方解锁，GDB 会直接卡住！遇到这种情况只需按 **`Ctrl+C`** 中断，执行 `set scheduler-locking off` 放开其他线程即可脱困。因此日常优先推荐 **`set scheduler-locking step`**。

### 4.2 线程专属断点：`break <位置> thread <N>`

如果 10 个工作线程跑的是同一个函数 `worker_safe()`，你只想让 **3 号线程（`worker_1`）** 在第 83 行停下来、其他线程直接放行，可以给断点绑定线程序号：

```text
(gdb) delete
(gdb) break 83 thread 3
Breakpoint 2 at 0x5555555554fc: file deadlock_lab.c, line 83.

(gdb) info breakpoints
Num     Type           Disp Enb Address            What
2       breakpoint     keep y   0x00005555555554fc in worker_safe at deadlock_lab.c:83 thread 3
	stop only in thread 3

(gdb) continue
Thread 3 "worker_1" hit Breakpoint 2, worker_safe (arg=0x55555555611d) at deadlock_lab.c:83
83	        g_shared_data += i;

(gdb) quit
```

看懂输出里的两处反馈：
- `info breakpoints` 下方会明确标出 **`stop only in thread 3`**；
- 当 3 号线程执行结束退出后，GDB 会自动清理这个线程专属断点（提示 `Thread-specific breakpoint 2 deleted - thread 3 no longer in the thread list.`），也可以进一步和实验 04 结合写出 **`break 83 thread 3 if i == 2`**！

---

## 五、高频命令速查与动手练习

### 5.1 本节高频命令速查

| 命令 | 简写 / 示例 | 作用 |
|---|---|---|
| `gdb -p <PID>` / `attach <PID>` | — | 附着到正在运行的进程（自动暂停全部线程） |
| `detach` | — | 安全脱离已附着的进程，让它继续运行 |
| `info threads` | `i thr` | 列出全部线程的 GDB 序号、`LWP`、线程名与当前顶层帧 |
| `thread <N>` | `t 3` | 将 GDB 观察视角切换到指定序号的线程 |
| `thread apply all bt` | `t a a bt` | 一次性打印所有线程的调用栈（排查卡死首选） |
| `print mutex.__data.__owner` | `p g_lock_a.__data.__owner` | 查看当前持有该互斥锁的线程内核 ID（LWP） |
| `set scheduler-locking <模式>` | `on` / `step` / `off` | 控制单步或继续执行时是否冻结其他线程 |
| `break <位置> thread <N>` | `b 83 thread 3` | 设置只对指定线程生效的专属断点 |

### 5.2 动手练习

1. **体验不附着而直接在 GDB 内复现死锁**：执行 `gdb -q ./deadlock_lab`，直接 `run`（不带参数），等屏幕停住 1 秒后按 **`Ctrl+C`** 手动暂停进程，再用 `info threads`、`t a a bt` 和 `print g_lock_a.__data.__owner` 复现一遍死锁诊断。
2. **用 `thread apply all` 执行其他命令**：在死锁现场试一试 `thread apply 3 4 bt 5`（只看 3 号和 4 号线程的前 5 层栈帧），体会当进程有上百个线程时如何精准过滤输出。
3. **亲手踩一次并化解 `scheduler-locking on` 自锁坑**：在 `step` 模式下，让 `worker_1` 拿着 `g_lock_a` 停在第 82 行，切到 `thread 4`（`worker_2`）后打开 `set scheduler-locking on` 再执行 `next` 尝试抢 `g_lock_a`，感受卡住后用 `Ctrl+C` + `set scheduler-locking off` 恢复。
4. **组合线程断点与条件断点**：在 `step` 模式下，先停在 `worker_safe` 查清 `worker_1` 的线程号，再设 `break 83 thread 3 if i == 3`，验证只会在 `worker_1` 第 3 轮停下来。

---

## 下一步

到现在为止，我们所有实验都故意加了 `-O0` 关闭编译器优化，源码和执行顺序几乎一一对应。但真正线上发布版本基本都开了 **`-O2`** 优化：变量一 `print` 就冒出 **`<optimized out>`**、单步跳来跳去、甚至必须切到汇编指令和寄存器级别（`disassemble /m`、`stepi`、`layout regs`）才能看清真相。同时，每次进 GDB 都要重复敲 `set print pretty on` 等配置也很繁琐。

下一节 **实验 07 · 汇编级调试、`-O2` 优化陷阱与 `.gdbinit` 效率配置** 将带你攻克优化后代码的调试方法并打造自己的 GDB 自动化配置。

返回模块首页：[03 - GDB 源码级与远程调试](../README.md)
