# 实验 04：条件断点、自动化断点命令与硬件观察点

> **目标**：学会在大循环里用条件断点（`break ... if` / `condition`）与忽略次数（`ignore`）一步定位目标轮次；掌握 `commands` 在不改代码的情况下把断点变成自动日志探针；掌握硬件观察点（`watch` / `rwatch` / `awatch` / `watch -l`）在“完全不知道哪行代码改坏了变量”时当场抓现行，并理解硬件与软件观察点的底层差异。
>
> **预计耗时**：35 ~ 50 分钟
>
> **前置实验**：[实验 03：透视变量、结构体、数组与裸内存](../03-inspect-data-and-memory/)

---

## 一、小背景与实验代码速览

### 1.1 先把实验程序编出来跑一遍

假设你在排查一个设备巡检程序 [watch_bug.c](watch_bug.c)：它每隔一个周期（共跑 `100` 轮，`tick = 0 ~ 99`）采集一次传感器温度，记录到最近 8 条历史数组 `g_ctx.history[8]`，再与告警阈值 `g_ctx.alarm_limit`（初始设为 `80`）比较，超过 `80` 就给异常计数 `bad_count` 加一。

已知传感器在第 `73 ~ 75` 轮会出现高温尖峰（`85`、`95`、`105`），按理最终应该统计到 `bad_count = 3`。先编译运行看看实际结果：

```bash
cd /home/debug-learning-lab/labs/03-gdb/04-conditional-breaks-and-watchpoints
make
./watch_bug
```

运行输出：

```text
[summary] total ticks=100, bad_count=0, alarm_limit=9999
[ERROR] alarm_limit was corrupted: expected 80, got 9999!
```

结果一下子冒出两个异常：
1. 三次高温告警一个都没统计到（`bad_count=0`）；
2. 告警阈值 `alarm_limit` 莫名其妙从 `80` 变成了 `9999`——可翻遍代码，除了 `main()` 开头初始化为 `80`，**根本没有第二处给 `alarm_limit` 赋值的语句**！

如果用前两节的普通断点去查，立刻会撞上两堵墙：
- 循环跑 100 次，普通断点打在 `run_tick` 上要手工敲 70 多次 `continue` 才能走到第 73 轮；
- 找不到谁改了 `alarm_limit`，连断点该打在哪一行都不知道。

### 1.2 先看懂实验代码与关键行号

开始调试前，先看一遍 [watch_bug.c](watch_bug.c) 的结构体布局和关键函数行号：

```c
// ① 全局监控结构体：alarm_limit 紧挨在 history[8] 后面
 5  typedef struct {
 6      int history[8];    // 偏移 0 ~ 31：保存最近 8 条读数
 7      int alarm_limit;   // 偏移 32 ~ 35：告警阈值（初始为 80）
 8      int bad_count;     // 偏移 36 ~ 39：超标次数
 9  } SystemContext;
11  static SystemContext g_ctx;

// ② 模拟采样：平时返回 30 ~ 49，第 73 ~ 75 轮返回 85、95、105
14  static int read_sensor(int tick) { ... }

// ③ 写入历史槽位（全文没有任何地方直接写 g_ctx.alarm_limit）
23  static void record_history(int slot, int val) {
25      g_ctx.history[slot] = val;
26  }

// ④ 计算槽位（正常返回 tick % 8，但在某一轮埋了越界缺陷）
29  static int calc_slot(int tick) { ... }

// ⑤ 单轮巡检（后面会在第 40 行和第 47 行设断点）
38  static void run_tick(int tick) {
40      int reading = read_sensor(tick);
41      int slot = calc_slot(tick);
44      int store_val = (tick == 64) ? 9999 : reading;
45      record_history(slot, store_val);
47      if (reading > g_ctx.alarm_limit) {     // 比较温度与阈值（后面重点观察这里）
48          g_ctx.bad_count++;
49      }
50  }

// ⑥ 入口函数（第 55 行是全文唯一给 alarm_limit 赋值的地方）
52  int main(void) {
55      g_ctx.alarm_limit = 80;
56      g_ctx.bad_count = 0;
58      for (int tick = 0; tick < 100; tick++) {
59          run_tick(tick);
60      }
...
```

每轮循环的调用流程如下：

