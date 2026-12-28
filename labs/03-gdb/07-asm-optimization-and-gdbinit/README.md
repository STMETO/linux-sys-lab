# 实验 07：汇编级调试、`-O2` 优化陷阱与 `.gdbinit` 效率配置

> **目标**：理解 GDB 如何结合 DWARF 调试信息与机器状态还原源码视图，彻底搞懂 `-O2` 优化（省栈帧、消除变量、函数内联、指令重排）为什么会导致 `<optimized out>` 与行号跳跃；掌握 `disassemble /s`、`info registers`、`display/i $pc`、`stepi` / `nexti`、`break *func` 在调用边界与指令层还原真实执行过程；学会用 `.gdbinit` 和自定义 `define` 命令提升日常调试效率。
>
> **预计耗时**：45 ~ 60 分钟
>
> **前置实验**：[实验 06：多线程调试、死锁排查与 `gdb -p` 现场附着](../06-threads-and-deadlock/)

---

## 一、背景、编译产物与实验代码速览

### 1.1 先把三个对照版本编出来跑一遍

前面 6 节为了聚焦基础功能，编译时都用了 `-g -O0`。但真实生产环境与嵌入式设备发布的固件几乎都开启了 **`-O2`** 优化。先明确一个重要前提：**`-g`（是否生成调试信息）与 `-O0` / `-O2`（编译优化等级）是完全独立的两组开关，可以同时开启**：

| 编译选项 | 作用 |
|---|---|
| `-g` | 在 ELF 中生成 DWARF 调试信息（`.debug_*` 节），不改变机器指令逻辑 |
| `-O0` | 关闭大部分编译优化，尽量让机器指令贴近源码结构 |
| `-Og` | 在编译优化与源码级调试体验之间取折中 |
| `-O2` / `-O3` | 开启常见生产级优化 / 更激进优化（内联、寄存器分配、指令重排等） |

进入本实验目录执行 `make`，[Makefile](Makefile) 会用同一份 [opt_demo.c](opt_demo.c) 一次编出三个版本：

```bash
cd /home/debug-learning-lab/labs/03-gdb/07-asm-optimization-and-gdbinit
make
ls -lh opt_o0 opt_o2 opt_o2_strip
./opt_o0
./opt_o2
```

- `opt_o0`（`-g -O0`）：未优化开发版；
- `opt_o2`（`-g -O2`）：开启 `-O2` 优化但保留完整 DWARF 调试信息；
- `opt_o2_strip`（`-O2` + `strip --strip-all`）：彻底剥离符号与调试信息的生产发布版（留作课后终极挑战）。

运行 `opt_o0` 与 `opt_o2`，输出结果完全一致：

```text
[batch] len=5 last_scaled=101 final=330
[main] ans=330
```

但只要用 GDB 打开 `opt_o2`，马上就会遇到三个典型问题：**变量显示 `<optimized out>`**、**敲 `next` 行号来回跳跃**、**部分小函数在汇编里直接“消失”**。当源码级调试失真时，就需要下沉到 **汇编指令、寄存器和函数调用边界** 去找真相。

### 1.2 先看懂实验代码与手算基准

开始调试前，先看一遍 [opt_demo.c](opt_demo.c) 的代码与关键行号：

```c
// ① 轻量辅助函数（未加 noinline）：-O0 下会发起 call 调用，-O2 下会被直接内联展开
 4  static int scale_unit(int v, int gain) {
 6      int doubled = v * gain;
 7      return doubled + 1;
 8  }

// ② 汇总函数（加了 noinline 保留函数调用边界，专门用来对照汇编体积和寄存器传参）
11  __attribute__((noinline))
12  static int finalize_score(int total, int bias) {
14      int adjusted = total + bias;
15      return adjusted;
16  }

// ③ 核心函数（4 个参数对应 x86-64 的 RDI / RSI / RDX / RCX 传参寄存器）
19  __attribute__((noinline))
20  int process_batch(const int *arr, int len, int gain, int bias) {
22      int sum = 0;
23      int last_scaled = 0;
24      int bonus_tag = gain * 10 + bias;
26      for (int i = 0; i < len; i++) {
27          int raw = arr[i];
28          int scaled = scale_unit(raw, gain);
29          last_scaled = scaled;
30          sum += scaled;
31      }
33      int final_val = finalize_score(sum, bonus_tag);
34      printf("[batch] len=%d last_scaled=%d final=%d\n", len, last_scaled, final_val);
35      return final_val;
36  }

// ④ main()（第 38 ~ 44 行）：传入 data[5] = {10, 20, 30, 40, 50}，调用 process_batch(data, 5, 2, 5)
```

