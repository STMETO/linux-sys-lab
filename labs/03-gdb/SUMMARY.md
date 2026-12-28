# 模块 03 知识总览与核心概念词典 —— GDB 源码级、底层机制与远程调试全图谱

> **用途**：按 **实验 01 → 实验 08 的学习顺序** 与 **概念由浅入深的依赖顺序**，系统梳理本模块出现过的所有核心名称、底层机制、寄存器约定与高频排障命令，方便通读复盘与日常速查。
>
> **返回模块首页**：[03 - GDB 源码级与远程调试](README.md)

---

## 全模块知识全景图

这八个实验串联起了一套完整的 Linux 系统级调试能力：**从在本机源码行上按暂停键，一直下沉到栈帧、裸内存、硬件调试寄存器、内核 Core 快照、多线程互斥锁内部结构、`-O2` 机器指令与跨架构远程开发板。**

```mermaid
flowchart TD
    S1["01 · 会话与断点底层：ptrace/waitpid、-g DWARF、设置 vs 插入断点、0xcc (int3)"] --> S2["02 · 单步与调用栈：next/step/until/finish、TUI、bt/frame/up/down、saved rip 与 CFI"]
    S2 --> S3["03 · 数据与裸内存：print 格式化、*ptr@N 切片、ptype /o 对齐空洞、x/ 小端序、set var/call"]
    S3 --> S4["04 · 条件与观察点：break if/ignore、commands 自动探针、watch/rwatch/awatch、DR0~DR3"]
    S4 --> S5["05 · 信号与 Core Dump：info signals/handle、catch、$_siginfo、靶机 core + .debug 还原、gcore"]
    S5 --> S6["06 · 多线程与死锁：gdb -p/detach、LWP、t a a bt、__data.__owner 实锤死锁、scheduler-locking"]
    S6 --> S7["07 · 汇编与 -O2 优化：四大优化、optimized out/@entry、disas /s、ABI 寄存器、si/ni、.gdbinit"]
    S7 --> S8["08 · 远程与跨架构：gdbserver 双端分离、RSP 报文、--attach 热调、gdb-multiarch、ARM64 与 sysroot"]

    style S1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style S2 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style S3 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S4 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S5 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S6 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S7 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style S8 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

---

## 一、GDB 运行机制与软件断点底层（对应 [实验 01](01-first-session-and-breakpoints/)）

### 1.1 `Inferior`（被调试进程）
- **是什么**：GDB 对被调试目标进程的统称（例如退出提示 `[Inferior 1 (process 1234) exited normally]`）。同一个 GDB 会话甚至可以同时管理多个 Inferior。

### 1.2 `ptrace()` 与 `waitpid()` 双系统调用协作
- **`ptrace()`**：Linux 内核提供的进程追踪系统调用。GDB 靠它控制目标进程恢复执行、单步执行，以及读写目标进程的寄存器与私有内存页。
- **`waitpid()`**：GDB 阻塞等待目标进程发生状态变化（如命中陷阱停下、收到信号、正常退出）。注意触发断点时，内核是让 **被调试线程进入调试停止状态（`SIGTRAP`）**，再由父进程 GDB 通过 `waitpid()` 获知该停止状态，而非直接给 GDB 进程发信号。

### 1.3 `-g`（DWARF 调试信息）vs `.symtab`（普通符号表）
- **只有 `.symtab`（未加 `-g` 但未 `strip`）**：GDB 能按函数名设断点（如 `break square_val`），但不知道机器指令对应哪一行 C 代码，也看不到局部变量名与结构体定义。
- **加上 `-g`（生成 `.debug_info` / `.debug_line` 等 DWARF 节）**：建立起“机器指令地址 ↔ 源码文件:行号”和“栈/寄存器位置 ↔ 变量名与类型”的映射。

### 1.4 设置断点 vs 插入断点，以及 `int3`（`0xcc`）陷阱机制
- **设置断点（敲 `break` 时）**：仅在 GDB 自身的断点表里记录位置、编号、状态，**不会立即修改目标进程内存**（此时目标进程甚至可能尚未 `run` 创建）。
- **插入断点（恢复运行前）**：默认模式下（`always-inserted = off`），当执行 `run` 或 `continue` 即将恢复目标线程前，GDB 保存目标指令首字节，通过 `ptrace()` 将内存中该字节改写为 x86-64 的 1 字节断点陷阱指令 **`0xcc`（`int3`）**。
- **触发与恢复闭环**：CPU 执行到 `0xcc` 触发断点异常（此时 `RIP` 已走过这 1 字节） → 内核暂停目标线程并通过 `waitpid()` 通知 GDB → GDB 把原字节写回内存，并将 `RIP` 回退 1 字节重新对准原指令。（注：修改仅发生在 RAM 写时复制私有页，绝不会改动磁盘上的可执行文件。）

### 1.5 `tbreak`、`hbreak` 与 `ASLR`（地址空间布局随机化）
- **`tbreak`（临时断点）**：`Disp` 属性为 `del`，命中一次后自动删除（`start` 命令本质就是 `tbreak main` + `run`）。
- **`hbreak`（硬件断点）**：不改写代码内存，直接把目标指令地址写入 CPU 调试寄存器，专用于调试嵌入式只读 ROM / Flash 中的固件（硬件槽位有限，x86-64 通常最多 4 个）。
- **`disable-randomization`（ASLR 开关）**：GDB 默认开启 `set disable-randomization on`，尝试固定每次调试时的 PIE/动态库加载基址以便复现问题；在部分受限容器内可能因权限不足关闭失败，此时每次运行的实际高地址前缀会随机变化，但页内偏移规律不变。

---

## 二、单步执行控制与调用栈帧结构（对应 [实验 02](02-stepping-and-call-stack/)）

### 2.1 源码级单步四剑客：`next`、`step`、`until`、`finish`
- **`next`（`n`）**：跨过当前源码行（遇到函数调用将其整体执行完，不进入内部；但若函数内部有启用的断点仍会停下）。
- **`step`（`s`）**：步入当前行调用的函数内部（默认若目标库函数如 `printf` 没有 `-g` 调试信息会自动跳过）。
- **`until <行号>`（`u <行号>`）**：一键跑完重复循环，直接停在当前函数循环后的指定行（不带行号直接敲 `until` 只会跑到“当前栈帧中行号大于当前行的第一处位置”，若还没出循环体就会停在循环下半截，因此推荐显式带行号）。
- **`finish`（`fin`）**：把当前函数剩余部分跑完，在刚刚返回调用点的位置停下，并自动从返回值寄存器读出结果打印 `Value returned is $N = ...`。

### 2.2 `TUI`（Text User Interface，终端分屏界面）
- **是什么**：GDB 内置的终端可视化多窗格模式。常用 `layout src`（源码 + 命令）、`layout split`（源码 + 汇编 + 命令）、`layout regs`（寄存器高亮 + 源码/汇编 + 命令）。
- **必记快捷键**：**`Ctrl+X` 再按 `A`**（进入或退出 TUI）、**`Ctrl+P` / `Ctrl+N`**（在 TUI 中翻看上/下一条历史命令）、**`Ctrl+L`**（程序输出冲乱屏幕时强制刷新重绘）。

### 2.3 调用栈（Call Stack）、栈帧编号与 `saved rip`
- **栈生长方向与编号**：Linux 用户栈从高地址向低地址生长。`bt`（`backtrace`）中 **`#0` 永远是当前正在执行的最内层函数**（栈地址最低），编号越大代表调用得越早。
- **为什么 `#0` 没有地址前缀而 `#1 ~ #N` 有？** `#0` 若刚好停在源码行起始指令处无需额外标偏移；而上层调用帧 `#1 ~ #N` 正停在 `call` 子函数尚未完全结束的语句中间，前面显示的十六进制地址正是压在栈里的 **返回地址（`saved rip`）**。
- **`bt full`**：在打印调用链的同时，把每一层栈帧里的所有局部变量一并列出（注意：尚未执行到赋值语句的上层局部变量会显示栈内未初始化残留值）。

