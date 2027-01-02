# 实验 05：不泄漏为何也 OOM？—— Massif 堆/栈峰值剖析与 DHAT 访问效率诊断

> **目标**：搞懂为什么 `Memcheck` / `LSan` 报告“零泄漏、零错误”的程序，放到开发板或服务器上依然会把内存撑爆被系统强杀（OOM），或者因为乱用 `malloc` 拖慢速度；学会用 **`Valgrind Massif` + `ms_print`** 看懂内存随时间涨落的山峰图、揪出最高峰时刻占内存的代码行、并用 **`--stacks=yes`** 抓住递归大栈帧；学会用 **`Valgrind DHAT`** 查出“占着大块内存却几乎不读写”和“循环里成千上万次申请释放小内存”两类隐蔽浪费。
>
> **预计耗时**：45 ~ 60 分钟
>
> **前置实验**：[实验 04：免重编二进制排障 —— Valgrind Memcheck、未初始化读取、内存重叠与四类泄漏](../04-valgrind-memcheck-and-uninit/)

---

## 一、为什么没有内存泄漏，程序还是会把内存撑爆？

### 1.1 先认识 OOM（内存耗尽强杀）与“退房查账”的盲区

在泰山派（RK3566）这类嵌入式 Linux 开发板（整机内存往往只有 `512 MB ~ 2 GB`）或限制了内存配额的容器里写程序时，经常会遇到一种让人摸不着头脑的崩溃：程序跑着跑着突然在终端蹦出一句冷冰冰的 `Killed` 就退出了，连段错误（`Segmentation fault`）都没有。

这就是触发了 Linux 内核的 **OOM Killer（Out Of Memory，内存耗尽保护机制）**：当进程实际占用的物理内存冲破了系统剩余内存或容器上限时，内核为了保住整台机器不死机，会直接给吃内存最多的进程发送 `SIGKILL`（9 号强杀信号），当场终结它。

可奇怪的是，如果你在开发机上用上一节刚学的 `Memcheck` 检查本实验的程序 `./profile_demo spike`：

```bash
cd /home/debug-learning-lab/labs/04-memory/05-massif-and-dhat-profiling
make
valgrind --leak-check=full ./profile_demo spike
```

看到的报告却显示“健康得不得了”：

```text
==219814== HEAP SUMMARY:
==219814==     in use at exit: 0 bytes in 0 blocks
==219814==   total heap usage: 67 allocs, 67 frees, 13,111,296 bytes allocated
==219814==
==219814== All heap blocks were freed -- no leaks are possible
==219814== ERROR SUMMARY: 0 errors from 0 contexts (suppressed: 0 from 0)
```

逐行看这几句关键结论：

| `Memcheck` 输出语句 | 含义解读 |
|---|---|
| `in use at exit: 0 bytes in 0 blocks` | 程序退出那一刻，没有任何一块堆内存忘了释放 |
| `total heap usage: 67 allocs, 67 frees, 13,111,296 bytes allocated` | 全程总共申请 67 次、释放 67 次，一笔不差；累计经手过约 `12.5 MB`（`13,111,296` 字节）堆内存 |
| `ERROR SUMMARY: 0 errors` | 没有越界、没有 UAF、没有未初始化使用，也没有任何内存泄漏 |

**既然一字节都没漏，放到只有 `10 MB` 可用内存的板子上怎么还会被 OOM 强杀？**

打个比方就能想明白：**假设一家停车场总共只有 10 个车位。**
- `Memcheck` 和 `LSan` 就像 **“晚上关门时的盘点员”**：只看今天一共进出多少辆车、关门时场内还有没有遗弃没开走的车。只要进了 64 辆、开走了 64 辆、关门时剩 0 辆，它就判定“零泄漏”。
- 但同样是“今天一共接待 64 辆车、关门剩 0 辆”，下面两种停车方式对车位的需求完全不同：
  - **方式 A（流式处理）**：进 1 辆车 → 办完事开走 → 再进下 1 辆车，循环 64 次。**任何时刻场内最多只占 1 个车位（128 KB）**，10 个车位绰绰有余。
  - **方式 B（攒包批处理）**：先把 **64 辆车（8 MB）同时放进场内停着不让走**，接着又开进来一辆大卡车（**4 MB** 临时工作区），等事情全办完再一次性放行所有车。虽然晚上关门时同样剩 0 辆车（零泄漏），但在中午最拥挤的那一秒，场内同时塞了 **12.5 MB**，直接把 10 MB 上限撑爆了！