先把这组简单的中间计算结果记在心里，后面看寄存器时一眼就能对上号：
- 5 轮循环：`raw` 依次是 `10, 20, 30, 40, 50` → 乘 `gain=2` 加 `1` 得到 `scaled` 依次是 `21, 41, 61, 81, 101` → 累加 **`sum = 305`**；
- 附加分：**`bonus_tag = 2 * 10 + 5 = 25`**；
- 最终汇总：**`finalize_score(305, 25) = 330`**。

---

## 二、为什么带了 `-g`，开了 `-O2` 还是看不到变量？

### 2.1 先搞懂 GDB 源码级视图是怎么“拼”出来的

CPU 执行程序时，**根本不认识 C 语言里的变量名和行号**——CPU 眼里只有机器指令、寄存器和内存地址。GDB 之所以能让你敲 `print sum` 和 `next`，全靠 DWARF 调试信息在中间做翻译：

```mermaid
flowchart TD
    SRC["C 源代码（opt_demo.c）"] --> GCC["GCC 编译器（-g -O2）"]
    GCC --> TEXT["机器指令（.text）"]
    GCC --> DWARF["DWARF 调试信息（.debug_*）"]
    TEXT --> CPU["CPU 执行"]
    CPU --> STATE["真实的寄存器与内存状态"]
    STATE --> GDB["GDB 调试器"]
    DWARF --> GDB
    GDB --> VIEW["还原出源码行号、变量值与逻辑调用栈"]

    style SRC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style GCC fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style TEXT fill:#fef3c7,stroke:#d97706,color:#78350f
    style DWARF fill:#dcfce7,stroke:#16a34a,color:#14532d
    style STATE fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style GDB fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

当开启 `-O2` 后，编译器为了性能大幅改写了 `.text` 里的机器指令，导致“源码里的变量/行号”与“CPU 实际的寄存器/指令”不再一一对应。下面通过四类最典型的优化逐一拆解。

### 2.2 优化一：省略传统栈帧与多余的栈内存读写

用 **`disassemble /s`**（按指令真实地址顺序反汇编，并穿插显示对应的 C 源码行）对比 `opt_o0` 与 `opt_o2` 里的 `finalize_score`。

> **为什么用 `disassemble /s` 而不是老教程常见的 `disassemble /m`？**
> GDB 官方文档已明确弃用 `/m`：`/m` 按源码行分组聚类，遇到 `-O2` 的函数内联与指令重排时容易遗漏或打乱机器指令；**`/s` 严格按机器指令地址顺序输出并标注源码来源**，调试优化代码应始终使用 `/s`。

先看 **`opt_o0`** 的反汇编（`gdb -q -batch -ex "disassemble /s finalize_score" ./opt_o0`）：

```text
opt_demo.c:
13	{
   0x0000000000001189 <+0>:	endbr64
   0x000000000000118d <+4>:	push   %rbp
   0x000000000000118e <+5>:	mov    %rsp,%rbp
   0x0000000000001191 <+8>:	mov    %edi,-0x14(%rbp)
   0x0000000000001194 <+11>:	mov    %esi,-0x18(%rbp)
14	    int adjusted = total + bias;
   0x0000000000001197 <+14>:	mov    -0x14(%rbp),%edx
   0x000000000000119a <+17>:	mov    -0x18(%rbp),%eax
   0x000000000000119d <+20>:	add    %edx,%eax
   0x000000000000119f <+22>:	mov    %eax,-0x4(%rbp)
15	    return adjusted;
   0x00000000000011a2 <+25>:	mov    -0x4(%rbp),%eax
16	}
   0x00000000000011a5 <+28>:	pop    %rbp
   0x00000000000011a6 <+29>:	ret
```

再看 **`opt_o2`** 的反汇编（`gdb -q -batch -ex "disassemble /s finalize_score" ./opt_o2`）：

```text
opt_demo.c:
13	{
14	    int adjusted = total + bias;
15	    return adjusted;
   0x0000000000001200 <+0>:	lea    (%rdi,%rsi,1),%eax
16	}
   0x0000000000001203 <+3>:	ret