### 2.4 `up` / `down` / `frame <N>` 与栈展开机制（DWARF CFI）
- **只切视角不改执行点**：`up`（向调用者走，帧号 `+1`）、`down`（向被调用者走，帧号 `-1`）、`frame N` 仅切换 GDB 当前查看局部变量的作用域视角，**绝不会改变 CPU 的 `RIP`**；一旦敲 `next` 或 `finish`，依然从 `#0` 继续执行。
- **`CFA`（Canonical Frame Address）与 `.eh_frame`**：`info frame` 中的 `frame at 0x...` 即本帧基准地址（调用前上一帧的 `RSP`）。现代 x86-64 GDB 主要依靠 ELF 中的 **`.eh_frame`（DWARF Call Frame Information）** 配合 `RBP` 逐层向上还原出 `saved rip` 和每层栈帧边界，即便 `-O2` 省略了 `RBP` 也能正常 `bt`。

---

## 三、结构体对齐、裸内存小端序与动态验证（对应 [实验 03](03-inspect-data-and-memory/)）

### 3.1 `print` 格式化与指针数组切片 `*ptr@N`
- **进制格式化**：`p/x`（十六进制）、`p/t`（二进制，查标志位极好用）、`p/d`（有符号十进制）、`p/u`（无符号十进制）、`p/c`（字符）、`p/s`（字符串）。
- **人工数组切片 `*ptr@N`**：当函数只拿到退化后的指针（如 `int *samples`）时，`p samples` 只看得到地址，`p *samples` 只看得到第 0 个元素；写成 **`p *samples@6`** 即可连续打印 6 个元素，写成 `p samples[2]@4` 可从下标 2 起切出 4 个元素。