```mermaid
flowchart LR
    subgraph STREAM["方式 A：流式逐帧处理 (最高只占 128 KiB)"]
        A1["malloc 1 帧 (128 KiB)"] --> A2["处理完立刻 free"]
        A2 --> A3["再处理下 1 帧 ... 循环 64 次"]
        A3 --> A4["退出时剩 0 B (安全过关)"]
    end

    subgraph BATCH["方式 B：攒包批处理 (瞬时冲上 12.51 MiB 撑爆内存!)"]
        B1["连申请 64 帧 (8 MiB)<br/>全留在内存里不释放"] --> B2["还没释放又申请 4 MiB 工作区<br/>外加 512 KiB 常驻表"]
        B2 --> B3["最后才集中 free 全部内存<br/>退出时同样剩 0 B!"]
    end

    style A1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style A2 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style A3 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style A4 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style B1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style B2 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style B3 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

### 1.2 Valgrind 三款内存工具各自解决什么问题？

为了不再只靠“关门盘点”，本实验引入 Valgrind 家族另外两款专门管 **运行期容量** 与 **使用效率** 的工具（同样无需修改源码重新编译）：

| 工具名称 | 启动参数 | 它扮演的角色 | 专门回答的问题 |
|---|---|---|---|
| **`Memcheck`** | `--tool=memcheck`（默认） | 门卫 + 打烊盘点员 | 有没有越界、UAF、未初始化读取？程序退出时有没有忘 `free` 的内存？ |
| **`Massif`** | `--tool=massif`（配 `ms_print`） | **全程水位监控摄像头** | 从启动到退出，内存水位曲线长什么样？**最高峰冲到了多少 MB？那一刻是哪几行代码占着内存？** 栈空间爆没爆？ |
| **`DHAT`** | `--tool=dhat` | **房间利用率巡检员** | 申请了那么大一块堆内存，**真正去读写了几个字节？** 有没有在循环里几千次反复 `malloc` 又瞬间 `free` 瞎折腾分配器？ |

---

### 1.3 分段看懂本实验的源码 [profile_demo.c](profile_demo.c)

动手敲命令前，先把 [profile_demo.c](profile_demo.c) 里的三个实验场景快速过一遍（代码里函数前加了 `__attribute__((noinline))`，作用是告诉编译器不要把小函数内联进调用者，这样工具打印出来的函数调用栈能和我们的 C 函数名一一对应）。

#### 场景 1：`./profile_demo spike`（第 15 ~ 67 行，模拟攒包冲爆堆内存峰值）

```c
static void process_burst_frames(void)
{
    char *frames[64] = {0};

    // 第一个循环（第 41 ~ 47 行）：只管连续 malloc 64 帧（每帧 128 KB，共 8 MB），一张都没释放！
    for (int i = 0; i < 64; i++) {
        frames[i] = (char *)malloc(128 * 1024);   // <-- 第 42 行
        ...
    }

    // 雪上加霜（第 50 行）：8 MB 帧数组还占着内存，又调用 build_temp_workspace() 申请 4 MB（第 28 行）！
    // 加上外层 load_steady_cache() 早就申请好的 512 KB 常驻表（第 17 行），此刻 12.5 MB 同时在线！
    char *ws = build_temp_workspace();
    if (ws) {
        printf("[spike] peak reached ...\n");
        free(ws);
    }

    // 第二个循环（第 57 ~ 59 行）：最后才把 64 帧全部 free 掉，导致退出时看似“零泄漏”
    for (int i = 0; i < 64; i++) {
        free(frames[i]);
    }
}
```

#### 场景 2：`./profile_demo stack`（第 73 ~ 90 行，模拟不用 `malloc` 却把栈撑爆）

```c
static int parse_nested_tlv(int depth)
{
    // 第 76 行：注意！这里没调 malloc，而是直接在函数局部变量（栈）上开了 32 KB 大数组！
    // 加 volatile 是为了防止编译器优化掉这个演示数组
    volatile char scratch[32 * 1024];
    ...
    if (depth <= 1) return (int)scratch[0];
    // 第 83 行：自己递归调用自己（从 depth=16 一路调到 1），16 层栈帧叠在一起共吃掉 512 KB 栈空间！
    return (int)scratch[0] + parse_nested_tlv(depth - 1);
}
```

#### 场景 3：`./profile_demo waste`（第 95 ~ 146 行，模拟两种隐蔽的堆内存浪费）

```c
typedef struct {
    uint32_t seq;                    // 4 字节包序号
    uint32_t payload_len;            // 4 字节载荷长度
    char     reserved_payload[4088]; // 预留了 4088 字节大肚子（整个结构体 4096 B）
} BloatedPacket;

// 坏习惯 A（第 102 ~ 121 行 alloc_bloated_packets）：
// 一口气 malloc 100 个 BloatedPacket（共 409,600 B），但每个只写了 seq 和 payload_len（8 字节）、
// 只读了 payload_len（4 字节），后面 4088 字节从头到尾碰都没碰过就 free 了！

// 坏习惯 B（第 124 ~ 138 行 churn_tiny_tokens）：
// 在 5000 次 for 循环里，每轮都 malloc(32) -> 拷 9 个字节 -> 读 1 个字节 -> 立刻 free！
// 任何时刻内存里最多只有 32 字节（根本不会触发 OOM），但让分配器白白忙活了 5000 次！
```

看懂这三段代码后，下面我们逐个用工具把它们原形毕露地抓出来。

---

## 二、实战一：用 Massif 拍下堆内存山峰图，揪出 12.5 MB 峰值元凶（`spike`）

### 2.1 先搞懂 Massif 的“两步走”用法

和 `Memcheck` 直接把报错打在屏幕上不同，`Massif` 的使用分成 **采集** 和 **看图** 两步：

```mermaid
flowchart LR
    RUN["第 1 步：valgrind --tool=massif<br/>运行程序，沿途拍几十张内存快照"] --> FILE["生成原始数据文件<br/>massif.heap.out"]
    FILE --> PRINT["第 2 步：ms_print massif.heap.out<br/>把数据文件画成字符山峰图与调用树"]

    style RUN fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style FILE fill:#fef3c7,stroke:#d97706,color:#78350f
    style PRINT fill:#dcfce7,stroke:#16a34a,color:#14532d
```

因为默认情况下 `Massif` 只拦截 `malloc / calloc / realloc / free / new / delete` 这几个分配释放函数，不去检查每一条普通内存读写指令，所以它跑起来比 `Memcheck` 快得多。

现在直接执行这两条命令（参数含义紧接着在下方结合输出一起解释）：

```bash
valgrind --tool=massif --time-unit=B --massif-out-file=massif.heap.out ./profile_demo spike
ms_print massif.heap.out
```

- `--massif-out-file=massif.heap.out`：指定输出文件名（如果不写，默认生成带进程号的 `massif.out.<PID>`）。
- `--time-unit=B`：指定山峰图的 **横轴（时间轴）按“累计申请 + 累计释放的字节数”推进**。为什么不用默认的指令数 `i`？因为短程序刚启动时，动态链接器加载 `libc.so` 就要执行十几万条指令，用默认 `i` 会导致前半张图全是空白平线、真正的分配挤在最右边一窄条；换成 `B` 后，每申请或释放一笔内存横轴才往前走一格，整座内存山峰会舒展地铺满全图（如果是跑几十分钟的后台常驻服务，则可以换成 `--time-unit=ms` 按毫秒看）。

---

### 2.2 分三步读懂 `ms_print` 输出报告

`ms_print massif.heap.out` 的输出很长，其实只由 **3 个核心部分** 组成：**① 字符山峰图**、**② 快照账单总表**、**③ 峰值时刻的函数调用树**。我们拆成三块逐一精读。

#### 第一部分：看懂 ASCII 内存山峰图

报告最上方画出了整个运行期间堆内存涨落的形状：

```text
--------------------------------------------------------------------------------
Command:            ./profile_demo spike
Massif arguments:   --time-unit=B --massif-out-file=massif.heap.out
ms_print arguments: massif.heap.out
--------------------------------------------------------------------------------


    MB