```mermaid
flowchart LR
    M["main() 循环 tick = 0..99"] --> RT["run_tick(tick)"]
    RT --> RS["read_sensor() 获取温度 reading"]
    RT --> CS["calc_slot() 计算槽位 slot"]
    RT --> RH["record_history(slot, val) 写入 history"]
    RT --> CMP["比较 reading 与 g_ctx.alarm_limit"]

    style M fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style RT fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style RS fill:#dcfce7,stroke:#16a34a,color:#14532d
    style CS fill:#fef3c7,stroke:#d97706,color:#78350f
    style RH fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style CMP fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

下面分两步破案：先用 **条件断点、`ignore` 和 `commands`** 快速定位循环里的异常轮次，再用 **观察点** 抓出改坏 `alarm_limit` 的元凶。

---

## 二、大循环精准定位：条件断点与 `ignore`

### 2.1 条件断点：`break <位置> if <条件>` 与 `condition`

我们先想看看第 73 轮比较阈值那一刻（第 47 行）到底发生了什么。不用狂按 73 次 `continue`，直接在设断点时附带 C 语言条件表达式：

```bash
gdb -q ./watch_bug
```

```text
(gdb) break 47 if tick == 73
Breakpoint 1 at 0x1242: file watch_bug.c, line 47.

(gdb) info breakpoints
Num     Type           Disp Enb Address            What
1       breakpoint     keep y   0x0000000000001242 in run_tick at watch_bug.c:47
	stop only if tick == 73