### 3.2 `whatis`、`ptype` 与 `ptype /o`（结构体对齐空洞）
- **`whatis expr`**：只显示表达式最表层的类型名（不展开 `typedef`）。
- **`ptype Type`**：展开结构体完整字段定义。
- **`ptype /o Type`**：在每个字段左侧精确打出 **`/* 字节偏移 | 字段大小 */`** 以及编译器为满足自然对齐要求插入的填充空洞（如 `/* XXX 3-byte hole */`），一眼算清为什么 `sizeof(struct)` 大于各字段大小之和。

### 3.3 `display`（自动显示表达式）
- **是什么**：挂载后，每次程序在断点或单步暂停时自动求值打印（如循环里 `display i`，汇编单步里 **`display/i $pc`**）。用 `info display` 查看，用 `undisplay <编号>` 删除。

### 3.4 `x/<N><F><U> <地址>` 裸内存查看与小端字节序（Little-Endian）
- **语法拆解**：`N` = 单元个数；`F` = 显示格式（`x/d/u/t/c/s/i`）；`U` = 单元宽度（**`b`** 1 字节、**`h`** 2 字节、**`w`** 4 字节、**`g`** 8 字节）。
- **小端字节序（Little-Endian）**：x86-64 与常见 Linux ARM64 均采用小端序——**数值的低位字节存放在低内存地址，高位字节存放在高内存地址**。因此 32 位魔数 `0x12345678` 用单字节 `x/4xb` 查看时排列为 `0x78 0x56 0x34 0x12`，而用 4 字节字 `x/1xw` 读取时 CPU/GDB 自动按小端拼回 `0x12345678`。

### 3.5 `set var` 与 `call` 现场假设验证
- **`set var <变量> = <值>`**：直接通过 `ptrace()` 改写运行中进程的内存或寄存器值（之所以加 `var`，是为了防止 C 变量名如 `width` 与 GDB 自身的 `set width` 配置项重名冲突）。
- **`call <函数(参数)>`**：在暂停现场让目标进程真实执行一次指定函数并拿到返回值（注意：若该函数修改了全局状态、分配内存或触发异常，会真实改变当前调试进程现场）。

