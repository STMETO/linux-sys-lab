# 实验 01：为什么越界没崩溃？ASan 影子内存原理与堆/栈/全局越界排障

> **目标**：理解为什么 C 语言几字节的小越界不会触发操作系统 `SIGSEGV` 段错误；搞懂 AddressSanitizer（ASan）的 **红区隔离带（Redzone）**、**8:1 影子内存（Shadow Memory）** 与编译期插桩原理；掌握“三段式阅读法”逐行拆解 ASan 报错与影子字节地图，一次拿下堆越界、栈越界与全局越界排障。
>
> **预计耗时**：40 ~ 55 分钟
>
> **前置知识**：[模块 02 实验 01：ELF 内存段与虚拟页](../../02-elf-and-linking/01-elf-anatomy/)、[模块 03 实验 04：硬件观察点抓越界](../../03-gdb/04-conditional-breaks-and-watchpoints/)

---

## 一、小背景与实验代码速览

### 1.1 亲眼看看：三次数组越界，为什么程序一次都没崩？

很多刚写 C 语言的同学以为“数组越界就会报 `Segmentation fault`（段错误）”。我们先把本实验不带任何检测工具的普通程序 `overflow_raw` 编译出来，连续触发 **堆越界、栈越界、全局数组越界** 看看真实情况：

```bash
cd /home/debug-learning-lab/labs/04-memory/01-asan-shadow-and-overflow
make
./overflow_raw heap
./overflow_raw stack
./overflow_raw global
```

运行输出：

```text
[heap] serial=ABCDEFGHIJ (exit without crash!)
[stack] scores[0]=10, guard_note=7 (exit without crash!)
[global] g_calib_table[4] = 651458208 (exit without crash!)
```

三次越界 **全部风平浪静、以退出码 `0` 正常结束**：
- `heap` 模式往 10 字节堆块写了第 11 个字节，没崩；
- `stack` 模式往 4 元素局部数组写了第 5 个位置，没崩；
- `global` 模式从 4 元素全局数组越界读出第 5 个位置，直接把内存里毫不相干的垃圾值 `651458208` 当成正常校准系数用了，也没崩！

这种“当时不报错、带着脏数据继续跑，等几千行之后才在别处莫名崩溃或算错账”的问题，正是 C 语言排障最耗时间的噩梦。

### 1.2 先看懂实验代码与两个编译产物

[Makefile](Makefile) 用同一份 [overflow_demo.c](overflow_demo.c) 编译了两个可执行文件：
- **`overflow_raw`**：普通 `gcc -Wall -Wextra -g -O0`；
- **`overflow_asan`**：加上了 **`-O1 -fsanitize=address -fno-omit-frame-pointer`**。

先浏览一遍 [overflow_demo.c](overflow_demo.c) 的三个越界函数与关键行号：

```c
// 全局数组：4 个 int 共占 16 字节，合法下标只有 0 ~ 3
 7  static int g_calib_table[4] = {100, 105, 110, 115};

// ① 堆越界写：malloc(10) 合法下标是 0 ~ 9，但循环条件误写成 i <= write_len (10)
12  static void demo_heap_overflow(int write_len) {
15      char *sn = (char *)malloc(10);          // 分配第 15 行（故意选非 8 倍数的 10 字节）
21      for (int i = 0; i <= write_len; i++) {
22          sn[i] = (i == write_len) ? '\0' : ('A' + i);   // i=10 时越界写第 11 字节！
23      }
...
26      free(sn);
27  }

// ② 栈越界写：局部数组 scores[4] 合法下标 0 ~ 3，传入 idx=4 越过右边界
32  static void demo_stack_overflow(int idx, int val) {
34      int scores[4] = {10, 20, 30, 40};       // 定义在第 34 行，共 16 字节
35      int guard_note = 7;
38      scores[idx] = val;                      // 第 38 行：idx=4 越界写入 4 字节！
...
42  }

// ③ 全局越界读：传入 idx=4，不仅越界“写”是 bug，越界“读”同样是危险缺陷
47  static void demo_global_overflow(int idx) {
50      int factor = g_calib_table[idx];        // 第 50 行：越界读取 4 字节！
51      printf("[global] g_calib_table[%d] = %d ...\n", idx, factor);
52  }
```

`main()`（第 54 ~ 70 行）根据命令行参数 `heap`、`stack`、`global` 分别调用上面三个函数。

---

## 二、底层原理：为什么内核管不住，而 ASan 能精确到 1 字节？

