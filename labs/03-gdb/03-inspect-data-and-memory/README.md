# 实验 03：透视变量、结构体、数组与裸内存

> **目标**：掌握 `print` 的进制格式化与指针数组切片（`*ptr@N`）；学会用 `ptype /o` 看清结构体字节偏移与对齐空洞；掌握 `display` 自动追踪变量变化；吃透 `x/` 裸内存查看命令与小端字节序；学会用 `set var` 和 `call` 在不重新编译的情况下现场验证修复猜想。
>
> **预计耗时**：35 ~ 50 分钟
>
> **前置实验**：[实验 02：单步执行控制、TUI 分屏与调用栈分析](../02-stepping-and-call-stack/)

---

## 一、小背景与实验代码速览

### 1.1 先把实验程序编出来跑一遍

假设你在排查一个设备数据帧校验程序 [frame_inspect.c](frame_inspect.c)：它组装一帧传感器数据 `DeviceFrame`（包含帧标记、协议魔数、状态标志、设备名指针和指向堆上 6 个采样值的数组指针），然后送进 `validate_frame()` 校验。

进入本实验目录并编译运行：

```bash
cd /home/debug-learning-lab/labs/03-gdb/03-inspect-data-and-memory
make
./frame_inspect
```

运行输出：

```text
[frame] name=temp-sensor-01 tag='A' magic=0x12345678 flags=0x0005 cnt=6
[check] FAIL: sample[4] = -999 (out of range 0..100)
[result] frame rejected (err=-1)
```

程序因为第 4 号采样值为 `-999` 拒收了这帧数据。实际排障中遇到结构体和指针时，很快会碰上四个绕不开的问题：

1. `validate_frame(const DeviceFrame *f)` 里只有指针 `f` 和 `f->samples`，直接 `print` 只会给出一串十六进制地址，怎么一次把整个结构体和指针后面的 6 个元素看全？
2. `DeviceFrame` 里 6 个字段加起来是 `1 + 4 + 2 + 2 + 8 + 8 = 25` 字节，它在内存里实际占多少字节？`0x12345678` 在真实内存字节里怎么排列？
3. 在 `for` 循环里检查每个采样值时，不想每次停住都手动敲 `print`，怎么让 GDB 自动打印？
4. 如果怀疑只要把 `sample[4]` 改成正常值 `24` 校验就会通过，能不能 **先不改源码、不重新编译**，直接在 GDB 里改内存验证？

### 1.2 先看懂实验代码与内存关系

开始调试前，先看一遍 [frame_inspect.c](frame_inspect.c) 的核心结构与关键行号：

```c
// ① 设备帧结构体（故意混排 1/4/2/2/8/8 字节字段，方便观察内存对齐与小端序）
 8  typedef struct {
 9      uint8_t tag;          // 1 字节：帧标记 'A' (0x41)
10      uint32_t magic;       // 4 字节：协议魔数 0x12345678
11      uint16_t flags;       // 2 字节：状态位掩码 0x0005 (二进制 0000 0101)
12      uint16_t sample_cnt;  // 2 字节：采样数量 6
13      const char *name;     // 8 字节：指向只读字符串 "temp-sensor-01"
14      int *samples;         // 8 字节：指向堆上 6 个 int 的数组
15  } DeviceFrame;

// ② 计算采样均值（正常只有校验通过后才会被 main 调用，后面会用 GDB 的 call 提前调用它）
18  int calc_sample_avg(const DeviceFrame *f) { ... }

// ③ 帧校验函数（后面会在第 31 行和循环体第 37 行设断点）
29  int validate_frame(const DeviceFrame *f) {
31      if (f->magic != 0x12345678U) { ... return -1; }
36      for (int i = 0; i < f->sample_cnt; i++) {
37          int val = f->samples[i];          // 后面在这里用 display 自动盯 i 和 samples[i]
38          if (val < 0 || val > 100) { ... return -1; }
42      }
44      return 0;
45  }
```

`main()`（第 47 ~ 80 行）做了三件事：
- 用 `malloc` 在 **堆（heap）** 上分配 6 个 `int`，填入 `{21, 24, 23, 25, -999, 26}`；
- 在 **栈（stack）** 上定义 `DeviceFrame frame`，先用 `memset(&frame, 0, sizeof(frame))` 把整块结构体清零（这样编译器插入的填充字节也全是 `0x00`，方便后面观察），再填入各个字段；
- 调用 `validate_frame(&frame)`，若返回 `0` 再调用 `calc_sample_avg(&frame)` 打印平均值。