---

## 四、条件拦截、自动化脚本与硬件观察点（对应 [实验 04](04-conditional-breaks-and-watchpoints/)）

### 4.1 条件断点（`break ... if` / `condition`）与忽略计数（`ignore`）
- **条件断点**：每次执行到该地址时由 GDB 计算条件表达式，仅当结果为真时才停下交还提示符（`already hit` 只统计条件为真停下的次数；注意条件变量在该行之前必须已完成初始化）。已设断点可用 `condition <N> <新条件>` 修改，或 `condition <N>` 清空条件。
- **`ignore <N> <次数>`**：无条件跳过接下来的 K 次命中，第 `K+1` 次才停下。

### 4.2 `commands`（断点自动化命令脚本）
- **是什么**：给断点绑定命中后自动执行的一组 GDB 命令（以 `end` 结尾）。经典无侵入日志模板：**第一行写 `silent`**（屏蔽默认命中断点提示防刷屏）→ **`printf "..."`**（GDB 内置格式化输出）→ **`continue`**（自动放行），无需改一行源码或重编译即可拉出运行轨迹。

### 4.3 数据观察点：`watch`、`rwatch`、`awatch` 与“停在下一行”现象
- **核心区别**：普通断点盯 **指令地址**；观察点盯 **数据内存地址**，专治“完全不知道哪行代码改坏了变量（如数组越界踩内存）”。
  - **`watch expr`**：内存被写入且 **值发生变化** 时暂停，自动打印 `Old value` 与 `New value`；
  - **`rwatch expr`**：内存被 **读取** 时暂停；
  - **`awatch expr`**：内存被 **读或写**（哪怕写入相同的值）时均暂停。
- **为什么停住时显示的是作案语句的下一行？** 数据观察点属于执行后陷阱——写内存指令 **执行完毕** 改掉数值后才触发异常，此时 `RIP` 已指向下一条指令，因此真正改写内存的凶手是停住位置的 **前一条语句**。

### 4.4 `watch expr` vs `watch -l expr`（`-location`），以及硬件 vs 软件观察点
- **加不加 `-l`**：普通 `watch local_var` 绑定作用域，函数一返回就自动删除；**`watch -l expr`** 先算出目标固定内存地址并死盯该地址本身，不受离开函数或指针改指向影响（排查堆内存越界与 Use-After-Free 首选）。
- **硬件观察点（`hw watchpoint`）vs 软件观察点（`watchpoint`）**：
  - **硬件观察点**：借助 CPU 调试地址寄存器（x86-64 为 **`DR0 ~ DR3`**，最多 4 个槽位，单槽最大 8 字节），由硬件访存单元实时比对，**程序几乎全速运行**；
  - **软件观察点**：硬件槽位耗尽或监控范围过大时退化而成，GDB 只能 **逐条机器指令单步执行** 并每步比对内存，速度会慢数百至上千倍。

---

## 五、信号机制、Core Dump 事后分析与 `gcore`（对应 [实验 05](05-signals-and-core-dump/)）

### 5.1 信号三开关：`info signals` 与 `handle`
- **工作原理**：调试期间发给进程的所有信号都会先由内核通知 GDB，按三个布尔开关决策：
  - **`Stop`**：收到该信号是否暂停进 `(gdb)`；
  - **`Print`**：是否在终端打印信号接收提示；
  - **`Pass`（Pass to program）**：恢复运行后是否把信号转交给被调试程序自己的处理函数。
- **放行正常业务信号**：如服务用 `SIGUSR1` 热重载配置，应执行 **`handle SIGUSR1 nostop noprint pass`**（切勿误设为 `nopass`，否则信号会被 GDB 吞掉导致业务逻辑失效）。