### 2.1 为什么越界几字节不会触发 `SIGSEGV` 段错误？

CPU 的内存管理单元（MMU）和 Linux 内核检查内存访问权限时，最小粒度是 **一整张虚拟内存页（Page，通常为 4096 字节 = 4 KB）**：

```mermaid
flowchart LR
    subgraph PAGE["同一张已映射的 4 KB 可读写堆内存页"]
        M1["sn[0..9]（你申请的 10 字节）"]
        M2["偏移 +10（越界写入的 1 字节）"]
        M3["相邻的 malloc 元数据或其他变量"]
    end
    UNMAP["未映射的虚拟地址区域"]

    M2 -->|"仍在合法 4KB 页内：CPU 放行，绝不触发 SIGSEGV"| M3
    UNMAP -->|"只有跨页访问未映射区，才会触发 SIGSEGV"| ERR["内核发送段错误"]

    style M1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style M2 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style M3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style UNMAP fill:#f1f5f9,stroke:#64748b,color:#334155
    style ERR fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

只要越界的那几个字节没有刚好跨出这张 4 KB 内存页的边界，硬件和内核就认为这次读写完全合法！想抓到 1 字节级别的越界，只能在软件层面自己建一套更精细的“字节账本”。

### 2.2 ASan 的三大核心机制：红区 + 8:1 影子内存 + 编译插桩

开启 `-fsanitize=address` 后，编译器与运行时库 `libasan` 配合做了三件事：

1. **铺设红区隔离带（Redzone）**：
   ASan 接管了 `malloc` / `free`，并在编译期改造了栈帧与全局变量布局，在每个数组或堆块的 **左、右两侧都垫上一圈禁止访问的隔离带（Redzone，并标记为“中毒 Poisoned”）**。只要代码越过边界哪怕 1 字节，立刻一脚踩进红区。
2. **8:1 影子内存账本（Shadow Memory）**：
   程序每 **8 字节** 对齐的真实应用内存，都在一块专门预留的“影子内存区”里对应 **1 字节** 的状态记录（映射极快，只需把真实地址右移 3 位再加上固定偏移：`ShadowAddr = (Addr >> 3) + Offset`）。

以刚才 `demo_heap_overflow` 里的 **`malloc(10)`** 为例，看看 10 字节是怎么精确记账到 1 字节的：

```mermaid
flowchart TD
    subgraph APP["真实应用内存（每格 8 字节）"]
        A0["左侧 16B 堆红区（禁止访问）"]
        A1["sn[0..7]（前 8 字节，全部合法）"]
        A2["sn[8..9] 合法 (2B) + 右侧 6B 禁区"]
        A3["右侧堆红区（禁止访问）"]
    end

    subgraph SHD["8:1 影子内存（每格 1 字节，记录上面 8 字节有几个合法）"]
        S0["fa  fa（堆红区）"]
        S1["00（8 字节全合法）"]
        S2["02（仅前 2 字节合法！）"]
        S3["fa  fa（堆红区）"]
    end

    A0 --> S0
    A1 --> S1
    A2 --> S2
    A3 --> S3

    style A0 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style A1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style A2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style A3 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style S0 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style S1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style S2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S3 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

记住影子字节的编码规则，后面任何 ASan 报告底部的十六进制表都能一眼看穿：

| 影子字节值 | 含义 |
|---|---|
| **`00`** | 对应的 8 个应用字节 **全部合法可访问** |
| **`01 ~ 07`（记为 `k`）** | 对应的 8 个字节里 **只有前 `k` 个字节合法**，后 `8 - k` 个字节越界！（如 `malloc(10)` 的第 2 组记为 `02`） |
| **`fa`** | 堆红区（Heap redzone）—— 堆块两侧的越界隔离带 |
| **`f1` / `f2` / `f3`** | 栈左红区 / 栈变量间中红区 / 栈右红区（Stack left / mid / right redzone） |
| **`f9`** | 全局变量红区（Global redzone） |
| **`fd` / `f8` / `f5`** | 已释放堆内存 / 离开作用域栈内存 / 函数返回后栈内存（下一节实验 02 主角） |

3. **编译期访存插桩（Instrumentation）**：
   GCC 编译源码时，会在 **每一次内存读/写指令之前** 自动插入几条查账指令：先读取目标地址对应的 1 字节影子内存，若合法则放行执行原读写，若踩中红区则立刻输出详细案情报告并终止程序。