```

逐项拆解这两段汇编的巨大差异：

| 动作 | `-O0`（共 12 条指令，含开头 `endbr64`） | `-O2`（仅 2 条指令） |
|---|---|---|
| 建立与恢复传统 `rbp` 栈帧 | 有（`push %rbp` / `mov %rsp,%rbp` / `pop %rbp`） | **无**（彻底省掉建栈开销） |
| 参数先存栈再读回寄存器 | 有（存 `-0x14(%rbp)` / `-0x18(%rbp)` 后立刻又读出） | **无**（直接用传参寄存器计算） |
| 局部变量 `adjusted` 落栈 | 有（写到 `-0x4(%rbp)`，下一句又读回 `%eax`） | **无**（`adjusted` 没有任何独立内存空间） |
| 加法与返回 | `add %edx,%eax` + `ret` | **`lea (%rdi,%rsi,1),%eax` + `ret`** |

- 在 `-O0` 下，编译器通常会为大多数参数和局部变量分配栈空间（并非语法强制保证，只是为了降低优化干扰），所以产生了大量“寄存器 → 栈 → 寄存器”的往返读写；
- 在 `-O2` 下，**`lea (%rdi,%rsi,1),%eax`** 虽然名字叫“加载有效地址（Load Effective Address）”，但这里 **并没有访问内存**，而是被编译器借用来在 1 条指令内算出 `eax = edi + esi` 并直接放进返回值寄存器 `%eax`！

### 2.3 优化二：变量消除与寄存器复用（读懂 `<optimized out>` 与 `@entry`）

启动 GDB 调试 `opt_o2`，在 `process_batch` 停下来看局部变量：

```bash
gdb -q ./opt_o2
```

```text
(gdb) break process_batch
Breakpoint 1 at 0x1210: file opt_demo.c, line 21.

