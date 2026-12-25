# 实验 02：单步执行控制、TUI 分屏与调用栈分析

> **目标**：熟练使用 `next`、`step`、`until`、`finish` 精准控制代码执行流；掌握 TUI 分屏界面告别盲调；学会用 `backtrace`、`bt full` 与 `frame` / `up` / `down` 在多层函数调用中上下穿梭并结合 `info frame` 看懂栈帧底层结构。
>
> **预计耗时**：35 ~ 50 分钟
>
> **前置实验**：[实验 01：第一次 GDB 会话与断点管理](../01-first-session-and-breakpoints/)

---

## 一、小背景：为什么第 2 包数据算出来少了 48？

假设你在排查一个传感器数据包处理程序 [packet_trace.c](packet_trace.c)。它对每包 8 个采样值做求和（跳过负数噪声），再乘以增益 `gain=2` 并加上偏置 `10`：

```bash
cd /home/debug-learning-lab/labs/03-gdb/02-stepping-and-call-stack
make
./packet_trace
```

运行输出：

```text
packet #101: base=65, gain=2 -> result=140
packet #102: base=124, gain=2 -> result=210
summary: pkt1=140, pkt2=210
```

停下来口算一下：
- 第 1 包：`65 * 2 + 10 = 140`，完全正常；
- 第 2 包：`124 * 2 + 10` 按理应该是 **`258`**，程序却输出了 **`210`**，凭空少了 48！

这个程序包含 4 层函数调用，关系如下：

```mermaid
flowchart LR
    M["main()"] --> P["process_packet()"]
    P --> S["sum_batch()（内含 8 次循环）"]
    P --> C["compute_weighted_sum()"]
    C --> A["apply_gain()"]

    style M fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style P fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S fill:#fef3c7,stroke:#d97706,color:#78350f
    style C fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style A fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 1.2 先看懂实验代码与关键行号

开始调试之前，先浏览一遍 [packet_trace.c](packet_trace.c) 的 4 个函数和关键行号，后面每一步“为什么在这里设断点、为什么敲 `until 18`”就都清楚了：

```c
// ① 累加 8 个采样值（跳过负数噪声）—— 专门用来练习 until 跳过循环
 5  static int sum_batch(const int *samples, int len) {
 7      int sum = 0;
 8      int skipped = 0;
10      for (int i = 0; i < len; i++) {
11          if (samples[i] < 0) { skipped++; continue; }
15          sum += samples[i];
16      }
18      return sum;                        // 循环结束后的第一行：后面敲 until 18 直达这里
19  }

// ② 最内层函数：乘以增益并做上限保护（帧 #0）
23  static int apply_gain(int base, int gain) {
25      int scaled = base * gain;          // 后面设 break apply_gain 会停在这里
26      int limit = 200;
28      if (scaled > limit) { return limit; }
31      return scaled;
32  }

// ③ 中间层函数：调用 apply_gain 并加上固定偏置 10（帧 #1）
35  static int compute_weighted_sum(int base, int gain) {
37      int bonus = 10;
38      int gained = apply_gain(base, gain);
39      return gained + bonus;
40  }