```mermaid
flowchart LR
    RW["代码中每次内存读/写（如 sn[i] = ...）"] --> CHK["插桩指令：查 (Addr 右移 3) + Offset 处的影子字节"]
    CHK -->|"等于 00，或页内偏移小于 k"| OK["合法：执行原本的内存读写"]
    CHK -->|"为负数红区，或页内偏移大于等于 k"| ABORT["越界！打印三段式案情报告并立刻中止"]

    style RW fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style CHK fill:#fef3c7,stroke:#d97706,color:#78350f
    style OK fill:#dcfce7,stroke:#16a34a,color:#14532d
    style ABORT fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

---

## 三、实战与报告精读：三段式拆解堆、栈、全局越界

很多新手第一次见 ASan 报错会被满屏地址吓住。其实 **所有 ASan 越界报告都固定由三段组成**：
- **第一段（案发动作）**：什么错误类型？读（`READ`）还是写（`WRITE`）了几个字节？发生在哪一行代码？
- **第二段（受害对象）**：被踩的非法地址紧挨着哪块堆内存 / 哪个局部变量 / 哪个全局变量？那块内存是在哪一行分配或定义的？
- **第三段（影子地图）**：案发地址周围的 Shadow bytes 长什么样（带 **`[...]`** 方括号的就是本次踩雷的那 1 个影子字节）。

### 3.1 实战一：堆缓冲区越界写（`./overflow_asan heap`）

运行开启了 ASan 的版本：

```bash
./overflow_asan heap
```

完整核心输出如下：

```text
=================================================================
==1902126==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x50200000001a at pc 0x60ed7b73d5c2 bp 0x7ffc9229d0b0 sp 0x7ffc9229d0a0
WRITE of size 1 at 0x50200000001a thread T0
    #0 0x60ed7b73d5c1 in demo_heap_overflow .../overflow_demo.c:22
    #1 0x60ed7b73d670 in main .../overflow_demo.c:59

0x50200000001a is located 0 bytes to the right of 10-byte region [0x502000000010,0x50200000001a)
allocated by thread T0 here:
    #0 0x7bc257059887 in __interceptor_malloc ...
    #1 0x60ed7b73d56b in demo_heap_overflow .../overflow_demo.c:15
    #2 0x60ed7b73d670 in main .../overflow_demo.c:59

SUMMARY: AddressSanitizer: heap-buffer-overflow .../overflow_demo.c:22 in demo_heap_overflow
Shadow bytes around the buggy address:
  ...
=>0x0a047fff8000: fa fa 00[02]fa fa fa fa fa fa fa fa fa fa fa fa
  0x0a047fff8010: fa fa fa fa fa fa fa fa fa fa fa fa fa fa fa fa
```

按三段式逐项读懂这份报告：

1. **第一段（案发动作）**：
   - `ERROR: AddressSanitizer: heap-buffer-overflow on address 0x50200000001a`：定性为 **堆缓冲区溢出**，非法地址是 `0x50200000001a`；
   - **`WRITE of size 1 ... thread T0`**：主线程（`T0`）试图往这个地址 **写入 1 个字节**；
   - `#0 ... in demo_heap_overflow overflow_demo.c:22`：精准指认作案代码在 `overflow_demo.c` **第 22 行**（`sn[i] = ...`）！
2. **第二段（受害对象与诞生地）**：
   - **`0x50200000001a is located 0 bytes to the right of 10-byte region [0x502000000010, 0x50200000001a)`**：注意半开区间 `[...10, ...1a)` 共 10 个合法字节（`...10 ~ ...19`），非法地址 `...1a` 位于这块 10 字节区域 **右边界往右偏移 0 字节处**——一眼就能断定是经典的 **`off-by-one`（下标多走了 1 格，`sn[10]`）**！
   - `allocated by thread T0 here: #1 ... overflow_demo.c:15`：连这块 `malloc(10)` 最初是在 **第 15 行** 申请的都帮你找出来了。
3. **第三段（影子地图核验）**：
   - 看 `=>` 箭头指着的那行：`fa fa 00[02]fa fa ...`——完美印证了我们在第 2.2 节画的原理图！
   - 左侧 `fa fa` 是 16 字节左红区；`00` 是前 8 个合法字节 `sn[0..7]`；方括号框住的 **`[02]`** 表示这 8 字节组里只有前 2 字节（`sn[8..9]`）合法，而第 22 行写到了第 3 字节（`sn[10]`），当场命中禁区报警！

### 3.2 实战二：栈缓冲区越界写（`./overflow_asan stack`）

接着运行栈越界场景：

```bash
./overflow_asan stack
```

关键输出如下：