12.51^                                    ###########
     |                                   :#
     |                                   :#
     |                                   :#
     |                                   :#
     |                                   :#
     |                                   :#
     |                       :::::::::::::#          ::
     |                      @::          :#          :::
     |                    ::@::          :#          :::::
     |                  @:::@::          :#          :::::::
     |                ::@:::@::          :#          :::::::::
     |               @::@:::@::          :#          :::::::::::
     |            :::@::@:::@::          :#          :::::::::::::
     |           @:::@::@:::@::          :#          :::::::::::::::
     |         ::@:::@::@:::@::          :#          ::::::::::::::@:
     |       @:::@:::@::@:::@::          :#          ::::::::::::::@:::
     |     ::@:::@:::@::@:::@::          :#          ::::::::::::::@:::@:
     |    @::@:::@:::@::@:::@::          :#          ::::::::::::::@:::@:::
     |  ::@::@:::@:::@::@:::@::          :#          ::::::::::::::@:::@::@::
   0 +----------------------------------------------------------------------->MB
     0                                                                   25.02

Number of snapshots: 86
 Detailed snapshots: [3, 8, 13, 18, 23, 28, 33 (peak), 58, 68, 78]
```

逐项拆解这张图里的坐标、符号与山峰形状：

| 图表元素 | 逐项白话解读 |
|---|---|
| **纵轴 `0 ~ 12.51^ MB`** | **任意时刻同时占用的内存高度**。注意 `ms_print` 虽然印的是 `MB` / `KB`，内部一律按 **`1024` 二进制单位（MiB / KiB）** 计算：最高峰 `13,115,864` 字节 ÷ `1024` ÷ `1024` = **`12.51 MiB`** |
| **横轴 `0 ---> 25.02 MB`** | 因为设了 `--time-unit=B`，横轴代表“累计申请字节 + 累计释放字节”。总共申请了 `12.51 MiB`（上山），最后又全部释放了 `12.51 MiB`（下山），加起来走完全程刚好 `25.02 MiB` |
| **柱子里的 `:` 符号** | **普通快照**：只记了当前总内存大小，没记调用栈（为了省开销，绝大多数拍照点都是 `:`） |
| **柱子里的 `@` 符号** | **详细快照**：默认每 10 次拍一张详细照（`--detailed-freq=10`），额外把此刻谁占着内存的完整函数调用树拍了下来 |
| **柱子里的 `#` 符号** | **全场最高峰快照（Peak）**！这就是我们要抓的冲爆内存第一现场 |
| **山峰的四段轮廓** | 对照 `profile_demo.c` 一眼就能看穿：<br/>1. **左斜坡阶梯爬升**：`for` 循环连续 64 次 `malloc(128 KB)`，一路爬到约 `8.5 MiB`；<br/>2. **中间垂直悬崖 `#`**：64 帧没释放，突然调用 `build_temp_workspace()` 一次性申请 `4 MiB`，水位瞬间蹿上 `12.51 MiB` 山顶；<br/>3. **山顶平台 `###`**：打印日志后立刻 `free(ws)`，水位垂直掉回 `8.5 MiB`；<br/>4. **右斜坡阶梯下山**：第二个 `for` 循环把 64 帧逐个 `free`，最后归零！ |
| `Detailed snapshots: [..., 33 (peak), ...]` | 明确告诉你：全程拍了 86 张快照，**全场最高峰是第 `33` 号快照**——接下来直接往下翻找编号 `33` 就行！ |

---

#### 第二部分：看懂快照账单表里的 `useful-heap` 与 `extra-heap`

往下看紧跟着的数字表格（节选第 `0 ~ 1` 号和最高峰 `31 ~ 33` 号）：

```text
--------------------------------------------------------------------------------
  n        time(B)         total(B)   useful-heap(B) extra-heap(B)    stacks(B)
--------------------------------------------------------------------------------
  0              0                0                0             0            0
  1        524,296          524,296          524,288             8            0
...
 31      8,913,416        8,913,416        8,912,896           520            0
 32     13,111,760       13,111,760       13,107,200         4,560            0
 33     13,115,864       13,115,864       13,111,296         4,568            0
```

表格里始终满足一条加法公式：**`total(B) = useful-heap(B) + extra-heap(B) + stacks(B)`**。初学者最容易好奇：**我在代码里明明申请的是 `512 * 1024 = 524,288` 字节（第 1 号快照），为什么总内存 `total(B)` 却是 `524,296`，多出来的 `extra-heap(B) = 8` 是哪来的？**

想象你网购了一件商品（你真正要装数据的字节），快递站发货时必须套上一个快递纸箱：

```mermaid
flowchart LR
    H["分配器管理头 (默认 8 B)<br/>记录这块内存有多大、是否空闲"] --- U["useful-heap (例如申请 17 B)<br/>代码真正能读写的净空间"]
    U --- P["对齐填充尾差 (例如补 15 B)<br/>为了凑齐 16 字节整数倍留出的空隙"]

    style H fill:#fef3c7,stroke:#d97706,color:#78350f
    style U fill:#dcfce7,stroke:#16a34a,color:#14532d
    style P fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

- **`useful-heap(B)`（净申请字节）**：你调用 `malloc(size)` 时括号里填的 `size` 总和；
- **`extra-heap(B)`（纸箱损耗 = 管理头 + 对齐尾差）**：
  1. **管理头（Admin bytes）**：每次 `malloc` 出来的内存块前面都要藏一小块账本，记着这块内存有多长（方便将来 `free(p)` 时知道回收多少字节），Massif 默认按每块 `8` 字节估算（所以第 1 号快照申请 1 块正好多了 `8` 字节）；
  2. **16 字节对齐尾差（Alignment Slop）**：64 位系统上分配器默认按 `16` 字节整数倍切块。比如你写 `malloc(17)`，分配器实际切出 `32` 字节，多补的 `15` 字节空隙连同 `8` 字节管理头（共 `23` 字节）全算进 `extra-heap`！如果你在代码里一口气 `malloc(4)` 申请几百万个 4 字节小整数，你会惊讶地发现 `extra-heap`（快递箱子）比 `useful-heap`（里面的商品）还要大好几倍！
- **`stacks(B)`（线程栈字节）**：默认关闭栈监控时恒为 `0`（第三节我们会打开它）。

> **补充说明**：Massif 默认统计经由 `malloc / calloc / realloc / new` 分配器申请的堆内存；如果某个底层库绕过 `malloc`，直接调 Linux 系统调用 `mmap()` 向内核要内存页，需要加上 `--pages-as-heap=yes` 才能一并统计进来。

---

#### 第三部分：看懂第 `33 (peak)` 号最高峰的函数调用树

紧挨在第 `33` 行快照下方，就是抓捕真凶最关键的 **峰值内存归因树**：

```text
 33     13,115,864       13,115,864       13,111,296         4,568            0