### 5.2 `Catchpoint`（捕获点）与 `$_siginfo`
- **`catch`**：专门按系统事件暂停（区别于按指令停的 `break` 和按内存停的 `watch`），常见如 `catch signal SIGUSR1`、`catch syscall write`（系统调用进入与返回各停一次）。
- **`$_siginfo`**：GDB 内置结构体变量（对应内核 `siginfo_t`）。捕获到 `SIGSEGV`（`si_signo = 11`）时，查看 **`print $_siginfo._sifields._sigfault.si_addr`** 即可拿到触发段错误的具体非法内存地址（如 `0x0` 或极小偏移直接实锤空指针解引用）。

### 5.3 `Core Dump`（核心转储）、`ulimit -c` 与 `core_pattern`
- **是什么**：进程因致命信号崩溃瞬间，由 Linux 内核生成的 **`ET_CORE` 类型 ELF 文件**，完整封存了崩溃那一刻各线程的 CPU 寄存器、用户栈、堆与全局变量内存页快照。
- **开启两要素**：
  1. 进程资源限制：**`ulimit -c unlimited`**（默认通常为 `0` 禁止落盘）；
  2. 内核落盘规则：**`/proc/sys/kernel/core_pattern`**（如 `/tmp/core.%e.%p`，注意容器环境共享宿主机内核，若被宿主机 `|管道程序` 接管则需在独立内核的 `lab-vm` 靶机或真实机器配置）。

### 5.4 `strip` 发布版 + `core` + `.debug` 离线拼接与 `gcore`
- **事后还原原理**：裸 `strip` 发布版配合 `core` 只能看到十六进制地址与 `?? ()`；用 **`symbol-file ./app.debug`**（须确保 `Build ID` 完全一致）装入归档的 DWARF 调试文件后，GDB 将 Core 里的寄存器/内存数据与 `.debug` 里的符号/行号/类型拼合，离线还原出完整 `bt full` 现场。
- **`gcore` / `generate-core-file`**：在 **不杀死运行中服务** 的前提下，短暂用 `ptrace` 拍下一份活体 Core 快照并立即 `detach` 恢复服务运行，适合排查线上假死或内存异常。

---

## 六、多线程并发、AB-BA 死锁与在线附着（对应 [实验 06](06-threads-and-deadlock/)）

### 6.1 `LWP`（轻量级进程）与 `pthread_setname_np()`
- **`LWP`（Lightweight Process）**：Linux 内核把每个用户态线程都看作一个独立的内核调度实体，`info threads` 里显示的 `(LWP 371447)` 就是该线程在内核中的真实线程 ID（`TID`），也是互斥锁记录持有者的唯一标识。
- **线程命名**：代码里用 `pthread_setname_np(pthread_self(), "worker_ab")` 起名（上限 15 字符）后，`info threads`、`top -H` 与 `perf` 均直接显示业务名。

### 6.2 `gdb -p <PID>` 在线附着与多线程全局扫描
- **`gdb -p <PID>`（或 `attach <PID>`）与 `detach`**：切入正在运行的进程（自动暂停所有线程）；诊断完毕后务必先执行 **`detach`** 安全脱离让原服务继续跑（普通用户若遇 `Operation not permitted` 需检查 `kernel.yama.ptrace_scope`）。
- **`info threads` 与 `thread <N>`**：查看所有线程列表（前导 `*` 表示当前选中线程），用 GDB 短序号切换观察线程。
- **`thread apply all bt`（简写 `t a a bt`）**：一口气打印全部线程的完整调用栈——排查程序卡死不退出的第一起手式。

### 6.3 `pthread_mutex_t` 内部 `__data.__owner` 实锤死锁
- **关键字段**（Linux glibc NPTL）：
  - **`__data.__lock`**：`0` 空闲，`1` 已加锁无等待者，**`2` 已加锁且有线程正阻塞在内核 `futex` 队列苦等**；
  - **`__data.__owner`**：**当前持有该互斥锁的线程 `LWP` 编号**。