```text
=================================================================
==1902127==ERROR: AddressSanitizer: stack-buffer-overflow on address 0x7ffebd08d5f0 at pc ...
WRITE of size 4 at 0x7ffebd08d5f0 thread T0
    #0 0x5ead953c739e in demo_stack_overflow .../overflow_demo.c:38
    #1 0x5ead953c7682 in main .../overflow_demo.c:61

Address 0x7ffebd08d5f0 is located in stack of thread T0 at offset 48 in frame
    #0 0x5ead953c7318 in demo_stack_overflow .../overflow_demo.c:33

  This frame has 1 object(s):
    [32, 48) 'scores' (line 34) <== Memory access at offset 48 overflows this variable
...
Shadow bytes around the buggy address:
=>0x100057a09ab0: 00 00 00 00 00 00 00 00 f1 f1 f1 f1 00 00[f3]f3
```

重点看栈越界报告比堆越界更贴心的两处信息：
- **`WRITE of size 4 ... overflow_demo.c:38`**：第 38 行 `scores[idx] = val;` 越界写入了 4 字节（一个 `int`）；
- **`[32, 48) 'scores' (line 34) <== Memory access at offset 48 overflows this variable`**：由于栈布局是编译器自己安排的，ASan **直接指名道姓告诉你越界的是第 34 行定义的局部变量 `'scores'`**！它在栈帧内占偏移 `[32, 48)` 共 16 字节，而你访问了偏移 `48`；
- 再核对影子字节 `f1 f1 f1 f1 00 00[f3]f3`：
  - `f1 f1 f1 f1`：`4 * 8 = 32` 字节的栈左红区（对应栈帧偏移 `0 ~ 31`）；
  - `00 00`：`2 * 8 = 16` 字节的 `scores[4]`（对应栈帧偏移 `32 ~ 47`）；
  - **`[f3]f3`**：栈右红区（从偏移 `48` 开始），`scores[4]` 一写上去正好撞在第一个 `f3` 上！

### 3.3 实战三：全局数组越界读（`./overflow_asan global`）

最后运行全局数组越界读取：

```bash
./overflow_asan global
```

关键输出如下：

```text
=================================================================
==1902128==ERROR: AddressSanitizer: global-buffer-overflow on address 0x59a72ad19290 at pc ...
READ of size 4 at 0x59a72ad19290 thread T0
    #0 0x59a72ad18558 in demo_global_overflow .../overflow_demo.c:50
    #1 0x59a72ad1865f in main .../overflow_demo.c:63

0x59a72ad19290 is located 0 bytes to the right of global variable 'g_calib_table' defined in 'overflow_demo.c:7:12' (0x59a72ad19280) of size 16
...
Shadow bytes around the buggy address:
=>0x0b356559b250: 00 00[f9]f9 f9 f9 f9 f9 00 00 00 00 00 00 00 00
```

拆解这里的三处要点：
- **`READ of size 4`**：证明 ASan 对内存读和内存写都会插桩——哪怕没有破坏内存、仅仅越界偷读了 4 个字节，同样在第 50 行当场拦停（彻底杜绝了前面 `overflow_raw` 把垃圾值 `651458208` 读进业务逻辑的隐患）；
- 第二段直接指出越界位于 `overflow_demo.c` 第 7 行第 12 列定义的全局变量 `'g_calib_table'`（16 字节）右侧 0 字节处；
- 影子字节 `00 00[f9]f9...`：`00 00` 是 16 字节的 `g_calib_table`，紧接着的 **`[f9]`** 就是全局变量专属红区（Global redzone）。

---

## 四、编译参数细节与 ASan 越界检测的真实边界

### 4.1 为什么官方推荐 `-g -O1 -fno-omit-frame-pointer` 组合？

回顾 [Makefile](Makefile) 里的编译参数，每一项都有明确分工：

| 编译参数 | 作用 |
|---|---|
| **`-fsanitize=address`** | 同时在编译期开启访存插桩，并在链接期自动链入运行时库 `libasan`（注意：**编译和链接两步都必须带上该参数**） |
| **`-g`** | 写入 DWARF 调试信息；没有 `-g` 的话，报告调用栈只会打印十六进制偏移地址，看不到文件名、行号与局部变量名 `'scores'` |
| **`-O1`** | 相比 `-O0` 消除了大量冗余栈存取，让插桩后的程序运行更快（通常仅比正常程序慢约 2 倍），同时又不像 `-O2`/`-O3` 那样过度内联打乱行号 |
| **`-fno-omit-frame-pointer`** | 强制每个函数保留帧指针寄存器（x86-64 `RBP` / ARM64 `X29`），让 ASan 在每次 `malloc`/`free` 时能极速回溯出完整的分配调用栈 |