99.97% (13,111,296B) (heap allocation functions) malloc/new/new[], --alloc-fns, etc.
->63.96% (8,388,608B) 0x10930D: process_burst_frames (profile_demo.c:42)
| ->63.96% (8,388,608B) 0x109414: run_heap_spike (profile_demo.c:65)
|   ->63.96% (8,388,608B) 0x10972E: main (profile_demo.c:153)
|
->31.98% (4,194,304B) 0x10929B: build_temp_workspace (profile_demo.c:28)
| ->31.98% (4,194,304B) 0x109380: process_burst_frames (profile_demo.c:50)
|   ->31.98% (4,194,304B) 0x109414: run_heap_spike (profile_demo.c:65)
|     ->31.98% (4,194,304B) 0x10972E: main (profile_demo.c:153)
|
->04.00% (524,288B) 0x10925E: load_steady_cache (profile_demo.c:17)
| ->04.00% (524,288B) 0x10940B: run_heap_spike (profile_demo.c:64)
|   ->04.00% (524,288B) 0x10972E: main (profile_demo.c:153)
|
->00.03% (4,096B) in 1+ places, all below ms_print's threshold (01.00%)
```

阅读这棵树记住一个口诀：**“平级分支按占内存从大到小排；单个分支里越往右缩进，代表越外层的调用者”**。逐行拆解如下：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `99.97% (13,111,296B) (heap allocation functions) ...` | 最高峰时刻的总内存（`13,115,864 B`）里，有 `99.97%` 是代码通过 `malloc` 申请的净空间（剩下 `0.03%` 即 `4,568 B` 是上面讲过的 `extra-heap` 纸箱损耗） |
| `->63.96% (8,388,608B) ... process_burst_frames (profile_demo.c:42)`<br/>`\| -> ... run_heap_spike (:65) -> main (:153)` | **头号元凶（占 63.96%，整整 8 MiB）**：在 `profile_demo.c` 第 42 行直接调用了 `malloc`，它的调用链是 `main` → `run_heap_spike` → `process_burst_frames:42`（正是那 64 个攒着没释放的 128 KiB 帧缓冲！） |
| `->31.98% (4,194,304B) ... build_temp_workspace (profile_demo.c:28)`<br/>`\| -> ... process_burst_frames (:50) -> ...` | **二号帮凶（占 31.98%，整整 4 MiB）**：由 `process_burst_frames` 第 50 行调用 `build_temp_workspace` 第 28 行申请的 4 MiB 临时工作区，和上面的 8 MiB 撞在了同一时刻 |
| `->04.00% (524,288B) ... load_steady_cache (profile_demo.c:17)` | **三号常驻项（占 4.00%，512 KiB）**：第 17 行申请的常驻设备映射表 |
| `->00.03% (4,096B) in 1+ places, all below ms_print's threshold (01.00%)` | 占比不到 `1%` 的细小堆块（这里其实是 `printf` 申请的 `4,096 B` 输出缓冲区）被自动折叠隐藏了，免得满屏小碎块干扰视线。注意 `massif` 采集时和 `ms_print` 打印时各自都有 `--threshold=1.0` 默认阈值，想展开它需要在两条命令里同时加上 `--threshold=0.01` |

### 2.3 找到病根后怎么改代码？

既然第 `33` 号峰值树指明了是 `profile_demo.c:42` 把 64 帧全攒在内存里导致多占了 `8 MiB`，只需把“攒齐再处理”改成 **“循环外只申请 1 个 128 KiB 单帧缓冲区，64 轮循环反复复用它”**：

```c
// 改造前：64 个指针同时占住 64 * 128 KB = 8 MB
for (int i = 0; i < BURST_COUNT; i++) {
    frames[i] = (char *)malloc(FRAME_BYTES);
    ...
}

// 改造后（流式复用）：只申请 1 块 128 KB 反复装每一帧数据，最高水位当场砍掉近 8 MB！
char *one_frame = (char *)malloc(FRAME_BYTES);
for (int i = 0; i < BURST_COUNT; i++) {
    // 读取第 i 帧到 one_frame 并立刻完成处理
}
free(one_frame);
```

---

## 三、实战二：没调 `malloc` 怎么也爆内存？开启 `--stacks=yes` 抓栈峰值（`stack`）

### 3.1 先分清堆（Heap）和栈（Stack）：为什么递归会悄悄吃光栈空间？

在 C 语言里，内存主要来自两块地方：
- **堆（Heap）**：只有你主动写 `malloc / calloc / realloc` 时才会去堆上申请，用完要自己 `free`；
- **栈（Stack）**：函数里面随手写的普通局部变量（比如 `int a;`、`char scratch[32 * 1024];`），根本不经过 `malloc`，而是在进入函数时直接从 **线程栈** 上划走一块，函数 `return` 返回时自动退回。

在 Linux PC 上，主线程默认栈空间一般有 `8 MB`，平时写个小数组不容易察觉；但在嵌入式设备或多线程程序（`pthread_create`）里，为了省内存，子线程栈大小经常被限制在 **`128 KB ~ 512 KB`**。一旦像 `parse_nested_tlv(16)` 这样开着 `32 KB` 局部数组递归调用 16 层：