- **AB-BA 死锁闭环判定**：线程 X（`LWP_X`）栈顶停在 `futex_wait` 等锁 B，而 `lock_b.__data.__owner == LWP_Y`；同时线程 Y（`LWP_Y`）停在等锁 A，且 `lock_a.__data.__owner == LWP_X`——闭环实锤。根治方法是强制统一全局加锁顺序。

### 6.4 `scheduler-locking` 与线程专属断点
- **`set scheduler-locking <模式>`**：防止单步调试一个线程时被其他并发线程抢走焦点或篡改共享现场：
  - `off` / `replay`（默认）：正常执行时所有线程自由并发；
  - **`step`（日常推荐）**：`next`/`step` 单步时冻结其他线程，`continue` 时全员放行；
  - `on`：单步与 `continue` 都只跑当前线程（**警惕自锁坑**：若当前线程尝试获取已被冻结线程持有的锁会直接卡死，需按 `Ctrl+C` 并切回 `off` 脱困）。
- **线程专属断点**：`break <位置> thread <N>`，仅当指定序号线程经过该位置时才暂停。

---

## 七、`-O2` 编译优化、汇编/寄存器级调试与 `.gdbinit`（对应 [实验 07](07-asm-optimization-and-gdbinit/)）

### 7.1 GDB 源码视图还原原理与 `-O2` 四大优化
- **还原原理**：`-g` 与 `-O2` 互不冲突；CPU 只执行 `.text` 机器指令并修改寄存器/内存，GDB 依靠 DWARF 调试信息将机器现场反向翻译成源码行和变量。
- **`-O2` 四大改变调试视图的优化**：
  1. **省略传统栈帧与多余栈读写**：参数与局部变量尽量只留寄存器，不再往返读写栈内存（甚至省去 `push %rbp`）；
  2. **常量折叠与变量消除**：编译期可算出的值直接变成立即数，中间变量彻底无运行期实体；
  3. **函数内联（Inlining）**：短小函数直接原地展开，消除 `call`/`ret` 与独立栈帧（有 DWARF 时 GDB 仍能还原逻辑帧，但若 `static` 函数完全内联无独立实体，则无法直接按名挂载 eBPF `uprobe`）；
  4. **指令重排**：互不依赖的语句对应的机器指令交叉重排，导致 `next` 时源码行号来回跳跃。

### 7.2 `<optimized out>`、`@entry` 与 `disassemble /s`
- **`<optimized out>`**：仅代表 **当前指令位置无法还原该变量值**（可能尚未计算、寄存器已被复用、或变量被彻底消除，连寄存器里也未必存在），绝不代表程序出错。
- **`param@entry`**：GDB 借助 DWARF 调用点（Call Site）信息与上层栈现场推导出的“刚进入函数时的初始入参值”（并非进函数时自动拷贝快照，不保证总能恢复）。
- **`disassemble /s <函数>`**：严格按真实机器指令地址递增顺序输出并穿插源码来源，**替代官方已弃用的 `disassemble /m`**（`/m` 在内联与重排下易遗漏指令）。可用 `set disassembly-flavor intel` 切换 Intel / AT&T 语法。

### 7.3 函数调用边界、`break *func` 与指令级单步（`si` / `ni`）
- **x86-64 System V ABI 调用约定**：前 6 个整数/指针参数依次走 **`$rdi, $rsi, $rdx, $rcx, $r8, $r9`**（低 32 位为 `$edi, $esi, $edx, $ecx, $r8d, $r9d`），返回值走 **`$rax` / `$eax`**，下一条指令地址为 **`$rip`**（跨架构别名 `$pc`）。
- **抓住调用边界**：参数寄存器仅在刚进入函数或即将执行 `call` 时才保证保存着约定入参。**`break *func`** 精准停在函数第一条机器指令（不跳过序言）；停在 `call` 指令处时，**`stepi`（`si`）** 进入子函数第一条指令，**`nexti`（`ni`）** 整条跨过子函数直接停在下一条指令读 `$eax` 返回值（配合 **`display/i $pc`** 自动显示下一条机器指令）。