### 4.2 客观认识 ASan 越界检测的两个边界

ASan 很强，但它不是万能魔法，以下两类越界在默认情况下 **可能抓不到**：

1. **同一个结构体内部的成员间越界**：
   例如 `struct User { char name[8]; int is_admin; };`，如果 `u.name[8] = 1;` 越界写进了紧挨着的 `u.is_admin`——由于 C 语言 ABI 严格固定了结构体内各成员的内存偏移，编译器不能在 `name` 和 `is_admin` 之间私自塞入 Redzone，整块结构体在影子内存里都是合法的 `00`，因此 ASan 默认不会报警。
2. **跨度极大、恰好飞跃整片红区的野指针偏移**：
   堆/栈变量两侧的 Redzone 宽度是有限的（常见 16 ~ 32 字节起）。如果下标一下子越界了几百字节（如 `sn[512]`），恰好跨过红区落进了另一块正在使用的合法 `00` 内存里，影子检查就会放行。

---

## 五、高频选项速查与动手练习

### 5.1 本节高频编译与运行选项速查

| 参数 / 环境变量 | 示例 | 作用 |
|---|---|---|
| `-fsanitize=address` | `gcc -g -O1 -fsanitize=address -fno-omit-frame-pointer a.c` | 开启 ASan 编译插桩与 `libasan` 链接 |
| `ASAN_OPTIONS=halt_on_error=0` | `gcc -fsanitize-recover=address ...` 配合运行期设置 | 遇到第一个越界不退出，继续往后收集更多错误（仅排查用） |
| `ASAN_OPTIONS=log_path=asan.log` | `ASAN_OPTIONS=log_path=/tmp/asan.log ./overflow_asan` | 把 ASan 报告输出到文件 `/tmp/asan.log.<PID>`，适合守护进程 |
| `ASAN_OPTIONS=redzone=64` | `ASAN_OPTIONS=redzone=64 ./overflow_asan heap` | 调大堆块两侧最小红区字节数（默认 16，调大可抓更大跨度越界，但更占内存） |

### 5.2 动手练习

1. **验证不同 `malloc` 大小对应的影子字节 `01 ~ 07`**：把 `overflow_demo.c` 第 15 行的 `malloc(10)` 改成 `malloc(13)`（并把 `main` 第 59 行的 `10` 改成 `13`），重新 `make` 后运行 `./overflow_asan heap`，预测并验证影子地图方括号里的数字是不是从 `[02]` 变成了 **`[05]`**（因为 `13 = 8 + 5`）？（练完记得改回 `10`）。
2. **测试向左越界（下溢 Underflow）**：在 `demo_heap_overflow` 里临时试一下读取 `sn[-1]`，观察报告第二段是不是从 `0 bytes to the right` 变成了 **`1 bytes to the left of 10-byte region`**，且方括号落在了左侧的 **`[fa]`** 上。
3. **对比去掉 `-g` 后的报告差异**：手动执行 `gcc -O1 -fsanitize=address overflow_demo.c -o /tmp/no_g && /tmp/no_g heap`，观察缺少 `-g` 时调用栈变成了什么样，体会为什么排障构建永远要保留 `-g`（练完删除 `/tmp/no_g`）。
4. **体验 `ASAN_OPTIONS=log_path` 落盘日志**：执行 `ASAN_OPTIONS=log_path=/tmp/asan_report ./overflow_asan stack`，用 `ls -lh /tmp/asan_report.*` 查看按 PID 自动生成的崩溃报告文件（练完删除该临时文件）。

---

## 下一步

本节解决的是 **空间边界错误**（读写超出了数组左右边界）。但在 C 语言里还有另一大类同样致命的 **时间生命周期错误**——读写的位置完全在数组合法下标之内，只可惜那块堆内存 **早就被 `free()` 掉了（Use-After-Free）**，或者那块栈变量 **已经离开了 `{}` 作用域 / 函数已经 `return` 返回了**！

下一节 **实验 02 · 生命周期灾难：UAF、作用域悬垂指针、Double-Free 与隔离区机制** 将揭开 ASan 怎么靠“延迟复用隔离区”和 `fd` / `f8` / `f5` 毒化标记把这类幽灵 bug 一网打尽。

返回模块首页：[04 - 内存故障与并发安全专题](../README.md)