(gdb) run
Breakpoint 1, run_tick (tick=73) at watch_bug.c:47
47	    if (reading > g_ctx.alarm_limit) {

(gdb) print tick
$1 = 73
(gdb) print reading
$2 = 85
(gdb) print g_ctx.alarm_limit
$3 = 9999
```

读懂这几步输出里的关键信息：

- `info breakpoints` 下方多了一行 **`stop only if tick == 73`**：前 73 轮（`tick = 0 ~ 72`）执行到第 47 行时，GDB 在后台判断条件为假，自动放行不打扰你，直到 `tick == 73` 才停下来；
- 停下后查看三个变量，立刻找到“漏报原因”：`reading` 确实是 `85`，但此时 `g_ctx.alarm_limit` 早就变成了 **`9999`**，所以 `85 > 9999` 为假，跳过了 `bad_count++`！

如果断点已经设好了，想 **动态修改或取消条件**，不用删掉重建，直接用 **`condition <断点编号> [新条件]`**：

```text
(gdb) condition 1 reading > 80
(gdb) info breakpoints
Num     Type           Disp Enb Address            What
1       breakpoint     keep y   0x0000555555555242 in run_tick at watch_bug.c:47
	stop only if reading > 80
	breakpoint already hit 1 time

(gdb) continue
Breakpoint 1, run_tick (tick=74) at watch_bug.c:47
47	    if (reading > g_ctx.alarm_limit) {

(gdb) print tick
$4 = 74
(gdb) print reading
$5 = 95

(gdb) condition 1
(gdb) info breakpoints
Num     Type           Disp Enb Address            What
1       breakpoint     keep y   0x0000555555555242 in run_tick at watch_bug.c:47
	breakpoint already hit 2 times
```

注意输出里的两个细节：
1. `breakpoint already hit 1 time` 只统计 **条件为真且真正停住** 的次数（前面自动放行的 73 次不计入）；
2. `condition 1` 后面不写条件，就会把 1 号断点还原成普通无条件断点（`stop only if ...` 消失）。

> **新手易踩坑**：条件表达式里的变量必须在断点那一行 **已经进入作用域且完成赋值**。比如把 `reading > 80` 写在函数入口第 40 行（`int reading = read_sensor(tick);` 尚未执行），GDB 读到的会是 `reading` 的未初始化残留值，必须打在赋值之后的第 47 行。

### 2.2 `ignore <断点编号> <次数>`：跳过前 N 次命中

有些场景你不想写复杂条件，只想“前面 50 次肯定没问题，直接跳过前 50 次命中看第 51 次”。这时用 **`ignore`** 最省事。先清掉旧断点，在 `run_tick` 入口演示：

```text
(gdb) delete
(gdb) break run_tick
Breakpoint 2 at 0x555555555206: file watch_bug.c, line 40.

(gdb) ignore 2 50
Will ignore next 50 crossings of breakpoint 2.

(gdb) info breakpoints
Num     Type           Disp Enb Address            What
2       breakpoint     keep y   0x0000555555555206 in run_tick at watch_bug.c:40
	ignore next 50 hits

(gdb) run
Breakpoint 2, run_tick (tick=50) at watch_bug.c:40
40	    int reading = read_sensor(tick);

(gdb) info breakpoints
Num     Type           Disp Enb Address            What
2       breakpoint     keep y   0x0000555555555206 in run_tick at watch_bug.c:40
	breakpoint already hit 51 times
```

看懂最后两处输出：
- `tick` 从 `0` 开始，忽略前 50 次命中（`tick = 0 ~ 49`），所以第 51 次命中正好停在 **`tick = 50`**；
- 与条件断点不同，`ignore` 跳过的次数 **会计入** `already hit` 统计，因此看到 `breakpoint already hit 51 times`。

---

## 三、不改源码自动打日志：`commands` + `silent`

刚才我们想知道全部高温轮次（`reading > 80`）的 `tick`、`reading` 和 `alarm_limit`，但又不想每次停住都手动敲三遍 `print` 再敲 `continue`，更不想去改 C 代码插 `printf()` 重新编译。

GDB 的 **`commands <断点编号>`** 允许你给断点绑定一段“命中后自动执行的命令列表”：

```mermaid
flowchart LR
    HIT["命中断点（reading 大于 80）"] --> SIL["silent：屏蔽 GDB 默认停顿提示"]
    SIL --> PR["printf：打印自定义追踪日志"]
    PR --> CONT["continue：自动放行，继续下一轮"]

    style HIT fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style SIL fill:#fef3c7,stroke:#d97706,color:#78350f
    style PR fill:#dcfce7,stroke:#16a34a,color:#14532d
    style CONT fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

在 GDB 中亲手试一遍（先清掉旧断点，在 47 行挂上条件断点与自动化命令）：

```text
(gdb) delete
(gdb) break 47 if reading > 80
Breakpoint 3 at 0x555555555242: file watch_bug.c, line 47.

(gdb) commands 3
Type commands for breakpoint(s) 3, one per line.
End with a line saying just "end".
>silent
>printf "[trace] tick=%d reading=%d alarm_limit=%d\n", tick, reading, g_ctx.alarm_limit
>continue
>end

(gdb) info breakpoints
Num     Type           Disp Enb Address            What
3       breakpoint     keep y   0x0000555555555242 in run_tick at watch_bug.c:47
	stop only if reading > 80
        silent
        printf "[trace] tick=%d reading=%d alarm_limit=%d\n", tick, reading, g_ctx.alarm_limit
        continue

(gdb) run
[trace] tick=73 reading=85 alarm_limit=9999
[trace] tick=74 reading=95 alarm_limit=9999
[trace] tick=75 reading=105 alarm_limit=9999
[summary] total ticks=100, bad_count=0, alarm_limit=9999
[ERROR] alarm_limit was corrupted: expected 80, got 9999!
[Inferior 1 (process ...) exited normally]
```

拆解这段命令和输出：
1. **`>` 提示符**：敲完 `commands 3` 回车后，GDB 进入多行录入模式，每行输入一条要自动执行的命令，最后单独输入 **`end`** 结束；
2. **`silent`**：必须写在第一行。不写 `silent` 的话，每次命中断点 GDB 都会打印两行 `Breakpoint 3, run_tick ...` 把日志刷得很乱；加上 `silent` 后只输出你自己的日志；
3. **`printf "..."`**：这是 **GDB 内置的格式化打印命令**（不是被调试程序里的 C 函数），支持 `%d`、`%x`、`%s` 等常见占位符；
4. **`continue`**：打印完自动恢复运行，不需要人工按键。一次性就能拉出干净的 3 条 `[trace]` 轨迹，彻底省去“加 `printf` → 重编译 → 删 `printf`”的循环。

---

## 四、抓出改坏内存的元凶：硬件观察点（`watch`）

现在谜团已经缩小到最后一个核心问题：**`tick = 73` 时 `g_ctx.alarm_limit` 已经变成了 `9999`，但全文除了 `main()` 第 55 行根本没有别处给 `alarm_limit` 赋值，究竟是谁把它改坏的？**

普通断点盯的是 **代码位置（指令地址）**；当你不知道凶手在哪一行代码时，就要换一个思路——直接盯住 **数据位置（内存地址）**，让 CPU 监控 `g_ctx.alarm_limit` 这 4 个字节：“不管谁改了它，立刻给我停下来！”这就是 **观察点（Watchpoint）**。

### 4.1 亲手抓现行：`watch g_ctx.alarm_limit`

清掉旧断点（或重开一个 `gdb -q ./watch_bug`），用 `start` 停在 `main()` 第 55 行，先 `next` 跨过初始化语句让 `alarm_limit` 变成 `80`，再装上观察点：

```text
(gdb) delete
(gdb) start
Temporary breakpoint 1, main () at watch_bug.c:55
55	    g_ctx.alarm_limit = 80;

(gdb) next
56	    g_ctx.bad_count = 0;

(gdb) print g_ctx.alarm_limit
$1 = 80

(gdb) watch g_ctx.alarm_limit
Hardware watchpoint 2: g_ctx.alarm_limit

(gdb) info breakpoints
Num     Type           Disp Enb Address            What
2       hw watchpoint  keep y                      g_ctx.alarm_limit

(gdb) continue
Hardware watchpoint 2: g_ctx.alarm_limit

Old value = 80
New value = 9999
record_history (slot=8, val=9999) at watch_bug.c:26
26	}
```

一秒破案！逐行拆解这次观察点命中输出里的每一个细节：

| 输出片段 | 含义 |
|---|---|
| `Hardware watchpoint 2: g_ctx.alarm_limit` | 创建了 2 号观察点，且 `Type` 列显示为 **`hw watchpoint`**（硬件观察点，由 CPU 调试寄存器直接监控） |
| `Old value = 80` / `New value = 9999` | 自动给出被改写前的旧值和刚刚写入的新值 |
| `record_history (slot=8, val=9999)` | 立刻暴露出作案函数与实参：`slot=8, val=9999` |
| `at watch_bug.c:26` 和 `26    }` | **重点细节**：为什么停在第 26 行的右大括号 `}`，而不是第 25 行的 `g_ctx.history[slot] = val;`？因为硬件数据观察点在写内存指令 **执行完成后** 才触发异常暂停，此时 CPU 已经前进到了下一条语句！因此观察点停住时，真正修改内存的语句永远是 **上一行**（第 25 行） |

### 4.2 顺藤摸瓜：`bt` + `ptype /o` 锁定铁证

马上结合实验 02 和实验 03 的命令，在当前暂停现场查清调用链与内存地址：

```text
(gdb) bt
#0  record_history (slot=8, val=9999) at watch_bug.c:26
#1  0x0000555555555242 in run_tick (tick=64) at watch_bug.c:45
#2  0x0000555555555292 in main () at watch_bug.c:59

(gdb) ptype /o SystemContext
type = struct {
/*      0      |      32 */    int history[8];
/*     32      |       4 */    int alarm_limit;
/*     36      |       4 */    int bad_count;

                               /* total size (bytes):   40 */
                             }

(gdb) print &g_ctx.history[8]
$2 = (int *) 0x555555558060 <g_ctx+32>

(gdb) print &g_ctx.alarm_limit
$3 = (int *) 0x555555558060 <g_ctx+32>
```

两行地址打印给出了铁证：`&g_ctx.history[8]` 和 `&g_ctx.alarm_limit` 指向 **同一个内存地址 `0x555555558060 <g_ctx+32>`**！

整个越界踩踏过程一目了然：

```mermaid
flowchart TD
    H0["+0 ~ +27 (28B)  g_ctx.history[0] ~ history[6]"]
    H7["+28 ~ +31 (4B)  g_ctx.history[7]（最后一个合法槽位）"]
    AL["+32 ~ +35 (4B)  g_ctx.alarm_limit（原值 80）"]
    BC["+36 ~ +39 (4B)  g_ctx.bad_count"]
    BUG["tick=64 时 calc_slot 返回 8，执行 history[8] = 9999"]

    H0 --> H7 --> AL --> BC
    BUG -->|"越界写入 +32 地址，直接覆盖为 9999！"| AL

    style H0 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style H7 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style AL fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style BC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style BUG fill:#fef3c7,stroke:#d97706,color:#78350f
```

第 64 轮里 `calc_slot(64)` 错误返回了越界下标 `8`，`g_ctx.history[8] = 9999` 精准覆盖了紧邻在偏移 `+32` 的 `g_ctx.alarm_limit`，导致后续第 `73 ~ 75` 轮全部漏报。

---

## 五、观察点进阶：`rwatch`、`awatch`、`watch -l` 与底层原理

### 5.1 写监控、读监控与读写监控

除了最常用的 `watch`，GDB 还提供了专门抓“读取”和“读写”的变体：

| 命令 | 监控事件 | 触发特点 |
|---|---|---|
| **`watch <expr>`** | 写入且 **值发生变化** | 如果代码写入了和原值 **相同** 的数值（如原本是 `80` 又写了 `80`），普通 `watch` 不会停 |
| **`rwatch <expr>`** | **读取**（read） | 只要有指令读取了这块内存就停，打印 `Value = ...` |
| **`awatch <expr>`** | **读或写**（access） | 不管是读还是写（哪怕写了相同的值），只要访问这块内存就停 |

在 `main()` 第 56 行（`g_ctx.alarm_limit` 已初始化为 `80`）分别体验 `rwatch` 和 `awatch`：

```text
(gdb) rwatch g_ctx.alarm_limit
Hardware read watchpoint 2: g_ctx.alarm_limit

(gdb) continue
Hardware read watchpoint 2: g_ctx.alarm_limit

Value = 80
0x0000555555555248 in run_tick (tick=0) at watch_bug.c:47
47	    if (reading > g_ctx.alarm_limit) {

(gdb) delete
(gdb) awatch g_ctx.alarm_limit
Hardware access (read/write) watchpoint 3: g_ctx.alarm_limit

(gdb) continue
Hardware access (read/write) watchpoint 3: g_ctx.alarm_limit

Value = 80
0x0000555555555248 in run_tick (tick=1) at watch_bug.c:47
47	    if (reading > g_ctx.alarm_limit) {
```

读懂这段输出：`rwatch` 在第 0 轮执行第 47 行 `if (reading > g_ctx.alarm_limit)` 读取阈值时立刻停下，并打印 `Value = 80`（因为没有发生修改，所以不是 `Old value` / `New value`，而是只打印当前 `Value`）。

### 5.2 `watch expr` 与 `watch -l expr`（`-location`）的区别

监视全局变量 `g_ctx.alarm_limit` 时，它的内存地址整个程序生命周期都不会变。但如果你监视的是 **局部变量** 或 **通过指针解引用的堆内存**（例如 `watch p->val`），两者差别非常大：

- **`watch expr`（默认按表达式）**：受当前作用域限制。一旦函数返回，GDB 会自动删除局部变量的观察点（提示 `Watchpoint deleted because the program has left the block...`）；如果监视 `p->val` 而指针 `p` 后来指向了别的对象，观察点也会跟着换目标。
- **`watch -l expr`（`-location` 按固定地址）**：GDB 先计算 `&expr` 得到一块具体的内存地址，之后 **死死盯住这块内存本身**，不管离开函数作用域还是指针改指向别处，只要这块内存被改写立刻停住。

```text
(gdb) watch -l g_ctx.alarm_limit
Hardware watchpoint 4: -location g_ctx.alarm_limit

(gdb) info breakpoints
Num     Type           Disp Enb Address            What
4       hw watchpoint  keep y                      -location g_ctx.alarm_limit
```

排查“堆对象被 `free()` 后又被野指针偷偷改写（Use-After-Free）”或者“离开函数后谁踩了某块结构体字段”时，**`watch -l *ptr`** 是最稳妥的写法。

### 5.3 硬件观察点 vs 软件观察点：为什么一个全速、一个极慢？

同样是 `watch`，如果 GDB 提示的是 `Hardware watchpoint`（`info breakpoints` 显示 `hw watchpoint`）还是不带 `Hardware` 的 `Watchpoint`（显示 `watchpoint`），性能差距可达上千倍：

| 对比维度 | 硬件观察点（`hw watchpoint`） | 软件观察点（`watchpoint`） |
|---|---|---|
| 实现机制 | 写入 CPU 内置调试寄存器（x86-64 为 **`DR0 ~ DR3`**），CPU 硬件在每次访存时自动比对地址 | 没有硬件协助，GDB 退化为 **逐条机器指令单步执行**，每步停下来检查一次内存值 |
| 运行速度 | 几乎全速运行（无感开销） | 极慢（可能比正常慢数百到上千倍） |
| 数量与大小限制 | x86-64 通常最多 **4 个**，单个槽位最大监控 **8 字节** | 理论上不受硬件槽位限制 |
| 何时会退化为软件观察点 | 硬件槽位用满、监控区域超过硬件宽度（如整个大数组）、或手动设置了 `set can-use-hw-watchpoints 0` | — |

> **实操提示**：设置观察点前，通常应先让程序跑起来（例如先 `start` 停在 `main` 入口），确保目标地址（尤其是栈/堆内存）已经映射且完成初始化；另外 `rwatch` 和 `awatch` 在大多数平台上 **只支持硬件观察点**，若硬件槽位已满会直接报错无法创建。

---

## 六、高频命令速查与动手练习

### 6.1 本节高频命令速查

| 命令 | 简写 / 示例 | 作用 |
|---|---|---|
| `break <位置> if <条件>` | `b 47 if tick == 73` | 仅当条件表达式为真时才暂停 |
| `condition <N> [条件]` | `cond 1 reading > 80` | 动态修改已有断点的条件（省略条件则取消条件） |
| `ignore <N> <次数>` | `ignore 1 50` | 自动跳过该断点接下来的 N 次命中 |
| `commands [N] ... end` | 配合 `silent` / `printf` / `continue` | 给断点绑定命中后自动执行的脚本，实现无侵入日志 |
| `watch <表达式>` | `watch g_ctx.alarm_limit` | 监控表达式的值变化（写后暂停，打印旧值与新值） |
| `watch -l <表达式>` | `watch -l *ptr` | 按固定内存地址死盯目标内存，不受作用域切换影响 |
| `rwatch` / `awatch` | `rwatch g_ctx.alarm_limit` | 监控内存被读取 / 被任意读或写 |
| `set can-use-hw-watchpoints 0` | — | 强制关闭硬件观察点（用于观察退化为软件观察点的差异） |

### 6.2 动手练习

1. **给 `commands` 加上自动查调用栈**：把第 47 行的条件改成 `reading > 90`，在 `commands` 里除了 `printf`，再加一行 `bt 2`（只打印前 2 层栈帧）和 `continue`，观察程序自动输出的带栈帧追踪日志。
2. **用 `set var` 现场修复越界并验证 `bad_count == 3`**：结合实验 03 学过的 `set var`，在第 45 行设条件断点 `break 45 if tick == 64`，停住后执行 `set var slot = 0` 与 `set var store_val = reading`，然后 `continue`，确认最终输出 `[summary] total ticks=100, bad_count=3, alarm_limit=80` 且不再报 `[ERROR]`。
3. **亲眼观察局部变量观察点的作用域自动删除**：在 `run_tick` 设断点并 `run`，执行 `watch reading`，再连续敲两次 `finish` 离开 `run_tick`，观察 GDB 打印的自动删除提示信息。
4. **对比硬件观察点与软件观察点**：`start` 后先执行 `set can-use-hw-watchpoints 0`，再执行 `watch g_ctx.alarm_limit`，观察 `info breakpoints` 中 `Type` 列如何从 `hw watchpoint` 变成 `watchpoint`，再按 `continue` 感受两者的速度差异。

---

## 下一步

前面 4 节的程序都在终端里乖乖跑完、自己停在断点上。但真实线上和嵌入式设备里，程序经常 **直接段错误（`SIGSEGV`）崩掉、被信号杀掉**，甚至崩溃发生在没有装 GDB 的生产环境或开发板上，只留下一份 **Core Dump 现场文件**。

下一节 **实验 05 · 信号拦截、Core Dump 事后分析与 `gcore` 活体转储** 将进入 `lab-vm` 靶机，亲手捕获真实崩溃现场并完成跨环境事后破案。

返回模块首页：[03 - GDB 源码级与远程调试](../README.md)