### 7.4 `.gdbinit`、`define` 自定义命令与 `auto-load safe-path`
- **自动化配置**：`~/.gdbinit` 全局自动生效；`gdb -x script.gdb` 按需加载项目调试脚本；`define <命令名> ... end` 可封装高频操作（通过 `$arg0`、`$arg1` 接收参数，用 `document ... end` 编写 `help` 文档）。当前工作目录 `.gdbinit` 需在 `~/.gdbinit` 中配置 `add-auto-load-safe-path` 放行。

---

## 八、`gdbserver` 远程调试与 ARM64 跨架构配置（对应 [实验 08](08-remote-gdbserver-and-arm64/)）

### 8.1 双端分离架构与 `RSP`（Remote Serial Protocol）
- **分工**：靶机 / 开发板只跑几百 KB 的 **`gdbserver`** + **`strip` 瘦身程序**（`gdbserver` 完全不解析源码与 DWARF，仅做 `ptrace` 读写代理）；开发机运行 **`gdb` / `gdb-multiarch`** 并加载带 `-g` 的完整程序（须同一次构建、`Build ID` 一致）。
- **RSP 报文**：双端通过 TCP 或串口收发 ASCII 十六进制报文（可用 `set debug remote 1` 观察，如 `$m地址,长度#校验` 读内存、`$Z0,地址,长度` 写软件断点）。

### 8.2 `target remote`、`--attach` 与 `extended-remote`
- **从头启动**：靶机 `gdbserver :1234 ./app_strip`，Host `target remote <IP>:1234`。刚连上时进程已由 `gdbserver` 创建并停在动态加载器 `ld.so` 入口，**设好断点后应敲 `continue` 而非 `run`**。
- **在线附着热调**：靶机 `gdbserver --attach :1234 <PID>`，Host 连上诊断或 `set var` 热调后务必执行 **`detach`** 无损放行原服务。
- **多进程重跑模式**：靶机 `gdbserver --multi :1234` 配合 Host `target extended-remote` 可支持从 Host 端多次执行 `run`。

### 8.3 `gdb-multiarch`、`ARM64 (AAPCS64)` 与 `set sysroot`
- **`gdb-multiarch`**：普通 x86 `gdb` 不含 ARM64 解码器（会把 4 字节定长 ARM64 指令错解成乱码）；跨架构调试必须使用 `gdb-multiarch`。
- **`x86-64` vs `ARM64` 速记**：ARM64 指令定长 4 字节；前 8 个整数/指针参数走 **`X0 ~ X7`（`W0 ~ W7`）**，返回值走 **`X0 / W0`**；栈顶 `SP`、帧指针 `X29 (FP)`、`bl` 调用返回地址存入链接寄存器 **`X30 (LR)`**；软件断点指令为 4 字节 **`brk #0`**。
- **`set sysroot` 与 `set solib-search-path`**：`set sysroot <目标板根文件系统镜像目录>` 让 Host GDB 直接从本地高速读取目标架构匹配的 `libc.so.6` 等系统库（避免误读宿主机库或经慢速网络远程拉取）；自编业务动态库目录用 `set solib-search-path` 补充指定。

---

## 九、12 组最易混淆概念速查对比表