```mermaid
flowchart TD
    M["main()"] --> F16["第 1 层 parse_nested_tlv(16)：划走 32 KiB 栈空间 (未返回)"]
    F16 --> F15["第 2 层 parse_nested_tlv(15)：又叠上 32 KiB 栈空间 (未返回)"]
    F15 --> FDOT["... 连续嵌套第 3 ~ 15 层 ..."]
    FDOT --> F1["第 16 层 parse_nested_tlv(1)：再叠 32 KiB！<br/>此刻 16 层托盘同时压在栈上，总厚度突破 512 KiB!"]

    style M fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style F16 fill:#fef3c7,stroke:#d97706,color:#78350f
    style F15 fill:#fef3c7,stroke:#d97706,color:#78350f
    style FDOT fill:#ffedd5,stroke:#ea580c,color:#7c2d12
    style F1 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

在最里层 `depth == 1` 返回之前，外面的 15 层函数全都还没结束，16 份 `scratch[32 KB]` 同时压在栈上，瞬间吃掉 **`512 KB`**（如果在 `256 KB` 栈限制的嵌入式子线程里，当场就会栈溢出崩溃）！等最里层一返回，16 层栈帧又瞬间全部弹出销毁，退出时连一丁点痕迹都不留。

---

### 3.2 对比不加和加上 `--stacks=yes` 的实测差异

如果直接拿默认参数去测 `./profile_demo stack`：

```bash
valgrind --tool=massif --massif-out-file=massif.nostack.out ./profile_demo stack
ms_print massif.nostack.out | head -n 30
```

你会发现山峰图最高点竟然只有 **`4.008 KB`**（仅仅是最后那句 `printf` 申请的 4 KiB 堆缓冲）！因为监控每一条移动 CPU 栈指针（`RSP` 寄存器）的指令会让运行变慢，**Massif 默认只盯堆内存，不盯栈内存（`--stacks=no`）**。

现在加上 **`--stacks=yes`** 把栈监控开关打开：

```bash
valgrind --tool=massif --stacks=yes --massif-out-file=massif.stack.out ./profile_demo stack
ms_print massif.stack.out
```

关键输出如下（节选山峰图与最高峰第 `79` 号快照前后）：

```text
--------------------------------------------------------------------------------
Command:            ./profile_demo stack
Massif arguments:   --stacks=yes --massif-out-file=massif.stack.out
ms_print arguments: massif.stack.out
--------------------------------------------------------------------------------


    KB
513.3^                                                                     #
     |                                                                     #
     |                                                                     #
...
     |                                                                    :#
   0 +----------------------------------------------------------------------->ki
     0                                                                   143.4

Number of snapshots: 86
 Detailed snapshots: [2, 10, 43, 55, 65, 75, 79 (peak)]
...
--------------------------------------------------------------------------------
  n        time(i)         total(B)   useful-heap(B) extra-heap(B)    stacks(B)
--------------------------------------------------------------------------------
 76        138,121            1,136                0             0        1,136
 77        139,250            1,352                0             0        1,352
 78        140,226          139,880                0             0      139,880
 79        140,877          525,648                0             0      525,648
00.00% (0B) (heap allocation functions) malloc/new/new[], --alloc-fns, etc.

--------------------------------------------------------------------------------
  n        time(i)         total(B)   useful-heap(B) extra-heap(B)    stacks(B)
--------------------------------------------------------------------------------
 80        141,861            6,144            4,096             8        2,040
 81        142,866            4,768            4,096             8          664
```

逐行拆解这份栈峰值报告：

| 报告中的原始语句 | 逐行白话解读 |
|---|---|
| 纵轴 `513.3^ KB` | 最高水位从刚才的 `4 KB` 一下子暴涨到了 **`513.3 KiB`**（`525,648 ÷ 1024 = 513.33 KiB`），那 `512 KiB` 递归大数组被当场抓获！ |
| 横轴 `0 ---> 143.4 ki` | 这里没传 `--time-unit=B`，横轴用的是默认的 **机器指令条数 `i`**（`1 ki = 1,000 条指令`，全程共执行约 `143,400` 条指令）。程序启动加载动态库先跑了约 `140,000` 条指令，随后在 `140.8 ki` 处进入递归，因此在图右侧冲出一根陡峭的尖针 `#` |
| 快照 `78 -> 79 (peak)`：<br/>`useful-heap=0`, `stacks=525,648` | 在第 `140,877` 条指令达到全场最高峰：此时堆内存（`useful-heap`）是 **`0` 字节**，全部 `525,648` 字节都出在最后一列 **`stacks(B)`（线程栈）** 上！（16 层 * `32,768 B` 数组 = `524,288 B`，加上每层保存返回地址和寄存器的栈帧开销，刚好 `525,648 B`） |
| `00.00% (0B) (heap allocation functions)` | **为什么这里没有打印出 `parse_nested_tlv` 的函数调用树？** 因为栈上的局部变量不是调函数申请的，CPU 只是把栈指针寄存器往下挪了一下；Massif 只能根据栈指针移动距离算出 `stacks(B)` 有多大，没法像拦截 `malloc` 那样打出栈变量归属树 |
| 快照 `80 -> 81`：<br/>`useful-heap=4,096`, `stacks=2,040 -> 664` | 16 层递归一返回，`stacks(B)` 瞬间从 52 万字节缩回 `664` 字节；接着执行第 89 行 `printf` 打印结果时，才申请了 `4,096 B` 的堆上输出缓冲 |

### 3.3 既然 Massif 不打印栈调用树，怎么一秒找出是谁开了大栈帧？

只要 `Massif --stacks=yes` 告诉你 `stacks(B)` 异常冲高，直接给 GCC 加上 **`-Wstack-usage=4096`** 参数编译一遍（意思是：“只要任何单个函数的栈帧超过 4096 字节，编译时立刻报警指认出来”）：

```bash
gcc -Wall -Wextra -g -O0 -Wstack-usage=4096 profile_demo.c -o /dev/null
```

GCC 当场就能把开大数组的罪魁祸首精确指到函数名和行号：

```text
profile_demo.c: In function 'parse_nested_tlv':
profile_demo.c:73:12: warning: stack usage is 32832 bytes [-Wstack-usage=]
   73 | static int parse_nested_tlv(int depth)
      |            ^~~~~~~~~~~~~~~~
```

