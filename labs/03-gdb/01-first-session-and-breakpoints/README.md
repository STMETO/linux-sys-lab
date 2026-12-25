# 实验 01：第一次 GDB 会话、断点管理与 `int3` 底层原理

> **目标**：完成从启动、传参运行、多方式设断点到禁用/删除断点的完整 GDB 入门工作流；看清断点停在源码行时的执行状态，并理解软件断点在 CPU、内核与 GDB 之间究竟如何配合生效。
>
> **预计耗时**：30 ~ 45 分钟
>
> **前置知识**：[模块 01：Makefile 编译与 `-g`](../../01-build-systems/01-make-mental-model/)、[模块 02：ELF 调试信息与符号表](../../02-elf-and-linking/06-debuginfo-strip-and-addr2line/)

---

## 一、为什么需要GDB？

假设你刚写完一个传感器采样能量统计程序 `sensor_app`：它依次读取几组采样值（`2、4、6、8`），先做一次上限为 `6` 的限幅滤波，再求平方累加。

如果某次总能量算得不对，你最自然的想法可能是往代码里插几行 `printf()` 看中间值——改完编译、跑一遍、没看全再加两行、修完还得把 `printf()` 删干净。

GDB（GNU Debugger）相当于给运行中的程序装了一个 **暂停键**：不用改一行代码、不用重新编译，就能让程序在任意一行停下来，直接查看此时此刻每个变量的值。

在 Linux 底层，GDB 靠两个核心系统调用配合工作：

| 系统调用                | 作用                                                 |
| ----------------------- | ---------------------------------------------------- |
| **`ptrace()`**  | 控制被调试进程（恢复运行、读写寄存器和内存等）       |
| **`waitpid()`** | 等待并获取被调试进程的状态变化（例如何时因断点停下） |

```mermaid
flowchart LR
    USER["你在终端敲命令"] --> GDB["GDB 进程（调试器）"]
    GDB -->|"ptrace() 控制与读写 / waitpid() 等停止状态"| KERNEL["Linux 内核"]
    KERNEL -->|"调度运行 / 暂停线程"| APP["sensor_app（被调试进程）"]

    style GDB fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style KERNEL fill:#fef3c7,stroke:#d97706,color:#78350f
    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 1.1 先把实验程序编出来跑一遍

进入本实验目录并编译：

```bash
cd /home/debug-learning-lab/labs/03-gdb/01-first-session-and-breakpoints
make
```

本实验拆成了两个 `.c` 文件，先快速看一遍核心代码与关键行号，后面每条断点命令为什么选这个位置就一目了然：

**[math_ops.c](math_ops.c)（核心计算函数）**：

```c
 4  int filter_sample(int raw, int max_limit)
 5  {
 6      if (raw < 0) { return 0; }          // 负数归零
 9      if (raw > max_limit) { return max_limit; }  // 超过上限就截断
12      return raw;
13  }
16  int square_val(int x)
17  {
18      int result = x * x;                 // 后面跨文件设断点：break math_ops.c:18
19      return result;
20  }
```

**[main.c](main.c)（主流程与循环）**：

```c
 8      int count = 4;                      // 默认处理 4 组采样（break main 会停在这里）
 9      if (argc >= 2) { ... count = arg_val; }  // 支持通过命令行参数修改组数
16      int total_energy = 0;
18      for (int i = 1; i <= count; i++) {
19          int raw = i * 2;                // 依次生成 2, 4, 6, 8...
20          int filtered = filter_sample(raw, 6); // 上限 6 限幅（后面设断点：break 20）
21          int sq = square_val(filtered);  // 计算平方
22          total_energy += sq;             // 累加总能量
24          printf("step %d: raw=%d, filtered=%d, sq=%d, total=%d\n", ...);
26      }
```

整个程序的数据流很直白：`main()` 每次循环生成 `raw = i * 2` → 调用 `filter_sample(raw, 6)` 做上限为 6 的限幅 → 调用 `square_val(filtered)` 求平方 → 累加进 `total_energy`。

先在终端直接跑一遍，记住正常输出：

```bash
./sensor_app
./sensor_app 6
```

输出：

```text
step 1: raw=2, filtered=2, sq=4, total=4
step 2: raw=4, filtered=4, sq=16, total=20
step 3: raw=6, filtered=6, sq=36, total=56
step 4: raw=8, filtered=6, sq=36, total=92
final total_energy (count=4) = 92