程序运行到 `validate_frame` 时，数据在进程内存里的位置关系如下：

```mermaid
flowchart LR
    PTR["参数 f（栈上指针）"] -->|"指向 &frame"| FRAME["frame 结构体（栈上 32 字节）"]
    FRAME -->|"name 指针"| RODATA["只读数据段 .rodata：temp-sensor-01"]
    FRAME -->|"samples 指针"| HEAP["堆内存 Heap：{21, 24, 23, 25, -999, 26}"]

    style PTR fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style FRAME fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style RODATA fill:#fef3c7,stroke:#d97706,color:#78350f
    style HEAP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

## 二、`print` 进阶：结构体美化、进制格式化与指针数组切片

启动 GDB 并在 `validate_frame` 入口停下来：

```bash
gdb -q ./frame_inspect
```

```text
(gdb) break validate_frame
Breakpoint 1 at 0x12a9: file frame_inspect.c, line 31.

(gdb) run
[frame] name=temp-sensor-01 tag='A' magic=0x12345678 flags=0x0005 cnt=6
Breakpoint 1, validate_frame (f=0x7fffffffeae0) at frame_inspect.c:31
31	    if (f->magic != 0x12345678U) {
```

### 2.1 打印结构体与美化排版

先试试直接打印 `f` 和 `*f`，再打开 `set print pretty on` 对比：

```text
(gdb) print f
$1 = (const DeviceFrame *) 0x7fffffffeae0

(gdb) print *f
$2 = {tag = 65 'A', magic = 305419896, flags = 5, sample_cnt = 6, name = 0x555555556064 "temp-sensor-01", samples = 0x5555555592a0}

(gdb) set print pretty on
(gdb) print *f
$3 = {
  tag = 65 'A',
  magic = 305419896,
  flags = 5,
  sample_cnt = 6,
  name = 0x555555556064 "temp-sensor-01",
  samples = 0x5555555592a0
}
```

读懂这三段输出里的细节：

- `print f` 打印的是 **指针变量本身的值**（类型 `(const DeviceFrame *)` + 栈地址 `0x7fffffffeae0`）；加上 `*`（`print *f`）才会解引用打印结构体里的全部字段；
- `tag = 65 'A'`：因为 `uint8_t` 本质是 `unsigned char`，GDB 贴心地同时打印了十进制 `65` 和对应 ASCII 字符 `'A'`；
- `magic = 305419896`：`print` 默认用十进制显示整数，一眼根本看不出它是不是 `0x12345678`；
- `name = 0x555555556064 "temp-sensor-01"`：对于 `char *`，GDB 会顺手帮你把地址里的字符串内容也印出来；
- `set print pretty on`：让结构体每个字段独占一行并缩进，看几十个字段的大型内核/驱动结构体时几乎必开。

### 2.2 用 `/x`、`/t`、`/c` 切换输出进制

在 `print`（简写 `p`）后面紧跟 `/格式符`，就能按需要的进制显示同一个值：

```text
(gdb) print /x f->magic
$4 = 0x12345678

(gdb) print /t f->flags
$5 = 101

(gdb) print /c f->tag
$6 = 65 'A'
```

常用格式符速查（记住这 5 个就够日常 95% 场景）：

| 格式符 | 含义 | 常见用途 |
|---|---|---|
| `/x` | 十六进制（hex） | 看协议魔数、内存地址、寄存器、位掩码 |
| `/t` | 二进制（two） | 排查硬件状态寄存器或 `flags` 哪一位被置 1（如 `101` 一眼看出 bit0 和 bit2 为 1） |
| `/d` / `/u` | 有符号 / 无符号十进制 | 排查负数溢出或无符号回绕 |
| `/c` | 字符形式 | 看字节对应的 ASCII 字符 |
| `/s` | 字符串形式 | 按以 `\0` 结尾的字符串打印 |

### 2.3 指针指向数组怎么看全？用 `*ptr@N` 切片！

在 C 语言里，动态申请的数组或传进函数的数组，在函数里都只是一个普通指针（这里是 `int *samples`）。看直接 `print` 会发生什么：

```text
(gdb) print f->samples
$7 = (int *) 0x5555555592a0

(gdb) print *f->samples
$8 = 21

(gdb) print *f->samples@6
$9 = {21, 24, 23, 25, -999, 26}

(gdb) print f->samples[2]@4
$10 = {23, 25, -999, 26}
```

拆解这四条输出（这是 C 调试里最实用的技巧之一）：

- `print f->samples`：只打印堆首地址 `0x5555555592a0`，看不到元素；
- `print *f->samples`：解引用后只看到第 0 个元素 `21`；
- **`print *f->samples@6`**：`@N` 是 GDB 专属的 **数组切片语法**，表示“从 `*f->samples` 这个位置开始，按 `int` 类型连续打印 6 个元素”，瞬间看到完整数组 `{21, 24, 23, 25, -999, 26}`；
- **`print f->samples[2]@4`**：从下标 `2` 开始往后切 4 个元素，得到 `{23, 25, -999, 26}`，排查大数组局部区域非常顺手。

---

## 三、透视类型布局与循环盯梢：`ptype /o` 与 `display`

### 3.1 `whatis`、`ptype` 与 `ptype /o`：看清结构体 7 字节空洞去哪了

继续在同一个会话里，用三条命令查变量和结构体的类型定义：

```text
(gdb) whatis f
type = const DeviceFrame *

(gdb) ptype DeviceFrame
type = struct {
    uint8_t tag;
    uint32_t magic;
    uint16_t flags;
    uint16_t sample_cnt;
    const char *name;
    int *samples;
}

(gdb) ptype /o DeviceFrame
type = struct {
/*      0      |       1 */    uint8_t tag;
/* XXX  3-byte hole      */
/*      4      |       4 */    uint32_t magic;
/*      8      |       2 */    uint16_t flags;
/*     10      |       2 */    uint16_t sample_cnt;
/* XXX  4-byte hole      */
/*     16      |       8 */    const char *name;
/*     24      |       8 */    int *samples;

                               /* total size (bytes):   32 */
                             }
```

逐项读懂这三条命令的差别和输出：

1. **`whatis f`**：只告诉你最表层的类型名 `const DeviceFrame *`（不展开 `typedef` 内部）；
2. **`ptype DeviceFrame`**：展开完整结构体字段定义；
3. **`ptype /o DeviceFrame`**（`/o` = offset，极度好用！）：在每个字段左侧打印 **`/* 字节偏移 | 占用字节数 */`**，并直接标出编译器为了内存对齐塞进去的空洞：
   - `tag` 在偏移 `0`，占 1 字节；下一个字段 `magic` 是 4 字节整数，需要 4 字节对齐，所以偏移 `1 ~ 3` 插入了 **`3-byte hole`**；
   - `flags`（偏移 `8`）和 `sample_cnt`（偏移 `10`）各占 2 字节，正好紧挨着；
   - 下一个字段 `const char *name` 在 64 位系统上是 8 字节指针，需要 8 字节对齐，所以偏移 `12 ~ 15` 又插入了 **`4-byte hole`**；
   - 最终总大小 **`total size (bytes): 32`**（25 字节有效数据 + 7 字节填充空洞）。

### 3.2 `display`：每次停住自动打印指定表达式

如果你想跟踪 `validate_frame` 里的 `for` 循环（第 36 ~ 42 行），又不想每走一步都手动敲 `print i` 和 `print f->samples[i]`，可以用 **`display`** 把表达式钉在屏幕上。

为了聚焦循环体，先清掉旧断点、在第 37 行设断点并重跑：

```text
(gdb) delete
(gdb) break 37
Breakpoint 2 at 0x5555555552e4: file frame_inspect.c, line 37.

(gdb) run
Breakpoint 2, validate_frame (f=0x7fffffffeae0) at frame_inspect.c:37
37	        int val = f->samples[i];

(gdb) display i
1: i = 0

(gdb) display f->samples[i]
2: f->samples[i] = 21

(gdb) info display
Auto-display expressions now in effect:
Num Enb Expression
1:   y  i
2:   y  f->samples[i]
```

现在每次敲 `continue`（进入下一轮循环），GDB 停住后都会自动汇报这两个表达式的最新值：

```text
(gdb) continue
Breakpoint 2, validate_frame (f=0x7fffffffeae0) at frame_inspect.c:37
37	        int val = f->samples[i];
1: i = 1
2: f->samples[i] = 24

(gdb) continue
Breakpoint 2, validate_frame (f=0x7fffffffeae0) at frame_inspect.c:37
37	        int val = f->samples[i];
1: i = 2
2: f->samples[i] = 23

(gdb) undisplay 1
(gdb) info display
Auto-display expressions now in effect:
Num Enb Expression
2:   y  f->samples[i]
```

看懂输出里的几个细节：
- `1: i = 0`、`2: f->samples[i] = 21`：前面的 `1:`、`2:` 是自动显示项的编号；
- `info display` 的 `Enb` 列（`y`/`n`）同样支持 `disable display 1` 暂时关闭，或用 `undisplay 1` 删除 1 号项（直接敲 `undisplay` 不带编号会清空全部）；
- 如果离开了当前函数作用域（`i` 不再存在），GDB 会跳过无法求值的 `display` 项，不会报错中断调试。

---

## 四、直接透视裸内存：`x/` 命令、对齐空洞与小端字节序

`print` 依赖变量类型和调试符号；但排查网络协议包、DMA 缓冲区、数组越界踩内存、或者 `void *` 未知内存块时，我们需要直接按地址扒开原始字节——这就是 **`x/`**（examine）命令的主场。

### 4.1 记住 `x/` 的通用格式：`x/<N><F><U> <地址>`

`x/` 后面的三个字母顺序可以互换，但习惯按 **数量（N）+ 格式（F）+ 单位（U）** 来记：

| 槽位 | 常见选项 | 含义 |
|---|---|---|
| **`N`（数量）** | 正整数（如 `16`、`4`、`6`） | 连续打印多少个“单位” |
| **`F`（格式）** | `x` 十六进制、`d` 有符号十进制、`u` 无符号、`t` 二进制、`c` 字符、`s` 字符串、`i` 汇编指令 | 用什么格式解释这些字节 |
| **`U`（单位）** | **`b`**（1 字节 byte）、**`h`**（2 字节 halfword）、**`w`**（4 字节 word）、**`g`**（8 字节 giant） | 每个单元读几个字节 |

举几个日常最常用的组合：
- `x/16xb addr`：从 `addr` 开始，按 **1 字节** 为单位，以十六进制打印 **16 个**字节；
- `x/4xw addr`：按 **4 字节（32 位）** 为单位，以十六进制打印 **4 个**字；
- `x/4gx addr`：按 **8 字节（64 位）** 为单位，以十六进制打印 **4 个**巨字（看 64 位指针最常用）；
- `x/s addr`：把 `addr` 当作 C 字符串打印，直到遇到 `\0`。

### 4.2 亲眼验证 `DeviceFrame` 的 32 字节裸内存与小端字节序

把刚才的 `display` 清掉（或新开 `gdb -q ./frame_inspect`），停在 `validate_frame` 第 31 行，依次用四种单位查看指针 `f` 指向的同一块 32 字节内存：

```text
(gdb) x/16xb f
0x7fffffffeae0:	0x41	0x00	0x00	0x00	0x78	0x56	0x34	0x12
0x7fffffffeae8:	0x05	0x00	0x06	0x00	0x00	0x00	0x00	0x00

(gdb) x/4xw f
0x7fffffffeae0:	0x00000041	0x12345678	0x00060005	0x00000000

(gdb) x/4gx f
0x7fffffffeae0:	0x1234567800000041	0x0000000000060005
0x7fffffffeaf0:	0x0000555555556064	0x00005555555592a0
```

把这三段输出和上一节 `ptype /o DeviceFrame` 的偏移表对照起来看，下面这张字节地图会让你彻底吃透内存对齐与小端字节序：

```mermaid
flowchart TD
    B0["+0 (1B)  tag = 0x41 ('A')"]
    B1["+1 ~ +3 (3B)  对齐填充：00 00 00"]
    B4["+4 ~ +7 (4B)  magic = 0x12345678（小端字节：78 56 34 12）"]
    B8["+8 ~ +9 (2B)  flags = 0x0005（小端字节：05 00）"]
    B10["+10 ~ +11 (2B)  sample_cnt = 6（小端字节：06 00）"]
    B12["+12 ~ +15 (4B)  对齐填充：00 00 00 00"]
    B16["+16 ~ +23 (8B)  name 指针 = 0x555555556064"]
    B24["+24 ~ +31 (8B)  samples 指针 = 0x5555555592a0"]

    B0 --> B1 --> B4 --> B8 --> B10 --> B12 --> B16 --> B24

    style B0 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style B1 fill:#f1f5f9,stroke:#64748b,color:#334155
    style B4 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style B8 fill:#fef3c7,stroke:#d97706,color:#78350f
    style B10 fill:#fef3c7,stroke:#d97706,color:#78350f
    style B12 fill:#f1f5f9,stroke:#64748b,color:#334155
    style B16 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style B24 fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

逐条拆解刚才的三段 `x/` 输出：

1. **`x/16xb f`（单字节视图，最真实地看到 RAM 里的原始字节）**：
   - 左侧 `0x7fffffffeae0:` 和 `0x7fffffffeae8:` 是每一行首字节的内存地址（每行 8 字节，相差 `8`）；
   - `+0` 字节是 `0x41`（即字符 `'A'`）；`+1 ~ +3` 是全 `0x00` 的 **3 字节对齐空洞**；
   - `+4 ~ +7` 是 **`0x78  0x56  0x34  0x12`**——为什么 `0x12345678` 在内存里倒过来了？因为 x86-64（以及常见 Linux ARM64）采用 **小端字节序（Little-Endian）**：数值的低位字节（`0x78`）存放在低地址，高位字节（`0x12`）存放在高地址；
   - `+8 ~ +9` 是 `0x05  0x00`（`flags = 0x0005`），`+10 ~ +11` 是 `0x06  0x00`（`sample_cnt = 6`），`+12 ~ +15` 是全 `0x00` 的 **4 字节对齐空洞**。
2. **`x/4xw f`（按 4 字节字合起来读）**：
   - 把 `+4 ~ +7` 的 `78 56 34 12` 按小端序拼成一个 32 位整数，正好还原出 **`0x12345678`**；
   - 把 `+8 ~ +11` 的 `05 00 06 00` 拼成一个 32 位整数，得到 `0x00060005`（高 16 位是 `sample_cnt = 0x0006`，低 16 位是 `flags = 0x0005`）。
3. **`x/4gx f`（按 8 字节巨字读完整个 32 字节结构体）**：
   - 第二行 `0x7fffffffeaf0:`（即 `+16` 和 `+24` 偏移）读出的两个 64 位值分别是 **`0x0000555555556064`** 和 **`0x00005555555592a0`**——回头核对第 2.1 节 `print *f` 里的 `name` 和 `samples`，分毫不差！

再顺手用 `x/` 直接顺着这两个指针去看堆数组和只读字符串：

```text
(gdb) x/6dw f->samples
0x5555555592a0:	21	24	23	25
0x5555555592b0:	-999	26

(gdb) x/s f->name
0x555555556064:	"temp-sensor-01"
```

拆解这两条输出：
- `x/6dw f->samples`：从堆地址 `0x5555555592a0` 起，按 **4 字节有符号十进制（`dw`）** 读 6 个整数；第一行 4 个 `int` 共占 16 字节（`0x10`），所以第二行地址正好从 `0x5555555592b0` 开始，清晰列出 `-999` 和 `26`；
- `x/s f->name`：把 `0x555555556064` 当作以 `\0` 结尾的字符串打印出来（注意：如果某块字符缓冲区末尾漏了 `\0`，`x/s` 会一直往后读出乱码，此时改用 `x/16cb` 指定精确字节数更安全）。

> **关于地址数值**：上述 `0x7fffffffeae0`、`0x5555555592a0` 等是本环境关闭 ASLR 时的示例地址；如果你的环境开启了 ASLR，具体十六进制地址会不同，但偏移规律（`+0`、`+4`、`+8`、`+16`、`+24`）和小端字节排列始终一致。

---

## 五、不改代码现场验证猜想：`set var` 与 `call`

回到开篇的第四个问题：我们怀疑仅仅是 `f->samples[4]` 被异常值 `-999` 污染了，只要改成正常读数 `24`，整个校验和均值计算就能通过。

不用退 GDB、不用改 `.c` 文件、不用重新 `make`，直接在当前停在 `validate_frame` 第 31 行的现场做一次“热修验证”：

```text
(gdb) print *f->samples@6
$1 = {21, 24, 23, 25, -999, 26}

(gdb) set var f->samples[4] = 24

(gdb) print *f->samples@6
$2 = {21, 24, 23, 25, 24, 26}

(gdb) call calc_sample_avg(f)
$3 = 23

(gdb) continue
[result] frame OK, avg=23
[Inferior 1 (process ...) exited normally]

(gdb) quit
```

拆解这一套组合拳的输出与注意点：

1. **`set var f->samples[4] = 24`**：通过 `ptrace()` 直接改写目标进程堆内存里第 4 号元素的值；紧接着 `print *f->samples@6` 确认已变成 `{21, 24, 23, 25, 24, 26}`。
   - **为什么推荐写 `set var` 而不是简写 `set`？** 因为 `set` 也是 GDB 修改自身配置项的命令（例如 `set print pretty on`、`set width 80`）。如果你的 C 变量恰好叫 `width` 或 `args`，直接写 `set width = 10` 会被 GDB 当成改终端宽度，而加上 `var`（`set var width = 10`）就能明确告诉 GDB“我要改的是程序里的变量”。
2. **`call calc_sample_avg(f)`**：在程序暂停期间，让目标进程临时执行一次 `calc_sample_avg(f)`，并把返回值打印出来（`$3 = 23`，即 `(21+24+23+25+24+26)/6 = 143/6 = 23`）。
3. **`continue`**：放行后，`validate_frame` 顺利返回 `0`，`main()` 输出 `[result] frame OK, avg=23`，猜想当场验证完毕。

> **两个使用边界**：
> - `set var` 只修改 **当前进程内存中的数值**，程序退出后不会改动源码或可执行文件；
> - `call` 会 **真实执行被调用函数的机器码**——如果函数里修改了全局变量、申请了内存、或者中途触发了断点/段错误，都会真实影响当前的调试现场，尽量只对纯读取或已知无副作用的辅助函数使用。

---

## 六、高频命令速查与动手练习

### 6.1 本节高频命令速查

| 命令 | 简写 | 作用 |
|---|---|---|
| `set print pretty on` | — | 开启结构体多行缩进美化显示 |
| `print /x`、`/t`、`/d`、`/c` | `p /x` 等 | 按十六进制 / 二进制 / 十进制 / 字符格式化打印 |
| `print *ptr@N` | `p *ptr@N` | 把指针当数组，连续打印从 `ptr` 开始的 `N` 个元素 |
| `whatis <表达式>` | — | 查看表达式最表层的类型名 |
| `ptype <类型>` / `ptype /o <结构体>` | — | 展开类型定义 / 查看结构体每个字段的偏移量与对齐空洞 |
| `display <表达式>` / `info display` / `undisplay <N>` | `disp` | 每次暂停自动打印 / 查看列表 / 删除自动打印项 |
| `x/<N><F><U> <地址>` | — | 按指定数量、格式、单位直接查看裸内存（如 `x/16xb`、`x/4xw`、`x/s`） |
| `set var <变量> = <值>` | — | 运行时临时修改变量或内存值，现场验证猜想 |
| `call <函数(参数)>` | — | 在暂停现场临时调用程序里的函数并打印返回值 |

### 6.2 动手练习

1. **用 `x/4xb` 单独验证 `-999` 的补码与小端序**：停在 `validate_frame` 时，先用 `print /x f->samples[4]` 看 `-999` 的 32 位十六进制补码（`0xfffffc19`），再用 `x/4xb &f->samples[4]` 核对内存里的 4 个字节是不是 `0x19  0xfc  0xff  0xff`。
2. **尝试修改 `magic` 触发魔数校验失败**：停在 `validate_frame` 第 31 行，执行 `set var ((DeviceFrame *)f)->magic = 0xdeadbeef`，然后 `continue`，观察程序如何走入 `bad magic` 分支（思考：为什么这里需要强转去掉 `const`？）。
3. **体验结构体字段重排如何省掉填充空洞**：尝试把 `frame_inspect.c` 中 `DeviceFrame` 的 `uint8_t tag;` 移到 `sample_cnt` 后面（或者末尾），重新编译并用 `ptype /o DeviceFrame` 观察结构体总大小从 32 字节变成多少字节。
4. **用 `display` + `set var` 联调循环**：在第 37 行设断点并 `display i` 与 `display f->samples[i]`，一路 `continue` 走到 `i = 4` 时用 `set var f->samples[4] = 30`，再 `continue` 看循环是否顺利跑完。

---

## 下一步

现在你已经能把任意结构体、指针数组和裸内存字节看得清清楚楚。但真实工程里经常遇到更棘手的场景：
- 循环要跑 1000 次，只有第 735 次或者 `id == 42` 时才出错，总不能敲 735 次 `continue` 吧？
- 某个全局变量不知被哪行代码、甚至哪个数组越界偷偷改坏了，根本不知道断点该打在哪一行，怎么让 CPU 在“那块内存被写入的那一瞬间”自动抓现行？

下一节 **实验 04 · 条件断点、自动化断点命令与硬件观察点** 将带你拿下这两项排障利器。

返回模块首页：[03 - GDB 源码级与远程调试](../README.md)