// ④ 业务入口：先求和，再算加权结果并打印（帧 #2）
43  static int process_packet(int packet_id, const int *samples, int len, int gain) {
45      int base = sum_batch(samples, len);      // break process_packet 会停在这里
46      int result = compute_weighted_sum(base, gain);
48      printf("packet #%d: base=%d, gain=%d -> result=%d\n", ...);
50      return result;
51  }
```

`main()`（第 53 ~ 63 行）准备了两组 8 元素数组 `pkt1`、`pkt2`，分别调用 `process_packet(101, pkt1, 8, 2)` 和 `process_packet(102, pkt2, 8, 2)`。

接下来我们借助这次排查，依次掌握 **单步控制**、**TUI 分屏看代码** 和 **调用栈回溯**，亲眼在运行时验证每一层的中间值。

---

## 二、单步控制四剑客：`next`、`step`、`until`、`finish`

在实验 01 中我们只用过 `next`，但在有函数调用和循环的真实代码里，单靠 `next` 远远不够。先把四个最常用的单步命令分清：

| 命令 | 简写 | 行为 | 典型使用场景 |
|---|---|---|---|
| **`next`** | `n` | 跨过当前行（遇到函数调用**不进入**内部） | 信任当前调用的函数，只想看主干逻辑 |
| **`step`** | `s` | 步入当前行调用的函数内部 | 怀疑被调用函数有问题，要钻进去一行行看 |
| **`until [行号]`** | `u [行号]` | 跳过重复循环，运行到指定行（或当前循环之后） | 遇到 8 次甚至 1000 次循环，不想狂按 `next` |
| **`finish`** | `fin` | 运行到当前函数返回，停在调用处并**打印返回值** | 看够了当前函数，或不小心钻进了不想看的函数 |

```mermaid
flowchart TD
    CUR["停在调用行：base = sum_batch(samples, len);"] -->|"next (n)：直接跨过"| NEXT["停在下一行：result = compute_weighted_sum(...)"]
    CUR -->|"step (s)：钻进函数内部"| IN["进入 sum_batch() 内部"]
    IN -->|"until 18：跳过全部 8 次循环"| OUTL["直接停在循环后的第 18 行 return sum;"]
    OUTL -->|"finish (fin)：跑完返回"| RET["回到调用处，并打印 Value returned is = 65"]

    style CUR fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style IN fill:#fef3c7,stroke:#d97706,color:#78350f
    style OUTL fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style RET fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 2.1 亲手走一遍四条命令

启动 GDB 并在 `process_packet` 停下：

```bash
gdb -q ./packet_trace
```

```text
(gdb) break process_packet
Breakpoint 1 at 0x1258: file packet_trace.c, line 45.

(gdb) run
Breakpoint 1, process_packet (packet_id=101, samples=0x7fffffffead0, len=8, gain=2) at packet_trace.c:45
45	    int base = sum_batch(samples, len);
```

先读懂上面的停止输出：

- `Breakpoint 1, process_packet (packet_id=101, samples=0x7fffffffead0, len=8, gain=2) at packet_trace.c:45`：命中 1 号断点，停在 `process_packet` 第 45 行；括号里直接列出了第 1 包的实参——`packet_id=101`、`samples` 是数组 `pkt1` 在栈上的首地址 `0x7fffffffead0`、`len=8`、`gain=2`。
- `45    int base = sum_batch(samples, len);`：下一条即将执行这行代码，此时 `sum_batch()` 还没被调用。

现在我们想进去核对 `sum_batch()` 跳过负数求和的过程，所以用 **`step`** 钻进函数内部：

```text
(gdb) step
sum_batch (samples=0x7fffffffead0, len=8) at packet_trace.c:7
7	    int sum = 0;
```

注意这里没有 `Breakpoint N,` 前缀——说明是通过单步进入停住的，已跳到 `sum_batch` 函数体第一条语句第 7 行。

第 10 ~ 16 行是一个跑 8 次的 `for` 循环，第 18 行是 `return sum;`。不想手动敲几十次 `next`，直接用 **`until 18`** 一步跨过整个循环：

```text
(gdb) until 18
sum_batch (samples=0x7fffffffead0, len=8) at packet_trace.c:18
18	    return sum;

(gdb) print sum
$1 = 65
(gdb) print skipped
$2 = 2
```

输出显示程序直接停在了第 18 行 `return sum;`，`print` 立刻确认第 1 包跳过了 2 个负数噪声，累加得到 `65`。

看够了 `sum_batch()`，接着用 **`finish`** 一键跳回调用者 `process_packet`，同时直接拿到返回值：

```text
(gdb) finish
Run till exit from #0  sum_batch (samples=0x7fffffffead0, len=8) at packet_trace.c:18
0x0000555555555269 in process_packet (packet_id=101, samples=0x7fffffffead0, len=8, gain=2) at packet_trace.c:45
45	    int base = sum_batch(samples, len);
Value returned is $3 = 65
```

拆解 `finish` 的四行输出：