step 1: raw=2, filtered=2, sq=4, total=4
...
final total_energy (count=6) = 164
```

---

## 二、第一次启动 GDB、传参与 `-g` 的作用

### 2.1 启动、运行、传参、退出

用 `-q`（quiet）启动 GDB 可以跳过开头的版权信息，直接进入 `(gdb)` 提示符：

```bash
gdb -q ./sensor_app
```

在 `(gdb)` 中依次输入下面三条命令：

```text
(gdb) run
Starting program: .../sensor_app
...
final total_energy (count=4) = 92
[Inferior 1 (process ...) exited normally]

(gdb) run 6
...
final total_energy (count=6) = 164
[Inferior 1 (process ...) exited normally]

(gdb) quit
```

看懂这几行输出：

- `Starting program: .../sensor_app`：GDB 真正拉起了被调试进程；
- `final total_energy (count=4) = 92`：程序自身 `printf` 打印出来的标准输出；
- `[Inferior 1 (process ...) exited normally]`：GDB 把被调试的目标进程称为 **Inferior**（1 号进程），括号里是它的操作系统 PID，`exited normally` 表示程序以退出码 `0` 正常结束。
- **传参运行**：`run 6` 等价于终端执行 `./sensor_app 6`；之后再单独敲 `run` 会自动沿用上一次的参数。

### 2.2 编译时为什么要加 `-g -O0`？

[Makefile](Makefile) 顺手编了一个不带 `-g` 的对照程序 `sensor_nodebug`。对比两者的体积，再在 `sensor_nodebug` 上试试按源码行号设断点：

```bash
ls -lh sensor_app sensor_nodebug
gdb -q ./sensor_nodebug
```

```text
Reading symbols from ./sensor_nodebug...
(No debugging symbols found in ./sensor_nodebug)

(gdb) break main.c:18
No symbol table is loaded.  Use the "file" command.
Make breakpoint pending on future shared library load? (y or [n]) n

(gdb) break square_val
Breakpoint 1 at 0x127d

(gdb) quit
```

先读懂上面那段报错输出：

- `(No debugging symbols found in ./sensor_nodebug)`：启动时 GDB 没找到 `-g` 生成的 DWARF 调试信息；
- `No symbol table is loaded.`：因此无法解析 `main.c:18` 这种“源码文件 + 行号”的写法；
- `Make breakpoint pending on future shared library load? (y or [n])`：GDB 问你“当前找不到这个位置，要不要先挂起等以后动态库加载了再试？”，这里直接输 `n` 取消即可；
- `Breakpoint 1 at 0x127d`：按函数名设断点时，只给出了指令地址 `0x127d`，后面**没有** `file ..., line ...` 源码位置。

联系 [模块 02 实验 06](../../02-elf-and-linking/06-debuginfo-strip-and-addr2line/) 就能立刻明白背后的原因：

- **`-g`** 会写入 DWARF 调试信息（`.debug_line` / `.debug_info`）；缺少它，GDB 无法把 `main.c:18` 对应到机器指令地址，也看不到源码与局部变量名。
- **`sensor_nodebug` 未经过 `strip`**，还保留着 `.symtab` 普通符号表，所以 `break square_val` 仍能按函数名停在地址 `0x127d`，但看不到对应的 C 代码。
- **`-O0`** 尽量关闭编译器优化，减少指令重排或变量被优化掉带来的干扰（注意：即使 `-O0`，一行复杂 C 代码仍可能对应多条汇编指令，并非严格一一对应；`-O2` 下的调试技巧会在实验 07 展开）。

---

## 三、用四种方式设断点，并看清停在源码行时的状态

重新打开带调试信息的 `sensor_app`：

```bash
gdb -q ./sensor_app
```

### 3.1 四种最常用的设断点写法

结合第 1.1 节看过的代码行号，我们在 4 个关键位置设断点——依次观察 `main` 入口、调用滤波前、滤波函数内部和求平方函数内部：

```text
(gdb) break main                  # 方式 1：按函数名（简写 b main）
Breakpoint 1 at 0x117c: file main.c, line 8.