> **嵌入式开发经验**：栈空间非常金贵，函数内部超过 **1 KB ~ 4 KB** 的大缓冲区（尤其是可能发生多层调用或递归的函数），不要直接定义成栈上局部数组，应当改用 `malloc` 放到堆上，或者由外层预先分配好一块工作缓冲区传指针进去复用。

---

## 四、实战三：用 DHAT 诊断“占着大房不干活”与“高频短命瞎折腾”（`waste`）

### 4.1 为什么看完了最高水位（Massif），还需要查“使用效率”（DHAT）？

很多人以为“只要不泄漏、最高峰值也没超标，内存就算用好了”。但在真实项目里，还有两类非常普遍的坏代码，`Memcheck` 不报错、`Massif` 也看不出异常，却在暗中浪费内存和拖垮 CPU：

```mermaid
flowchart TD
    subgraph BAD1["坏习惯 A：虚胖占座 (alloc_bloated_packets)"]
        W1["一口气租下 100 间 4096 B 的大仓库<br/>(共占 409,600 B 堆内存)"] --> W2["每间只在门口贴了 8 B 标签、看了 4 B 数字<br/>屋里 4088 B 空地从头到尾没碰过!"]
    end

    subgraph BAD2["坏习惯 B：高频短命折腾 (churn_tiny_tokens)"]
        C1["for 循环 5000 次：<br/>malloc(32)，写 9 B，读 1 B，立刻 free"] --> C2["同一时刻最多只占 32 B (Massif 山峰图完全看不见!)<br/>但逼着分配器连续办了 5000 次租房退房手续!"]
    end

    W2 --> TOOL["Valgrind DHAT (动态堆分析工具)"]
    C2 --> TOOL

    style W1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style W2 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style C1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C2 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style TOOL fill:#dcfce7,stroke:#16a34a,color:#14532d
```

为什么 `Massif` 抓不到它们，而 **`DHAT`（Dynamic Heap Analysis Tool，动态堆分析工具）** 能抓到？
- `Massif` 只在 `malloc` 和 `free` 门口记账，**根本不看你进屋之后有没有读写里面的数据**；而且对于“随借随还的 32 字节小块”，水位永远只有 32 字节，`Massif` 会觉得毫无波澜。
- `DHAT` 则像 `Memcheck` 一样，**连运行过程中的每一条内存读（Read）和内存写（Write）指令都会逐条盯梢计数**！

对于代码里每一个调用 `malloc` 的位置（DHAT 称之为 **`PP`，即 Program Point，程序分配点**），DHAT 都会给它打出一份包含 **5 项指标的体检单**。先把这 5 个词认熟，再看后面的输出就能一一对上号：

| DHAT 报告里的英文词 | 白话含义 | 怎么靠它看出坏代码？ |
|---|---|---|
| **`Total`**（总经手量） | 从启动到退出，这行代码 **累计申请过多少字节、多少个块（`blocks`）** | 如果字节不多但 `blocks` 高达几万、几十万次，说明在循环里疯狂调 `malloc`！ |
| **`At t-gmax`**（最高峰占比） | `t-gmax` = **全程序堆内存最拥挤的那一秒**；看那一秒这行代码占了多少字节 | 谁在 `At t-gmax` 占得最大，谁就是把水位顶上最高峰的主力 |
| **`At t-end`**（退出残留） | `t-end` = **程序结束退出那一秒**；看还有多少字节没 `free` | 如果不为 `0`，说明这行代码分配的内存到退出都没释放（泄漏或常驻缓存） |
| **`Reads` / `Writes`**（真实读写量） | 这行代码申请出来的内存，在释放前 **总共被读过多少字节、写过多少字节** | **核心照妖镜**：如果申请了 `400 KB`，`Reads` 和 `Writes` 却只有几百字节（不到 `1%`），说明结构体严重虚胖空置！<br/>（反过来，如果一块 100 B 内存被反复读写 1000 遍，`Reads` 会达到 `100,000 B`，超过 `Total` 的 `100%`，说明复用得很充分） |
| **`Avg life`**（平均寿命） | 这行代码申请的每个内存块，从 `malloc` 到 `free` **平均活了多少条 CPU 指令（`instrs`）** | 如果 `blocks` 次数极高，且平均每块只活一两百条指令就 `free` 了，妥妥的“短命瞎折腾”！ |

---

### 4.2 运行 `DHAT` 并逐行解读全局汇总与分配点（`PP`）体检单

和 `Massif` 类似，运行 `valgrind --tool=dhat` 时，它会在终端先打出一份 **全程序总账**，同时把每个分配点（`PP`）的详细数据存进一份 JSON 文件 `dhat.out`：

```bash
valgrind --tool=dhat --dhat-out-file=dhat.out ./profile_demo waste
```

先看终端打印出来的全局总账：

```text
==220124== DHAT, a dynamic heap analysis tool
==220124== Copyright (C) 2010-2018, and GNU GPL'd, by Mozilla Foundation
==220124== Using Valgrind-3.18.1 and LibVEX; rerun with -h for copyright info
==220124== Command: ./profile_demo waste
==220124==
[waste] bloated_len_sum=6400, churn_tok_sum=420000
==220124==
==220124== Total:     573,696 bytes in 5,101 blocks
==220124== At t-gmax: 409,600 bytes in 100 blocks
==220124== At t-end:  0 bytes in 0 blocks
==220124== Reads:     5,451 bytes
==220124== Writes:    45,851 bytes
==220124==
==220124== To view the resulting profile, open
==220124==   file:///usr/libexec/valgrind/dh_view.html
==220124== in a web browser, click on "Load...", and then select the file
==220124==   /home/debug-learning-lab/labs/04-memory/05-massif-and-dhat-profiling/dhat.out
==220124== The text at the bottom explains the abbreviations used in the output.
```

对照刚才那 5 个词，逐行解读这份全局总账：