| 输出行 | 含义 |
|---|---|
| `Run till exit from #0  sum_batch ...` | 正在把当前 `#0` 号函数 `sum_batch` 跑完直到返回 |
| `0x0000555555555269 in process_packet ... at packet_trace.c:45` | 已回到调用者第 45 行。前面多出一个十六进制地址，是因为此刻正停在 `call sum_batch` 刚返回、还没把结果写进变量 `base` 的指令中间位置 |
| `45    int base = sum_batch(samples, len);` | 仍在第 45 行（把返回值赋给 `base` 这半截还没完成，再敲一次 `next` 才会走到第 46 行） |
| `Value returned is $3 = 65` | GDB 自动从返回值寄存器（x86-64 下为 `%eax`）读出 `sum_batch` 的返回值 `65`，并存入历史编号 `$3` |

> **三个实用细节**：
> 1. **不带行号的 `until` vs `until <行号>`**：不带参数直接敲 `until` 会运行到“当前栈帧中行号大于当前行的位置”（如果你停在循环体内第 11 行，敲 `until` 只会走到第 15 行仍在循环里）；明确写 **`until <循环后的行号>`** 最稳妥直观。
> 2. **`step` 遇到系统库函数（如 `printf`）**：在默认配置下，如果被调用函数没有 `-g` 调试信息（例如 `libc.so.6` 里的 `printf`），`step` 通常会自动跳过它，不会把你困在系统库汇编里。
> 3. **`next` 遇到内部断点**：哪怕你用 `next` 想跨过一个函数调用，如果该函数内部设有启用的断点，程序依然会在那个断点停下来。

---

## 三、告别“盲调”：`list` 与 TUI 分屏界面

默认命令行里 GDB 每次只显示当前停住的那 1 行代码，很容易忘记前后文。有两个办法随时看到周边源码：

### 3.1 轻量查看：`list`（简写 `l`）

- `list`：打印当前停住位置附近 10 行源码（继续回车往下翻页）；
- `list 25` 或 `list apply_gain`：查看指定行号或指定函数附近的代码。

### 3.2 沉浸式分屏：GDB TUI 模式

如果你希望像 IDE 一样一边看源码高亮、一边在下方敲命令，直接输入：

```text
(gdb) layout src
```

屏幕立刻分成上下两栏：上方显示带行号与断点标记（`B+`）的源码窗口，下方是 `(gdb)` 命令窗口。

常用的 TUI 快捷键与命令只有 4 个，背下来以后调试效率翻倍：

| 操作 | 作用 |
|---|---|
| `layout src` / `layout split` | 开启“源码 + 命令”分屏 / “源码 + 汇编 + 命令”三窗格 |
| **`Ctrl+X` 再按 `A`**（或 `tui disable`） | 随时开启或退出 TUI 模式，退回纯命令行 |
| **`Ctrl+P` / `Ctrl+N`** | 在 TUI 中翻看上一条 / 下一条历史命令（因为此时上下方向键默认变成滚动源码窗口了） |
| **`Ctrl+L`** | 被调试程序的 `printf` 输出把分屏界面冲乱时，按一下立刻刷新重绘 |

（如果想用方向键切换回命令窗口，也可以按 `Ctrl+X` 再按 `O` 在不同窗格间切换输入焦点。）

---

## 四、透视调用栈：`backtrace`、`bt full` 与栈帧切换

现在正式破解开篇的谜题：**第 2 包（`packet #102`）的 `124 * 2 + 10` 为什么变成了 `210`？**

重开一次调试会话（或先 `delete` 清掉旧断点），把断点直接设在最内层的 `apply_gain`，跳过第 1 包，停在第 2 包处：

```bash
gdb -q ./packet_trace
```

```text
(gdb) break apply_gain
Breakpoint 1 at 0x11e7: file packet_trace.c, line 25.

(gdb) run
Breakpoint 1, apply_gain (base=65, gain=2) at packet_trace.c:25    # 这是第 1 包

(gdb) continue
Breakpoint 1, apply_gain (base=124, gain=2) at packet_trace.c:25   # 命中第 2 包！

(gdb) next
26	    int limit = 200;

(gdb) next
28	    if (scaled > limit) {
```

### 4.1 `backtrace` 与 `bt full`：一眼看穿整条调用链