(gdb) run
Breakpoint 1, process_batch (arr=arr@entry=0x7fffffffeb00, len=len@entry=5, gain=gain@entry=2, bias=bias@entry=5) at opt_demo.c:21
21	{

(gdb) info locals
sum = <optimized out>
last_scaled = <optimized out>
bonus_tag = <optimized out>
final_val = <optimized out>
```

准确理解输出里的两个高频符号：

1. **`<optimized out>` 到底意味着什么？**
   它表示 **在当前这条指令位置，GDB 无法根据调试信息还原出该变量的值**（不代表程序出错）。常见原因有三种：
   - 当前还没执行到给该变量分配寄存器的指令，或该变量的生命周期已经结束、寄存器已被别的计算覆盖复用；
   - **常量折叠或中间变量被彻底消除**：例如 `int a = 10, b = 20; return a + b;` 在 `-O2` 下可能直接编译成 `mov $30, %eax`——运行期间 `10` 和 `20` 压根没出现过，**哪怕翻遍所有寄存器也找不回 `a` 和 `b`**；
   - 当前位置的 DWARF 位置描述不足以推导出它的值。
2. **`arr=arr@entry=0x7fffffffeb00` 里的 `@entry` 是什么？**

| GDB 显示形式 | 含义 |
|---|---|
| `len=5` | 该参数在当前位置的实时值是 `5` |
| `len@entry=5` | 刚进入该函数那一刻传入的初始参数值是 `5` |
| `len=len@entry=5` | 当前值与刚进入函数时的初始值相同，都是 `5` |
| `len=<optimized out>, len@entry=5` | 存放 `len` 的寄存器后来被复用了（当前值已丢），但推导出最初传进来的是 `5` |

> **技术细节**：GDB 并不会在每次进入函数时自动把所有参数拷贝保存一份历史快照；`@entry` 是依靠编译器生成的 DWARF 调用点信息（Call Site）结合上层调用栈现场反向推导出来的，因此有时能推导出来，有时也会显示 `<optimized out>`。

### 2.4 优化三：函数内联（为什么 `scale_unit` 的 `call` 指令消失了？）

在 `opt_o2` 中查看 `disassemble /s process_batch` 的循环体部分（偏移 `+32 ~ +50`）：

```text
7	    return doubled + 1;
   0x0000000000001230 <+32>:	mov    (%rdi),%ecx
26	    for (int i = 0; i < len; i++) {
   0x0000000000001232 <+34>:	add    $0x4,%rdi
6	    int doubled = v * gain;
   0x0000000000001236 <+38>:	imul   %edx,%ecx
7	    return doubled + 1;
   0x0000000000001239 <+41>:	add    $0x1,%ecx
30	        sum += scaled;
   0x000000000000123c <+44>:	add    %ecx,%r8d
```

整段循环里 **根本没有 `call scale_unit` 指令**！编译器发现 `scale_unit` 只有一乘一加，直接把它的第 6、7 行指令原地展开嵌进了 `process_batch` 循环内部：

```mermaid
flowchart TD
    PB["process_batch 循环体"] --> Q{"编译器是否内联 scale_unit"}
    Q -->|"未内联（-O0）"| C1["生成 call scale_unit 指令"]
    C1 --> C2["压入返回地址、执行乘加、ret 返回"]
    Q -->|"已内联（-O2）"| I1["无 call / 无 ret，直接原地执行 imul 与 add"]
    C2 --> NEXT["累加 sum 并继续下一轮循环"]
    I1 --> NEXT

    style PB fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style Q fill:#fef3c7,stroke:#d97706,color:#78350f
    style C1 fill:#f1f5f9,stroke:#64748b,color:#334155
    style I1 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

有意思的是，即使物理上没有 `call scale_unit`，如果你在 `opt_o2` 里执行 `break scale_unit` 并 `run`，GDB 依然能停在 `0x1230` 并在 `bt` 里打出 `#0 scale_unit` / `#1 process_batch`：

| 对比项 | 普通未内联函数调用 | 被完全内联的函数 |
|---|---|---|
| 独立的 `call` / `ret` 机器指令 | 有 | **无** |
| 独立的物理栈帧与返回地址 | 有 | **无** |
| GDB 能否按函数名设断点并显示 `bt` 层次 | 可以 | 有 DWARF 内联记录时 **可以还原出逻辑层次** |
| 剥离调试信息后符号表里是否有独立入口 | 有 | `static` 完全内联后通常 **无独立函数实体** |

> **延伸提示**：判断一个函数是否被内联，不能单看 `bt` 输出格式，最可靠的方法是用 `disassemble /s` 检查调用处是否还存在 `call` 指令。这一点对后续学习 **eBPF `uprobe`** 同样关键：如果一个 `static` 函数被完全内联、ELF 里根本没有它的独立入口地址，就无法直接按该函数名挂载 `uprobe`。

### 2.5 优化四：指令重排（为什么敲 `next` 行号会跳？）

回头看刚才 `disassemble /s process_batch` 标注的源码行号顺序：`21 → 24 → 21 → 24 → 26 → 22 → 7 → 26 → 6 → 7 → 30`。编译器在不改变最终计算结果的前提下，把互不依赖的指令打散重新排布以充分利用流水线。

所以在 `opt_o2` 里连续敲 `next` 时，看到光标从第 21 行跳到第 24 行、甚至在几行之间往返跳跃完全正常——单凭行号跳跃不能断定某句赋值被移到了哪里，一切以 `disassemble /s` 里的真实机器指令为准。

---

## 三、当源码变量不可靠时：靠调用约定与汇编指令排障

既然 `-O2` 下中间变量可能消失、行号可能重排，最稳妥的破局思路是：**抓住函数调用边界（刚进入函数时、即将执行 `call` 时、`call` 刚返回时），按照 CPU 调用约定直接从寄存器读取函数的真实输入与输出！**

### 3.1 Linux x86-64 调用约定（System V ABI）与 `break *func`

在 Linux x86-64 System V ABI 下，普通整数与指针参数按固定顺序通过 6 个寄存器传递，整数返回值存放在 `RAX` / `EAX`：

| 角色 | 64 位寄存器（指针 / `long`） | 低 32 位寄存器（`int`） | 在 `process_batch(arr, 5, 2, 5)` 入口的含义 |
|---|---|---|---|
| 第 1 参数 | **`$rdi`** | **`$edi`** | `arr`（数组首地址指针） |
| 第 2 参数 | `$rsi` | **`$esi`** | `len = 5` |
| 第 3 参数 | `$rdx` | **`$edx`** | `gain = 2` |
| 第 4 参数 | `$rcx` | **`$ecx`** | `bias = 5` |
| 第 5 / 第 6 参数 | `$r8` / `$r9` | `$r8d` / `$r9d` | （超过 4 个参数时依次使用） |
| 整数返回值 | **`$rax`** | **`$eax`** | 函数 `return` 的结果 |
| 关键控制寄存器 | **`$rip`**（下一条指令地址）、**`$rsp`**（当前栈顶）、`$rbp`（栈帧基址，`-O2` 常被挪作普通寄存器） | — | — |

> **极易踩坑的细节：参数寄存器只在“函数调用边界”有效！**
> 一旦进入函数内部执行了几条指令，`$rdi`、`$rsi` 等寄存器很可能马上被覆盖挪作他用。如果想在函数刚进入、寄存器还没被改动的第一时间读取入参，应当用 **`break *函数名`** 而不是普通 `break 函数名`：

| 断点写法 | 停住的位置 | 以 `opt_o0` 的 `process_batch` 为例 |
|---|---|---|
| `break process_batch` | 停在源码级第一行语句位置（可能已跳过函数序言指令） | `0x11c0`（第 22 行，已跳过开头 25 字节指令） |
| **`break *process_batch`** | 精准停在函数入口 **第一条机器指令** 处 | `0x11a7`（`<+0>` 处，参数寄存器原封未动） |

在 `opt_o2` 中实测用 `break *process_batch` 抓入口参数和数组内容：

```text
(gdb) break *process_batch
Breakpoint 1 at 0x1210: file opt_demo.c, line 21.

(gdb) run
Breakpoint 1, process_batch (...) at opt_demo.c:21

(gdb) info registers rdi esi edx ecx
rdi            0x7fffffffeb00      140737488349952
esi            0x5                 5
edx            0x2                 2
ecx            0x5                 5

(gdb) x/5dw $rdi
0x7fffffffeb00:	10	20	30	40
0x7fffffffeb10:	50
```

哪怕没有任何局部变量符号，只要停在 `*process_batch` 入口，4 个参数（数组地址、`5`、`2`、`5`）以及内存里的 5 个数组元素 `{10, 20, 30, 40, 50}` 立刻水落石出。

### 3.2 查看正在执行的汇编与 `display/i $pc`

日常在 GDB 里看汇编主要靠四条命令配合：

1. **`disassemble 函数名`**（简写 `disas`）：查看整个函数的纯汇编指令与偏移；
2. **`disassemble /s 函数名`**（简写 `disas /s`）：将源码与汇编按真实指令地址穿插对照；
3. **`x/5i $rip`**：从当前指令指针 `$rip` 开始，往后看 5 条即将执行的指令（带 `=>` 箭头的那行就是下一条要执行的指令）；
4. **`display/i $pc`**（`$pc` 是 GDB 跨架构通用的程序计数器别名，x86-64 下等价于 `$rip`）：设置后，**每次程序暂停时 GDB 都会自动打印下一条即将执行的机器指令**，单步跟汇编时极其省力！

> GDB 默认使用 **AT&T 汇编语法**（源在左、目标在右，寄存器带 `%`，如 `mov %esi,%r9d` 表示把 `esi` 拷进 `r9d`）。如果你更习惯 **Intel 语法**（目标在左、源在右、无 `%`），输入 `set disassembly-flavor intel` 即可切换；想边走边盯着寄存器变化高亮，还可以打开 TUI 寄存器窗格 **`layout regs`**。

### 3.3 指令级单步：`stepi`（`si`）与 `nexti`（`ni`）

源码级的 `step` / `next` 一次跨一行 C 代码（可能对应好几条甚至几十条汇编）；而在汇编层，我们需要每次精确只走 **1 条机器指令**：

| 命令 | 简写 | 调试粒度 | 遇到 `call` 函数调用指令时的行为 |
|---|---|---|---|
| `step` | `s` | C 源码行 | 尝试步入被调用的 C 函数 |
| `next` | `n` | C 源码行 | 跨过整行 C 代码 |
| **`stepi`** | **`si`** | **单条机器指令** | **进入** 被调用函数的第一条机器指令 |
| **`nexti`** | **`ni`** | **单条机器指令** | **整条跨过** `call`（把子函数跑完，停在 `call` 紧接着的下一条指令） |

当程序恰好停在一条 `call` 指令上时，`si` 与 `ni` 的分叉走向如下：

```mermaid
flowchart TD
    CALL["当前停在 call finalize_score"] --> SI["执行 si（stepi）"]
    CALL --> NI["执行 ni（nexti）"]

    SI --> IN1["进入 finalize_score 的第一条指令"]
    IN1 --> IN2["可逐条指令观察函数内部运算"]

    NI --> OUT1["一口气执行完整个 finalize_score"]
    OUT1 --> OUT2["直接停在 call 后面的下一条指令"]
    OUT2 --> OUT3["立刻读 $eax 即可拿到函数返回值"]

    style CALL fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style SI fill:#fef3c7,stroke:#d97706,color:#78350f
    style NI fill:#dcfce7,stroke:#16a34a,color:#14532d
    style OUT3 fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

---

## 四、完整实战：在变量 `<optimized out>` 时追查 `305 + 25 = 330`

现在把前面的知识串成一套标准实战动作：假设我们在 `opt_o2` 里怀疑最终结果 `330` 算错了，但局部变量 `sum` 和 `bonus_tag` 在很多位置显示 `<optimized out>`，怎么精准查出传给 `finalize_score` 的两个输入值和它的返回值？

### 第一步：先反汇编查找 `call finalize_score` 的真实偏移

**切记不要死记固定偏移数字**——不同 GCC 版本（如 GCC 11 与 GCC 14）或不同编译参数生成的指令偏移往往不同。永远先用 `disas process_batch` 查当前二进制里的实际偏移：

```bash
gdb -q ./opt_o2
```

```text
(gdb) disas process_batch
Dump of assembler code for function process_batch:
   0x0000000000001210 <+0>:	endbr64
   ...
   0x0000000000001244 <+52>:	mov    %r8d,%edi
   0x0000000000001247 <+55>:	mov    %r9d,%edx
   0x000000000000124a <+58>:	call   0x1200 <finalize_score>
   0x000000000000124f <+63>:	lea    0xdb2(%rip),%rsi        # 0x2008
   ...
```

在本容器编译出的二进制里，`call finalize_score` 位于 `<+58>`（如果你环境里显示 `<+72>` 等其他值，就用你查到的偏移）。按这个精确地址设断点并运行：

```text
(gdb) break *process_batch+58
Breakpoint 1 at 0x124a: file opt_demo.c, line 33.

(gdb) display/i $pc
(gdb) run
Breakpoint 1, 0x000055555555524a in process_batch (...) at opt_demo.c:33
33	    int final_val = finalize_score(sum, bonus_tag);
1: x/i $pc
=> 0x55555555524a <process_batch+58>:	call   0x555555555200 <finalize_score>
```

看 `1: x/i $pc` 的输出：此刻正停在 `call finalize_score` 执行之前，CPU 已经把要传给它的参数准备完毕了！

### 第二步：在 `call` 边界直接从寄存器读取传入参数

根据函数原型 `int finalize_score(int total, int bias)`，第 1 参在 `$edi`，第 2 参在 `$esi`：

```text
(gdb) print/d $edi
$1 = 305

(gdb) print/d $esi
$2 = 25
```

哪怕源码变量 `sum` 和 `bonus_tag` 看不见，我们也已经 100% 确认：循环累加传进来的 `total` 是 `305`，`bias` 是 `25`！

### 第三步：用 `si` 步入观察计算（或用 `ni` 直接拿返回值）

敲一次 **`si`** 步入 `finalize_score` 第一条指令，再敲一次 **`si`** 执行加法并读取返回值 `$eax`：

```text
(gdb) si
finalize_score (total=total@entry=305, bias=25) at opt_demo.c:15
15	    return adjusted;
1: x/i $pc
=> 0x555555555200 <finalize_score>:	lea    (%rdi,%rsi,1),%eax

(gdb) si
0x0000555555555203	16	}
1: x/i $pc
=> 0x555555555203 <finalize_score+3>:	ret

(gdb) print/d $eax
$3 = 330

(gdb) quit
```

拆解这两步 `si` 的状态变化：
1. 第一次 `si` 后：进入 `finalize_score` 开头，`1: x/i $pc` 自动显示即将执行 `lea (%rdi,%rsi,1),%eax`；
2. 第二次 `si` 后：`lea` 执行完毕，下一条指令变成 `ret`，此时查看返回值寄存器 `$eax` 已经算出 **`330`**！
3. （如果平时不关心子函数内部怎么算、只关心它的返回值对不对，刚才停在 `call` 指令时直接敲一次 **`ni`** 再敲 `print/d $eax`，就能一步拿到 `330`，迅速判断问题出在调用前还是调用后。）

---

## 五、GDB 自动化配置：`.gdbinit`、自定义命令与调试脚本

就像其他常见开发工具都有自己的启动配置文件一样，GDB 也有 **`.gdbinit`**：

| 工具 | 启动配置文件 |
|---|---|
| Bash | `~/.bashrc` |
| Vim | `~/.vimrc` |
| Git | `~/.gitconfig` |
| **GDB** | **`~/.gdbinit`**（或通过 `gdb -x <脚本>` 按需加载） |

把每次都要敲的开关和常用寄存器检查封装进去，能省下大量重复手敲的时间。

### 5.1 读懂本实验的 [lab.gdbinit](lab.gdbinit)（无参命令与带参命令）

查看本目录配套的 [lab.gdbinit](lab.gdbinit)，它包含了三部分实用配置：

```gdb
# 1. 常用体验配置
set print pretty on           # 结构体多行缩进美化
set print array-indexes on    # 打印数组自动标出 [0] [1] 下标
set pagination off            # 关闭长输出分页提示 (--Type <RET> for more--)
set history save on           # 持久化保存历史命令

# 2. 自定义无参命令：一键查看 x86-64 前 4 个参数寄存器、返回值与指令指针
define show_args
    printf "=== x86-64 ABI Registers ===\n"
    printf "arg1 (rdi/edi) = 0x%lx (int32: %d)\n", $rdi, $edi
    printf "arg2 (rsi/esi) = 0x%lx (int32: %d)\n", $rsi, $esi
    printf "arg3 (rdx/edx) = 0x%lx (int32: %d)\n", $rdx, $edx
    printf "arg4 (rcx/ecx) = 0x%lx (int32: %d)\n", $rcx, $ecx
    printf "ret  (rax/eax) = 0x%lx (int32: %d)\n", $rax, $eax
    printf "pc   (rip)     = 0x%lx\n", $rip
end

document show_args
打印 x86-64 System V ABI 前 4 个参数寄存器 (rdi/rsi/rdx/rcx)、返回值 (rax) 与当前指令指针 (rip)。
end

# 3. 自定义带参命令：$arg0、$arg1 依次接收传入的第 1、第 2 个参数
define dump_ints
    print *(int *)$arg0@$arg1
end
```

### 5.2 用 `gdb -x` 加载并实测自定义命令

执行 **`gdb -q -x lab.gdbinit ./opt_o2`** 加载脚本，停在 `*process_batch` 第一条指令处试用 `show_args` 和 `dump_ints`：

```bash
gdb -q -x lab.gdbinit ./opt_o2
```

```text
(gdb) break *process_batch
Breakpoint 1 at 0x1210: file opt_demo.c, line 21.

(gdb) run
Breakpoint 1, process_batch (...) at opt_demo.c:21
21	{

(gdb) show_args
=== x86-64 ABI Registers ===
arg1 (rdi/edi) = 0x7fffffffeb00 (int32: -5376)
arg2 (rsi/esi) = 0x5 (int32: 5)
arg3 (rdx/edx) = 0x2 (int32: 2)
arg4 (rcx/ecx) = 0x5 (int32: 5)
ret  (rax/eax) = 0x280000001e (int32: 30)
pc   (rip)     = 0x555555555210

(gdb) dump_ints $rdi 5
$1 = {[0] = 10, [1] = 20, [2] = 30, [3] = 40, [4] = 50}

(gdb) help show_args
打印 x86-64 System V ABI 前 4 个参数寄存器 (rdi/rsi/rdx/rcx)、返回值 (rax) 与当前指令指针 (rip)。

(gdb) quit
```

拆解这两条自定义命令的效果：
- `show_args` 同时把每个寄存器的 64 位十六进制（看指针如 `arg1 = 0x7fffffffeb00`）和低 32 位有符号整数（看 `int` 参数 `5, 2, 5`）并排打出来；
- `dump_ints $rdi 5` 把 `$arg0` 替换成 `$rdi`、`$arg1` 替换成 `5`，等价于执行 `print *(int *)$rdi@5`，并自动带上 `[0] ~ [4]` 下标。

### 5.3 全局 `~/.gdbinit`、项目脚本与 `auto-load safe-path`

| 使用方式 | 适用场景 |
|---|---|
| 写入个人主目录 **`~/.gdbinit`** | 放每次启动 GDB 都想生效的通用配置与高频宏 |
| **`gdb -q -x debug.gdb ./app`** | 针对某个 bug 写一份含 `break`、`run`、`display/i $pc` 的自动化复现脚本，一条命令直达案发现场 |
| 项目目录下的 **`.gdbinit`** | 团队共享脚本；因 GDB 默认开启安全防护拦截陌生目录自动加载（防恶意脚本），需在 `~/.gdbinit` 中添加 `add-auto-load-safe-path /home/debug-learning-lab` 放行可信目录 |

---

## 六、核心总结、命令速查与动手练习

### 6.1 本节五个核心认知与高频命令

1. GDB 的源码级视图是靠 **DWARF 调试信息 + 机器寄存器/内存状态** 还原出来的；
2. `-O2` 会省略传统栈帧、消除或折叠变量、内联小函数、重排指令顺序；
3. `<optimized out>` 仅表示当前位置无法还原该变量（甚至可能运行时根本不存在该值），不代表程序出错；
4. 参数寄存器只在 **函数调用边界**（如 `*func` 入口或 `call` 指令前）才具有约定的传参含义；
5. 源码级调试受阻时，用 `disas /s` 找调用边界，结合调用约定、`display/i $pc` 与 `si` / `ni` 查清输入输出。

| 命令 | 简写 / 示例 | 作用 |
|---|---|---|
| `disassemble <函数>` | `disas process_batch` | 查看函数汇编指令与偏移 |
| **`disassemble /s <函数>`** | `disas /s finalize_score` | 按真实指令地址顺序穿插显示源码与汇编（替代已弃用的 `/m`） |
| `set disassembly-flavor intel` | — | 将汇编显示从默认 AT&T 语法切换为 Intel 语法 |
| `info registers [寄存器...]` | `i r rdi esi edx ecx` | 查看指定或全部寄存器的值 |
| `print/d $eax` | `p/d $eax` | 按有符号十进制查看寄存器数值 |
| `x/5i $rip` / **`display/i $pc`** | — | 查看接下来 5 条指令 / 每次暂停自动显示下一条机器指令 |
| `stepi` / `nexti` | `si` / `ni` | 指令级单步步入 / 指令级单步步过（跨过 `call`） |
| **`break *<函数>`** / `break *<函数+偏移>` | `b *process_batch` | 精准停在函数第一条机器指令 / 指定偏移指令处 |
| `layout regs` | — | 开启 TUI 寄存器可视化窗格（变化寄存器自动高亮） |
| `define <命令名> ... end` / `gdb -x` | `gdb -q -x lab.gdbinit ./opt_o2` | 自定义 GDB 调试命令 / 启动时加载调试脚本 |

### 6.2 动手练习

1. **切换 Intel 汇编语法并体验 `layout regs`**：启动 `gdb -q ./opt_o2`，执行 `set disassembly-flavor intel` 与 `disas /s finalize_score`，对比 `lea eax,[rdi+rsi*1]` 与 AT&T 语法的差异；再执行 `b *finalize_score` → `run` → `layout regs` → `si`，观察 `rax` 和 `rip` 的高亮变化。
2. **编写自动化复现脚本 `debug.gdb`**：新建一个 `/tmp/debug.gdb`，写入 `set pagination off`、`break *process_batch`、`run`、`info registers rdi esi edx ecx`、`x/5dw $rdi`、`display/i $pc`，然后用 `gdb -q -x /tmp/debug.gdb ./opt_o2` 体验一键直达入口并铺开全部信息（练完删除 `/tmp/debug.gdb`）。
3. **对比 `-Og` 调试优化等级**：执行 `gcc -Wall -Wextra -g -Og opt_demo.c -o opt_og`，用 `disas /s finalize_score` 和 `info locals` 对比 `-Og` 与 `-O0`、`-O2` 的折中效果（练完删除 `opt_og`）。
4. **终极挑战：在无符号发布版 `opt_o2_strip` 中独立还原 `305 + 25 = 330`**：
   `opt_o2_strip` 被彻底 `strip --strip-all` 剥离了符号表和 DWARF，连 `break finalize_score` 都会报错找不到符号！请按真实逆向排障流程完成：
   - 先在开发机留存的 `opt_o2` 中用 `disas finalize_score` 查出 `finalize_score` 的 ELF 偏移（例如 `0x1200`）；
   - 启动 `gdb -q ./opt_o2_strip`，输入 **`starti`**（在程序第一条用户态指令处停下），输入 **`info proc mappings`** 查出 `opt_o2_strip` 映射的起始基址（例如 `0x555555554000`）；
   - 按 `基址 + 偏移` 设绝对地址断点（如 `break *(0x555555554000 + 0x1200)`），输入 `continue` 停住后，结合 `x/2i $rip`、`p/d $edi`、`p/d $esi`、`si`、`p/d $eax`，在 `?? ()` 无符号环境下亲手抓出 `305 + 25 = 330`！

---

## 下一步

至此，你已经打通了本机环境下从入门断点、调用栈、裸内存、观察点、Core Dump、多线程死锁到 `-O2` 汇编级排障与 `.gdbinit` 的全部核心技能。但在嵌入式 Linux（如泰山派 RK3566、工业网关）和受限服务器上，目标设备往往 **装不下完整 GDB 和庞大的调试符号，甚至目标板是 ARM64 架构而你的开发机是 x86-64**。

最后一节 **实验 08 · `gdbserver` 远程调试与 ARM64 跨架构配置** 将联动 `lab-vm` 靶机，亲手打通 **靶机只跑剥离版程序 + 开发机远程源码级断点调试** 的双端链路，并跑通 `aarch64-linux-gnu-gcc` + `gdb-multiarch` 跨架构配置实战。

返回模块首页：[03 - GDB 源码级与远程调试](../README.md)