| 报告中的原始语句 | 逐行白话解读 |
|---|---|
| `Total: 573,696 bytes in 5,101 blocks` | 全程一共调了 **`5,101` 次 `malloc`**，累计申请 `573,696` 字节（100 个 4096 B 大结构体 + 5,000 个 32 B 短命小块 + 1 个 `printf` 的 4096 B 缓冲区） |
| `At t-gmax: 409,600 bytes in 100 blocks` | 全场堆内存最高峰时刻，有 100 个块（共 `409,600` 字节）同时在线 |
| `At t-end: 0 bytes in 0 blocks` | 程序结束时 `0` 字节残留（没有任何内存泄漏） |
| `Reads: 5,451 bytes`<br/>`Writes: 45,851 bytes` | **一眼看出异常**：总共申请了 57 万多字节堆内存，结果全程总共只从堆里读了 **5 千多字节（不到 `1%`）**、写了 **4 万 5 千字节（不到 `8%`）**！超过 90% 的堆空间租下来完全没用过；而且明明只申请几百 KB 简单数据，分配次数却高达 `5,101` 次！ |
| `open file:///usr/libexec/valgrind/dh_view.html ...` | **怎么看具体是哪行代码干的？** 如果你在带图形桌面的电脑上，用浏览器打开这个本地网页 `dh_view.html` 再点 `Load...` 载入 `dhat.out`，就能在网页里点按钮排序查看；而我们在 SSH 容器终端里没有浏览器，因为 `dhat.out` 本质就是标准的 JSON 文本，直接运行本目录准备好的小脚本 `./dhat_summary.py` 就能直接在终端按分配量从大到小展开。 |

现在运行脚本查看 `dhat.out` 里每一个分配点（`PP`）的详细体检单：

```bash
./dhat_summary.py dhat.out
```

真实输出如下：

```text
Command : ./profile_demo waste (PID 220124, mode=heap)
Peak t-gmax @ 157,995 instrs, End t-end @ 1,063,532 instrs

[PP #1] Total: 409,600 B in 100 blocks | Peak(t-gmax): 409,600 B in 100 blocks
        Reads: 400 B (0.10% of Total) | Writes: 800 B (0.20% of Total) | Avg life: 5,020 instrs
          -> 0x4848899: malloc (in /usr/libexec/valgrind/vgpreload_dhat-amd64-linux.so)
          -> 0x10954F: alloc_bloated_packets (profile_demo.c:109)
          -> 0x1096B2: run_dhat_waste (profile_demo.c:142)

[PP #2] Total: 160,000 B in 5,000 blocks | Peak(t-gmax): 0 B in 0 blocks
        Reads: 5,000 B (3.12% of Total) | Writes: 45,000 B (28.12% of Total) | Avg life: 145 instrs
          -> 0x4848899: malloc (in /usr/libexec/valgrind/vgpreload_dhat-amd64-linux.so)
          -> 0x10964E: churn_tiny_tokens (profile_demo.c:130)
          -> 0x1096BB: run_dhat_waste (profile_demo.c:143)

[PP #3] Total: 4,096 B in 1 blocks | Peak(t-gmax): 0 B in 0 blocks
        Reads: 51 B (1.25% of Total) | Writes: 51 B (1.25% of Total) | Avg life: 4,358 instrs
          -> 0x4848899: malloc (in /usr/libexec/valgrind/vgpreload_dhat-amd64-linux.so)
          -> 0x48DEAC3: _IO_file_doallocate (filedoalloc.c:101)
          -> 0x48EDBCF: _IO_doallocbuf (genops.c:347)
```

逐块解读这三份体检单：

| 分配点编号与位置 | 体检单逐项解读 |
|---|---|
| `Peak t-gmax @ 157,995 instrs, End t-end @ 1,063,532 instrs` | 全程序从头到尾一共跑了约 `106 万` 条 CPU 指令；其中在第 `157,995` 条指令那一刻（100 个大结构体刚申请完时）达到了全局堆内存最高峰 |
| **`[PP #1]`**<br/>`alloc_bloated_packets (profile_demo.c:109)` | **抓获“虚胖占座”**：<br/>- `Total: 409,600 B in 100 blocks`：申请了 100 个 4096 字节的大块，而且在最高峰时刻 `Peak(t-gmax)` 全都占着内存；<br/>- `Writes: 800 B (0.20%)`：100 个块，每块只写了 `seq`（4 B）+ `payload_len`（4 B）= 8 字节，合起来才写了 `800 B`；<br/>- `Reads: 400 B (0.10%)`：每块只读了一次 `payload_len`（4 B），合起来才读了 `400 B`！**剩下 `99.8%` 的空间一字节都没动过！** |
| **`[PP #2]`**<br/>`churn_tiny_tokens (profile_demo.c:130)` | **抓获“高频短命折腾”**：<br/>- `Peak(t-gmax): 0 B`：在全局最高峰那一刻它占 `0` 字节（连在它自己的循环里最多也只占 32 字节），难怪 `Massif` 根本不会注意它；<br/>- `Total: 160,000 B in 5,000 blocks` + `Avg life: 145 instrs`：**整整调用了 `5,000` 次 `malloc(32)`，每块内存平均只活了 `145` 条机器指令**（`memcpy` 写进 9 个字符、`5,000 * 9 = 45,000 B` 写入，读第 1 个字符、`5,000 * 1 = 5,000 B` 读取，然后马上 `free`）！ |
| **`[PP #3]`**<br/>`_IO_file_doallocate` | 标准库 `printf` 打印最后那句 51 字符日志时内部申请的 `4,096 B` 输出缓冲区（写入 51 B、刷屏读取 51 B），属于系统正常开销，忽略即可 |

---

### 4.3 针对这两类坏代码，实际工程里怎么改？

#### 1. 修复 `[PP #1]` 虚胖结构体：不要固定塞 `char buf[4088]` 大肚子，改成“按实际长度分配”

```c
// 改造前：不管这个包实际只有 16 字节还是 64 字节，一律死板地申请 4096 字节！
typedef struct {
    uint32_t seq;
    uint32_t payload_len;
    char     reserved_payload[4088];
} BloatedPacket;

// 改造后（柔性数组按需分配）：头部只占 8 字节，载荷实际有多长才多申请多少字节！
typedef struct {
    uint32_t seq;
    uint32_t payload_len;
    char     payload[];   // C99 柔性数组成员：本身不占固定空间
} SlimPacket;

// 当实际 payload_len 只有 64 字节时，一块只需 8 + 64 = 72 字节（比 4096 字节省下 98% 内存！）
SlimPacket *pkt = (SlimPacket *)malloc(sizeof(SlimPacket) + actual_len);
```