此时程序停在 `apply_gain` 第 28 行。输入 **`backtrace`**（简写 `bt`）看看“我是被谁一层层调过来的”：

```text
(gdb) bt
#0  apply_gain (base=124, gain=2) at packet_trace.c:28
#1  0x0000555555555232 in compute_weighted_sum (base=124, gain=2) at packet_trace.c:38
#2  0x000055555555527b in process_packet (packet_id=102, samples=0x7fffffffeaf0, len=8, gain=2) at packet_trace.c:46
#3  0x000055555555536c in main () at packet_trace.c:59
```

先学会逐段读懂 `bt` 的每一行：

- **`#0` ~ `#3`**：栈帧编号。`#0` 永远是当前正停着的最内层函数；编号越大，说明它调用得越早（`#3` 是程序入口 `main()`）。
- **为什么 `#0` 前面没有 `0x... in`，而 `#1`、`#2`、`#3` 都有？** 因为 `#0` 停在源码第 28 行的开头；而 `#1`、`#2`、`#3` 停在调用下一层函数的语句中间，前面显示的 `0x0000555555555232` 等正是子函数返回后即将继续执行的 **返回地址**。
- **`(base=124, gain=2)` 与 `at packet_trace.c:38`**：每一层收到的函数参数值，以及当前所处的源码文件与行号。

想连每一层的 **局部变量** 也一次性全打印出来？直接敲 **`bt full`**：

```text
(gdb) bt full
#0  apply_gain (base=124, gain=2) at packet_trace.c:28
        scaled = 248
        limit = 200
#1  0x0000555555555232 in compute_weighted_sum (base=124, gain=2) at packet_trace.c:38
        bonus = 10
        gained = 8
#2  0x000055555555527b in process_packet (packet_id=102, samples=0x7fffffffeaf0, len=8, gain=2) at packet_trace.c:46
        base = 124
        result = 140
#3  0x000055555555536c in main () at packet_trace.c:59
        pkt1 = {10, 12, -5, 8, 15, 9, -2, 11}
        pkt2 = {20, 18, 15, -3, 22, 16, 14, 19}
        r1 = 140
        r2 = 32767
```

破案了！在 `#0` 中 `scaled = 248` 超过了 `limit = 200`，所以 `apply_gain` 触发了限幅直接返回 `200`，回到 `#1` 加上 `bonus = 10`，最终结果正好是 `210`！

> **为什么 `gained = 8`、`result = 140`、`r2 = 32767`？** 这些局部变量所在的函数此刻正停在调用子函数的语句上，还没有拿到返回值完成赋值，因此 GDB 读出的是栈内存中尚未初始化的残留数据（每次运行可能不同）。

### 4.2 切换栈帧视角：`up`、`down` 与 `frame N`

注意看：现在我们停在 `#0 apply_gain`，如果直接想查上层函数 `process_packet` 里的 `packet_id`：

```text
(gdb) print packet_id
No symbol "packet_id" in current context.
```

为什么查不到？因为 `packet_id` 属于 `#2` 号栈帧（`process_packet`），不在 `#0` 号栈帧的作用域里。

新手最容易搞反 `up` 和 `down` 的方向，记住下面这张图就不会错——**`#0` 是当前最内层函数，`up` 往调用者方向走（编号变大），`down` 往被调用者方向走（编号变小）**：

```mermaid
flowchart TD
    F3["#3  main()（最早调用者）"]
    F2["#2  process_packet()（含 packet_id=102, base=124）"]
    F1["#1  compute_weighted_sum()（含 bonus=10）"]
    F0["#0  apply_gain()（当前执行处，scaled=248, limit=200）"]

    F0 -->|"up（编号 +1，走向调用者）"| F1
    F1 -->|"up"| F2
    F2 -->|"up"| F3
    F3 -.->|"down（编号 -1，回到最内层）"| F0

    style F0 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style F1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style F2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style F3 fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

亲自切换视角查看不同层的局部变量：

```text
(gdb) up                      # 切到 #1 compute_weighted_sum
#1  0x0000555555555232 in compute_weighted_sum (base=124, gain=2) at packet_trace.c:38
38	    int gained = apply_gain(base, gain);