| 容易混淆的一组概念 | 一句话核心区别 |
|---|---|
| **`ptrace()` vs `waitpid()`** | `ptrace()` 负责主动控制和读写目标进程；`waitpid()` 负责等待目标进程进入 `SIGTRAP` 等停止状态 |
| **设置断点 vs 插入断点** | 敲 `break` 只记入 GDB 断点表；恢复运行前才经 `ptrace` 把目标内存首字节改写为 `0xcc`（`int3`） |
| **`disable` vs `delete`** | `disable` 仅把开关置 `n` 保留编号与条件；`delete` 彻底销毁断点 |
| **`next` / `step` vs `nexti` / `stepi`** | 前两者按 **C 源码行** 步过/步入；后两者（`ni` / `si`）按 **单条机器指令** 步过/步入 |
| **`up` / `down` / `frame` vs 执行点 `RIP`** | 切栈帧只改变 GDB 查看局部变量的 **观察视角**，CPU 真实执行点永远在 `#0` |
| **`break func` vs `break *func`** | `break func` 可能跳过函数开头序言；`break *func` 精准停在第一条机器指令（读入口参数寄存器最稳） |
| **`watch expr` vs `watch -l expr`** | `watch expr` 随局部变量离开作用域自动失效；`watch -l` 死盯计算出的固定内存地址不动 |
| **硬件观察点 vs 软件观察点** | 硬件靠 CPU `DR0~DR3` 寄存器全速监控（最多 4 个）；软件靠逐指令单步比对（慢数百上千倍） |
| **`handle pass` vs `handle nopass`** | `pass` 暂停放行后把信号转交程序处理函数；`nopass` 直接吞掉信号，程序完全收不到 |
| **`disassemble /s` vs `disassemble /m`** | `/s` 按真实指令地址顺序输出并标注源码（官方推荐）；`/m` 已弃用，在内联与重排下会漏指令 |
| **`scheduler-locking step` vs `on`** | `step` 仅在单步时锁住其他线程、`continue` 放开；`on` 全程锁死其他线程（抢锁易自锁） |
| **`target remote` vs `target extended-remote`** | `remote` 连接已拉起的单进程（用 `continue`）；`extended-remote` 连 `--multi` 服务（支持多次 `run`） |

---

## 十、全模块排障实战检索表（遇到问题怎么选命令？）

| 你当前遇到的实际问题 | 首选 GDB 命令组合 |
|---|---|
| 停在赋值行 `print` 看到乱码值 | 该行第一条指令尚未执行完，先敲一次 `next` 再 `print` |
| 进了 1000 次循环不想狂按 `next` | `until <循环结束后的行号>`；或直接 `break <指定行> if i == 735` |
| 不小心 `step` 钻进了不想看的函数 | 直接敲 `finish` 跑完该函数回到调用处并顺便拿到返回值 |
| 函数里只有指针 `int *p`，想一次看 16 个元素 | `print *p@16`（或裸内存 `x/16dw p`） |
| 结构体 `sizeof` 对不上、想查填充字节和偏移 | `ptype /o <结构体名>`，配合 `x/32xb <指针>` 核对小端原始字节 |
| 不想改代码加 `printf` 重编译，想拉出循环轨迹 | `break <行> if <条件>` + `commands`（`silent` → `printf ...` → `continue` → `end`） |
| 变量不知被谁越界偷偷改坏了，找不到赋值代码 | 先 `start` 初始化后，执行 `watch <变量>`（或 `watch -l *ptr`）直接抓作案现场上一行 |
| 业务信号 `SIGUSR1` / `SIGPIPE` 老打断调试 | `handle SIGUSR1 nostop noprint pass` |
| 线上 `strip` 程序崩溃留下 `core` 文件 | `gdb -q ./app_release core` → `symbol-file ./app.debug` → `bt full` + `$_siginfo` |
| 线上服务卡死没崩，不能杀进程重启 | 抓快照：`gcore -o live.core <PID>`；或现场附着：`gdb -p <PID>` → `t a a bt` → `detach` |
| 多线程疑似互斥锁死锁，想实锤谁占着锁 | `info threads` 记下 `LWP` → `t a a bt` 看谁在等哪把锁 → `p lock.__data.__owner` 对号入座 |
| `-O2` 优化下变量全是 `<optimized out>` | `disas /s <函数>` 找调用边界 → `b *<函数>` 或 `b *<call指令地址>` → `display/i $pc` + 读 ABI 寄存器（`$rdi/$rsi/$eax`）+ `si`/`ni` |
| 开发板只有 `strip` 程序和 `gdbserver`（含 ARM64） | 板端 `gdbserver :1234 ./app_strip`；开发机 `gdb-multiarch ./app_full` → `set sysroot <路径>` → `target remote <IP>:1234` → `b ...` → `continue` |