#### 2. 修复 `[PP #2]` 高频短命小块：32 字节临时小缓冲直接放栈上，彻底砍掉 `5,000` 次 `malloc/free`

前面第三节刚说过“32 KB 大数组别放栈上”，反过来，**像 `32` 字节、`64` 字节这种随用随丢的袖珍临时变量，放在栈上是天经地义的最佳位置**（栈上分配只需挪一下寄存器，耗时几乎为零，更没有堆锁竞争和内存碎片）：

```c
// 改造前：每轮循环都去堆上走一遍昂贵的 malloc + free 手续（5000 次！）
for (int i = 0; i < 5000; i++) {
    char *tok = (char *)malloc(32);
    memcpy(tok, "TOKEN_OK", 9);
    acc += (unsigned char)tok[0];
    free(tok);
}

// 改造后：直接用 32 字节栈数组，堆分配次数直接从 5000 次归零！
for (int i = 0; i < 5000; i++) {
    char tok[32];
    memcpy(tok, "TOKEN_OK", 9);
    acc += (unsigned char)tok[0];
}
```

> **顺带一提**：DHAT 除了默认的 `--mode=heap` 查堆分配，还有一个很好用的 **`--mode=copy`** 模式——专门统计整个程序里哪些地方在频繁调 `memcpy / memmove / strcpy` 搬运数据，下面动手练习里马上可以试一下。

---

## 五、常用参数速查与动手练习

### 5.1 `Massif` / `ms_print` / `DHAT` 常用参数速查表

| 工具 | 常用参数 | 作用说明 |
|---|---|---|
| `Massif` | `--time-unit=i` / `ms` / `B` | 选择水位图横轴单位：指令数 `i`（默认）、毫秒 `ms`（适合长期运行服务）或累计申请释放字节数 `B`（适合短时批处理） |
| `Massif` | `--stacks=yes` | 同时监控线程栈空间水位（默认 `no`；排查深层调用、递归或栈上大数组时开启） |
| `Massif` | `--pages-as-heap=yes` | 绕过 `malloc`，直接按内核 `mmap / brk` 内存页级别统计全进程内存水位 |
| `Massif` | `--massif-out-file=文件名` | 指定输出数据文件名（默认 `massif.out.<PID>`） |
| `Massif` / `ms_print` | `--threshold=0.01` | 调整调用树折叠阈值（默认 `1.0`%）：若想展开 `< 1%` 的细小分支，需在 `massif` 采集和 `ms_print` 打印时同时加上；若只想打印时隐藏次要分支，单独调大 `ms_print --threshold=5.0` 即可 |
| `DHAT` | `--dhat-out-file=文件名` | 指定输出 JSON 文件名（默认 `dhat.out.<PID>`，可用浏览器 `dh_view.html` 或 `./dhat_summary.py` 查看） |
| `DHAT` | `--mode=heap` / `copy` | `heap`（默认）查堆内存读写率与块寿命；`copy` 查全程序 `memcpy / memmove / strcpy` 拷贝热点 |

### 5.2 动手练习

1. **亲手展开 `< 1%` 的隐藏调用栈**：
   - 先对第二节生成的 `massif.heap.out` 直接跑 `ms_print --threshold=0.01 massif.heap.out`，翻到第 `33` 号快照末尾，你会看到它提示 `below massif's threshold (1.00%)`（因为采集阶段就已经把小于 `1%` 的分支合并了）；
   - 再让采集和打印两侧同时传 `--threshold=0.01`：

     ```bash
     valgrind --tool=massif --time-unit=B --threshold=0.01 --massif-out-file=massif.detail.out ./profile_demo spike
     ms_print --threshold=0.01 massif.detail.out
     ```

     再次查看第 `33` 号快照末尾，确认那 `00.03% (4,096B)` 成功展开出了 `puts / printf -> _IO_file_doallocate`。
2. **体验 `DHAT --mode=copy` 揪出内存拷贝大户**：运行下面两条命令，看看 `profile_demo.c` 里哪一行代码累计搬运了 `45,000` 字节：

   ```bash
   valgrind --tool=dhat --mode=copy --dhat-out-file=dhat.copy.out ./profile_demo waste
   ./dhat_summary.py dhat.copy.out
   ```

3. **动手把 `spike` 峰值砍掉 8 MB**：按照 `2.3` 节的流式复用代码修改 [profile_demo.c](profile_demo.c) 中的 `process_burst_frames()`，重新 `make` 后再跑一遍 `Massif` + `ms_print`，亲眼验证山峰最高点从 `12.51 MB` 降到约 **`4.63 MB`**。
4. **动手把 `waste` 的 5,000 次短命分配清零**：按照 `4.3` 节将 `churn_tiny_tokens()` 中的 `malloc(32) / free(tok)` 改成栈数组 `char tok[32];`，重新 `make` 后运行 `valgrind --tool=dhat ./profile_demo waste`，验证 `Total` 分配总块数从 `5,101 blocks` 直接降到 **`101 blocks`**（做完练习记得还原 `profile_demo.c` 并执行 `make clean`）。

---

## 下一步

学完前五节，单线程程序里的 **非法访存、未初始化读取、内存泄漏、运行期容量峰值、以及低效堆分配** 你都已经有了趁手的排查工具。

但只要程序开启了 **多线程（`pthreads`）**，就会遇到两类单线程里根本不存在的顽疾：
1. **数据竞争（Data Race）**：两个线程没加锁就同时改同一个全局变量，平时本地测 100 次都对，一上高并发账目就莫名其妙少了几笔；
2. **潜在死锁（Lock Order Violation）**：线程 A 习惯“先锁 `M1` 再锁 `M2`”，线程 B 却写成“先锁 `M2` 再锁 `M1`”——哪怕今天测试时两个线程凑巧错开、**程序一次都没卡死过**，这颗定时炸弹到了客户现场迟早会撞在一起双双僵死！

能不能在程序 **本次运行根本没卡死** 的情况下，只要发现加锁顺序埋了雷就提前报警？下一节 **[实验 06：多线程不崩却算错账？—— Helgrind 数据竞争抓捕与锁顺序死锁预警](../06-helgrind-race-and-lock-order/)** 我们就用 `Valgrind Helgrind`（并对比 `DRD`）现场抓捕这两类并发隐患。