(gdb) info locals
bonus = 10
gained = 8

(gdb) up                      # 再切到 #2 process_packet（也可以直接敲 frame 2 一步到位）
#2  0x000055555555527b in process_packet (packet_id=102, samples=0x7fffffffeaf0, len=8, gain=2) at packet_trace.c:46
46	    int result = compute_weighted_sum(base, gain);

(gdb) print packet_id
$1 = 102
(gdb) print base
$2 = 124

(gdb) frame 0                 # 一步切回 #0 apply_gain
#0  apply_gain (base=124, gain=2) at packet_trace.c:28
28	    if (scaled > limit) {
```

读懂这几步输出：

- 每次敲 `up` 或 `frame N`，GDB 会先打印切换后的目标栈帧（如 `#1 ... at packet_trace.c:38`），再打印该层正停在哪一行调用语句上；
- 切到 `#1` 后执行 `info locals`，列出的就是 `#1` 自己的局部变量（`bonus = 10`）；切到 `#2` 后就能直接 `print packet_id` 查出当前处理的是第 `102` 号数据包。

> **关键提醒**：`up`、`down`、`frame N` **只会切换 GDB 的观察视角**（决定 `print` / `info locals` / `info args` 看哪一层的变量），**绝不会改变 CPU 的真实执行位置**。无论你停在 `#2` 还是 `#3`，只要输入 `next` 或 `finish`，程序始终从 `#0` 继续往下执行。

---

## 五、结合模块 02 看懂调用栈底层：`info frame` 与 `saved rip`

GDB 为什么能凭空算出完整的 `#0 → #1 → #2 → #3` 调用链？在 `#0` 执行 `info frame` 掀开栈帧的底牌：

```text
(gdb) info frame
Stack level 0, frame at 0x7fffffffea58:
 rip = 0x5555555551f8 in apply_gain (packet_trace.c:28); saved rip = 0x555555555232
 called by frame at 0x7fffffffea80
 source language c.
 Arglist at 0x7fffffffea48, args: base=124, gain=2
 Locals at 0x7fffffffea48, Previous frame's sp is 0x7fffffffea58
 Saved registers:
  rbp at 0x7fffffffea48, rip at 0x7fffffffea50
```

逐行拆解 `info frame` 的输出含义：

| 输出内容 | 含义 |
|---|---|
| `Stack level 0, frame at 0x7fffffffea58:` | 当前查看 `#0` 号栈帧，本帧的基准地址（CFA，即调用前的栈顶边界）在 `0x7fffffffea58` |
| `rip = 0x5555555551f8 in apply_gain (...)` | CPU 当前停住准备执行的指令地址（对应 `packet_trace.c:28`） |
| `saved rip = 0x555555555232` | 压在栈里的返回地址——等 `apply_gain` 执行完 `ret`，CPU 就会跳回这个地址 |
| `called by frame at 0x7fffffffea80` | 上一层调用者（`#1 compute_weighted_sum`）的栈帧基准地址 |
| `Arglist at 0x7fffffffea48` / `Locals at 0x7fffffffea48` | 本帧参数与局部变量在栈上的基准位置（对应本帧的帧指针 `RBP`） |
| `Previous frame's sp is 0x7fffffffea58` | 调用 `apply_gain` 之前，上一层函数的栈指针 `RSP` 的值 |
| `rbp at 0x7fffffffea48, rip at 0x7fffffffea50` | 上一层保存的 `rbp` 存在 `0x7fffffffea48`（占 8 字节），返回地址 `rip` 存在 `0x7fffffffea50`（占 8 字节，刚好拼到 `0x7fffffffea58`） |

把这几行真实地址和刚才的 `bt` 对照起来看，之前在模块 02 学过的知识可以连成一条线：

1. **栈向低地址生长**：调用者 `#1` 的栈帧在更高地址 `0x7fffffffea80`，被调用者 `#0` 的栈帧在更低地址 `0x7fffffffea58`。
2. **`saved rip` 严丝合缝对上 `#1`**：`info frame` 显示 `apply_gain` 栈帧里保存的返回地址是 **`saved rip = 0x555555555232`**（存在栈内存 `0x7fffffffea50`）——回头看第 4.1 节的 `bt` 输出，`#1` 的地址分毫不差正是 **`0x0000555555555232 in compute_weighted_sum`**！
3. **GDB 如何展开调用栈**：x86-64 下每次 `call` 会把返回地址压栈，进入函数后开辟新栈帧存放保存的 `rbp` 与局部变量。执行 `bt` 时，GDB 借助 ELF 中保存的栈展开信息（如 `.eh_frame` / DWARF CFI，以及帧指针 `RBP` 链）逐层向上还原出每一帧的 `saved rip`、参数和局部变量。

> **关于地址数值**：上面的 `0x55555555...` 与 `0x7fffffff...` 为本环境关闭 ASLR 时的示例地址；如果你的环境开启了 ASLR，具体十六进制地址会发生变化，但“栈向低地址生长”以及“`#0` 的 `saved rip` 与 `#1` 的地址一致”这两个规律始终成立。

最后敲 `finish` 验证 `apply_gain` 确实返回了限幅值 `200`，再 `quit` 退出：

```text
(gdb) finish
0x0000555555555232 in compute_weighted_sum (base=124, gain=2) at packet_trace.c:38
38	    int gained = apply_gain(base, gain);
Value returned is $3 = 200

(gdb) quit
```

---

## 六、高频命令速查与动手练习

### 6.1 本节高频命令速查

| 命令 | 简写 | 作用 |
|---|---|---|
| `next` / `step` | `n` / `s` | 跨过函数单步 / 步入函数内部单步 |
| `until <行号>` | `u <行号>` | 跳过循环，直接运行到当前函数指定行 |
| `finish` | `fin` | 跑完当前函数回到调用处，并打印返回值 |
| `list [行号/函数]` | `l` | 查看当前或指定位置附近的源码上下文 |
| `layout src` / `Ctrl+X A` / `Ctrl+L` | — | 打开 TUI 源码分屏 / 退出 TUI / 刷新花屏 |
| `backtrace` / `bt full` | `bt` | 查看完整调用栈 / 同时展开每层局部变量 |
| `frame <N>` / `up` / `down` | `f <N>` | 切换观察视角到指定栈帧 / 上一层调用者 / 下一层 |
| `info args` / `info locals` / `info frame` | `i args` / `i locals` | 查看当前栈帧参数 / 局部变量 / 底层帧地址与 `saved rip` |

### 6.2 动手练习

1. **练习 TUI 分屏调试**：启动 `gdb -q ./packet_trace`，执行 `start` 后输入 `layout src`，体验用 `n`、`s`、`u` 看着高亮光标移动；试着按 `Ctrl+P` 翻历史命令，最后按 `Ctrl+X A` 退出 TUI。
2. **对比 `until` 带行号与不带行号**：在 `sum_batch` 停住后，先步进到第 11 行敲一次不带参数的 `until` 观察停在哪里；再重新进入循环，直接敲 `until 18` 对比体验。
3. **验证 `frame` 只换视角不改执行位置**：停在 `apply_gain`（`#0`）时，敲 `frame 2` 切到 `process_packet`，然后执行一次 `next`，观察程序是从 `#0` 往下走还是从 `#2` 往下走。
4. **验证每层 `saved rip` 与 `bt` 对应**：在 `apply_gain` 停住时，依次切换 `frame 0`、`frame 1`、`frame 2` 并分别执行 `info frame`，核对每一层的 `saved rip` 是否和 `bt` 下一帧的地址完全一致。

---

## 下一步

现在你已经能精准控制代码走到任意深层函数，并把整条调用链看得清清楚楚。但真遇到复杂工程里的 **结构体嵌套、链表断链、动态数组越界、裸字节乱码** 时，光靠简单的 `print x` 往往看不全——怎么按十六进制/二进制格式化打印、怎么一次打印指针指向的连续 8 个数组元素、怎么直接用 `x/` 透视裸内存，甚至不改代码直接在 GDB 里临时改变量值验证猜想？

下一节 **实验 03 · 透视变量、结构体、数组与裸内存** 将展开实战。

返回模块首页：[03 - GDB 源码级与远程调试](../README.md)