(gdb) break 20                    # 方式 2：按当前文件（main.c）的行号
Breakpoint 2 at 0x11c9: file main.c, line 20.

(gdb) break math_ops.c:18         # 方式 3：跨文件按 文件名:行号
Breakpoint 3 at 0x1280: file math_ops.c, line 18.

(gdb) tbreak filter_sample        # 方式 4：临时断点（命中一次后自动删除）
Temporary breakpoint 4 at 0x1256: file math_ops.c, line 6.
```

读懂这几行反馈（以第 1 条 `Breakpoint 1 at 0x117c: file main.c, line 8.` 为例）：

| 输出片段 | 含义 |
|---|---|
| `Breakpoint 1` | GDB 分配给这个断点的编号是 `1`（临时断点前缀会写成 `Temporary breakpoint 4`） |
| `at 0x117c` | 对应的机器指令地址（此时还没 `run`，显示的是 ELF 里的链接偏移地址） |
| `file main.c, line 8` | 对应 `main.c` 第 8 行。注意 `main` 定义在第 5 行，GDB 自动跳过了函数开头的建栈指令（序言），把断点落在函数体第一条可执行语句第 8 行 |

敲 `info breakpoints`（简写 `i b`）查看断点列表：

```text
(gdb) info breakpoints
Num     Type           Disp Enb Address            What
1       breakpoint     keep y   0x000000000000117c in main at main.c:8
2       breakpoint     keep y   0x00000000000011c9 in main at main.c:20
3       breakpoint     keep y   0x0000000000001280 in square_val at math_ops.c:18
4       breakpoint     del  y   0x0000000000001256 in filter_sample at math_ops.c:6
```

各列含义：

| 列名        | 含义                                                                   |
| ----------- | ---------------------------------------------------------------------- |
| `Num`     | 断点编号（禁用、启用、删除都按编号操作）                               |
| `Type`    | 类型（普通断点、硬件断点、观察点等）                                   |
| `Disp`    | 命中后处理：`keep` 保留，`del` 命中一次即自动删除                  |
| `Enb`     | 开关状态：`y` 启用，`n` 禁用                                       |
| `Address` | 断点指令地址（`run` 之前显示链接地址，`run` 之后更新为运行时地址） |
| `What`    | 对应的函数名、源码文件与行号                                           |

### 3.2 停在第 8 行时，为什么 `count` 还是乱码？

输入 `run` 启动程序：

```text
(gdb) run
Breakpoint 1, main (argc=1, argv=0x7fffffffec28) at main.c:8
8	    int count = 4;
```

每次程序在断点停住，GDB 都会固定打印这两行，拆开看每一段：

- `Breakpoint 1`：触发了 1 号断点；
- `main (argc=1, argv=0x7fffffffec28)`：当前停在 `main` 函数中，括号里直接给出了传入参数的值（没带命令行参数所以 `argc=1`，`argv` 是参数指针数组的内存地址）；
- `at main.c:8`：对应的源码位置；
- `8    int count = 4;`：行号 + 即将执行的那一行 C 代码。

此时立刻用 `print count` 查看变量 `count`：

```text
(gdb) print count
$1 = 32767
```

这里看到的是未初始化的栈残留值，而不是 `4`。再输入 `next`（简写 `n`）执行完第 8 行后看一次：

```text
(gdb) next
9	    if (argc >= 2) {

(gdb) print count
$2 = 4
```

现在变成了 `4`。在本实验的无优化（`-O0`）编译环境下，普通源码行断点通常会停在 **该行对应的第一条可执行指令之前**（实际执行位置始终以程序计数器 `PC` / `RIP` 为准——如果某一行 C 代码包含多个函数调用或子表达式，执行完其中一部分指令后，GDB 仍可能停在同一源码行上）。

> 顺手记住两个省力技巧：输出里的 `$1`、`$2` 是历史结果编号（可以直接 `print $2 + 1`）；在 `(gdb)` 里 **直接按回车** 会重复上一条命令。

---

## 四、掌控多个断点：`continue`、禁用、启用与删除

接着刚才停在第 9 行的会话继续往下跑。

### 4.1 `continue` 跳转与临时断点自动消失

```text
(gdb) continue
Breakpoint 2, main (argc=1, argv=0x7fffffffec28) at main.c:20
20	        int filtered = filter_sample(raw, 6);

(gdb) continue
Temporary breakpoint 4, filter_sample (raw=2, max_limit=6) at math_ops.c:6
6	    if (raw < 0) {
```

注意看第 2 次 `continue` 的输出：`Temporary breakpoint 4, filter_sample (raw=2, max_limit=6) at math_ops.c:6`——不用额外敲 `print`，这一行就已经告诉你此刻进入了 `filter_sample()`，且收到实参 `raw=2, max_limit=6`（正好是第 1 轮循环的数据）。

再次查看断点列表：

```text
(gdb) info breakpoints
Num     Type           Disp Enb Address            What
1       breakpoint     keep y   0x000055555555517c in main at main.c:8
	breakpoint already hit 1 time
2       breakpoint     keep y   0x00005555555551c9 in main at main.c:20
	breakpoint already hit 1 time
3       breakpoint     keep y   0x0000555555555280 in square_val at math_ops.c:18
```

可以看到三个变化：

1. **临时断点 4 已经自动消失**，适合“只想停一次确认进过该函数”的场景；
2. 断点 1、2 下方记录了命中次数（`breakpoint already hit 1 time`）；
3. 地址更新为运行时地址（如 `0x55555555517c`）。GDB 默认会尝试关闭地址随机化（ASLR），可用 `show disable-randomization` 查看状态，或用 `set disable-randomization off` 恢复随机化。不过在部分受限容器环境中，关闭随机化可能因权限不足失败（出现 `Operation not permitted` 警告），因此不要把示例里的具体十六进制地址当作固定不变的值。

继续 `continue` 命中跨文件断点 3（`math_ops.c:18`），检查参数与结果：

```text
(gdb) continue
Breakpoint 3, square_val (x=2) at math_ops.c:18
18	    int result = x * x;

(gdb) print x
$3 = 2

(gdb) next
19	    return result;

(gdb) print result
$4 = 4
```

### 4.2 暂时关闭（`disable`）vs 彻底删除（`delete`）

剩下还有 3 次循环，如果不想继续每次都停，但断点 3 之后可能还要用，可以分别试一下禁用和删除：

```text
(gdb) disable 3        # 暂时关掉断点 3，编号保留，随时可用 enable 3 恢复
(gdb) delete 2         # 永久删除断点 2（直接敲 delete 不带编号会删掉全部断点）
(gdb) info breakpoints
Num     Type           Disp Enb Address            What
1       breakpoint     keep y   0x000055555555517c in main at main.c:8
	breakpoint already hit 1 time
3       breakpoint     keep n   0x0000555555555280 in square_val at math_ops.c:18
	breakpoint already hit 1 time
```

断点 3 的 `Enb` 变成了 `n`，断点 2 已移除。输入 `continue` 让程序一口气跑完，再 `quit` 退出：

```text
(gdb) continue
step 1: raw=2, filtered=2, sq=4, total=4
...
final total_energy (count=4) = 92
[Inferior 1 (process ...) exited normally]

(gdb) quit
```

> 如果忘记编号只记得位置，也可以用 `clear math_ops.c:18` 按位置删除断点。

---

## 五、底层原理：GDB 怎么让 CPU 在断点处停下来？

程序跑起来后是 CPU 在全速执行机器指令，GDB 并没有在每行代码后面插 `if` 判断——软件断点靠的是 **在内存中临时写入一条 1 字节的陷阱指令**。

先看 `math_ops.c:18`（偏移 `0x1280`）的原始机器码：

```bash
gdb -q -batch -ex "disassemble /r square_val" ./sensor_app
```

关键输出：

```text
   0x0000000000001280 <+11>:	8b 45 ec	mov -0x14(%rbp),%eax
```

这一行反汇编输出包含四段信息：

- `0x0000000000001280`：指令在 ELF 中的地址（正好与前面 `break math_ops.c:18` 给出的 `0x1280` 一致）；
- `<+11>`：距离 `square_val` 函数入口偏移了 11 字节；
- `8b 45 ec`：参数 `/r`（raw）打印出的原始机器码字节（共 3 字节，首字节是 `0x8b`）；
- `mov -0x14(%rbp),%eax`：对应的汇编指令（从栈帧里读出参数 `x` 放进 `%eax` 寄存器）。

也就是说，地址 `0x1280` 的第一个字节原本是 **`0x8b`**。在理解断点触发过程之前，先分清两个容易混淆的时机：

- **设置断点（敲 `break` 时）**：这时甚至可能还没执行 `run`、目标进程还没创建。GDB 只是在自己的断点表里记下位置、编号、类型和启用状态，**并不会立刻去改内存**。
- **插入断点（即将恢复运行时）**：在 GDB 默认模式下（可用 `show breakpoint always-inserted` 看到默认为 `off`），直到执行 `run` 或 `continue` 即将恢复目标进程前，GDB 才保存原字节 `0x8b`，并通过 `ptrace()` 把目标进程内存中该地址的 1 字节改成 x86-64 的陷阱指令 **`0xcc`（`int3`）**；等程序停下时再把原字节恢复（也可通过 `set breakpoint always-inserted on` 改为保持插入）。

触发断点时的完整四方交互过程如下：

```mermaid
sequenceDiagram
    participant GDB as GDB
    participant Kernel as Linux 内核
    participant App as sensor_app
    participant CPU as CPU

    GDB->>Kernel: ptrace 写入 0xcc 并请求恢复执行
    Kernel->>App: 恢复目标线程运行
    App->>CPU: 执行到 0xcc (int3)
    CPU->>Kernel: 触发断点异常
    Kernel->>App: 置为调试停止状态 (SIGTRAP)
    Kernel-->>GDB: waitpid 返回 SIGTRAP 停止状态
    GDB->>Kernel: ptrace 恢复原字节 0x8b、回退 RIP 并读取现场
```

把整个闭环收尾：

1. 触发 `SIGTRAP` 的是 **被调试线程 `sensor_app`**；内核让该线程进入调试停止状态，再由父进程 GDB 通过 **`waitpid()`** 拿到它的停止状态；
2. GDB 拿回控制权后，恢复原字节 `0x8b` 并把 `RIP` 退回 1 字节重新对准 `mov -0x14(%rbp), %eax`，然后把 `(gdb)` 提示符交给你；
3. 当你再次敲 `continue` 时，GDB 先让 CPU 单步执行完原本那条指令，再把 `0xcc` 重新插回去，然后全速继续运行。

顺手记下三个延伸知识点：

- **不会改坏磁盘文件**：`ptrace()` 改写的是目标进程在 RAM 中的私有内存页（写时复制），磁盘上的 `sensor_app` 文件从未被修改。
- **跨架构差异**：ARM64（AArch64）下机制完全相同，只是把 1 字节的 `int3`（`0xcc`）换成了 4 字节的 `brk #0` 陷阱指令。
- **硬件断点（`hbreak`）**：调试嵌入式只读 Flash / ROM 中的固件时，代码段无法改写，需用 `hbreak` 借助 CPU 调试地址寄存器触发暂停（不改代码，但硬件数量有限，x86-64 上通常只有 4 个）。

---

## 六、命令速查、常见现象与动手练习

### 6.1 本节高频命令与简写

| 完整命令                               | 常用简写          | 作用                                                 |
| -------------------------------------- | ----------------- | ---------------------------------------------------- |
| `gdb -q ./app`                       | —                | 静默启动 GDB 并加载程序                              |
| `run [args...]`                      | `r [args...]`   | 启动（或重跑）程序，可附带命令行参数                 |
| `break <位置>`                       | `b <位置>`      | 设置断点（支持 `函数名`、`行号`、`文件:行号`） |
| `tbreak <位置>`                      | `tb <位置>`     | 设置临时断点（命中一次后自动删除）                   |
| `info breakpoints`                   | `i b`           | 查看断点编号、开关状态、地址与命中次数               |
| `continue`                           | `c`             | 继续运行直到下一个断点或程序结束                     |
| `next`                               | `n`             | 执行当前源码行（不进入函数内部）                     |
| `print <表达式>`                     | `p <表达式>`    | 打印变量或表达式的值                                 |
| `disable <编号>` / `enable <编号>` | `dis` / `ena` | 暂时禁用 / 重新启用指定断点                          |
| `delete [编号]` / `clear <位置>`   | `d [编号]`      | 删除指定（或全部）断点 / 按位置删断点                |
| `quit`                               | `q`             | 退出 GDB                                             |

### 6.2 新手常见 5 类现象排查

| 现象 / 报错                                                | 原因                                      | 解决方式                                                            |
| ---------------------------------------------------------- | ----------------------------------------- | ------------------------------------------------------------------- |
| `No debugging symbols found`                             | 编译时漏了 `-g`                         | 检查 Makefile，给 `gcc` 加上 `-g` 重新编译                      |
| `The program is not being run`                           | 还没 `run` 就敲了 `next` 或 `print` | 先设断点再 `run`，停下来后再单步或查看变量                        |
| 停在赋值行 `print` 看到随机值                            | 断点停在该行第一条指令之前，赋值尚未执行  | 先敲 `next` 跨过该行再 `print`                                  |
| `No source file named ...`                               | 文件名拼错，或该 `.c` 编译时未加 `-g` | 核对文件名；用 `info sources` 查看 GDB 识别的源文件               |
| `Make breakpoint pending on future shared library load?` | 函数名拼错，或函数在尚未加载的动态库中    | 检查拼写；若确实在 `dlopen` 插件里，输入 `y` 等库加载后自动生效 |

### 6.3 动手练习

1. **用 `run 6` 观察限幅过程**：启动 `gdb -q ./sensor_app`，在 `main.c:24` 设断点并执行 `run 6`，连续用 `continue` 配合 `print raw`、`print filtered`，亲眼确认当 `raw=8` 时 `filtered` 被限幅为 `6`。
2. **体验 `start` 快捷命令**：重新启动 `gdb -q ./sensor_app`，不手动敲 `break main`，直接输入 **`start`**，观察效果（`start` 等价于 `tbreak main` + `run`）。
3. **体验 ASLR 开关**：在 GDB 里依次执行 `show disable-randomization` 与 `set disable-randomization off`，再跑两次 `start` 并查看 `info breakpoints` 里的运行时地址是否发生变化。
4. **对比 `sensor_nodebug`**：用 `gdb -q ./sensor_nodebug` 试试 `info sources` 和 `break square_val` + `run`，感受缺少 DWARF 调试信息时的局限。

---

## 下一步

现在你已经能让程序停在任意位置。但真正排障时很快会遇到两个新问题：

- `next` 会直接跳过函数调用，想钻进 `filter_sample()` 内部一行行看怎么办？不小心钻进 `printf()` 库函数里怎么一键跳出来？
- 程序在多层函数嵌套深处停住时，怎么向上看清整条调用链以及每一层的局部变量？

下一节 **实验 02 · 单步执行控制、TUI 分屏与调用栈分析** 将逐一拆解。

返回模块首页：[03 - GDB 源码级与远程调试](../README.md)
