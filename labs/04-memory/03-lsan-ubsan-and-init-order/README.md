# 实验 03：内存泄漏追踪 LSan、未定义行为 UBSan 与工程集成

> **目标**：掌握 LeakSanitizer（LSan）根集合可达性扫描原理，逐行读懂 `Direct leak`、`Indirect leak` 与 `lsan.supp` 抑制报告；理解为什么 C 未定义行为（UB）会让 `-O2` 编译器悄悄删掉安全检查，并用 UBSan（`-fsanitize=undefined`）精准抓获有符号溢出、非法移位与嵌入式常见的未对齐指针访问；了解 C++ 跨文件全局初始化顺序检测（`f6`），掌握在 Makefile / CMake 中规范集成 Sanitizers 的工程模板。
>
> **预计耗时**：45 ~ 60 分钟
>
> **前置实验**：[实验 02：UAF、作用域悬垂指针、Double-Free 与隔离区机制](../02-uaf-scope-and-double-free/)、[模块 01 实验 08：CMake 条件配置与编译选项](../../01-build-systems/08-cmake-config-and-genex/)

---

## 一、小背景与实验编译产物速览

前两节我们抓住了“越界读写”和“释放后乱用”。但在长期运行的守护进程和嵌入式服务里，还有两类不越界也不碰野指针的隐患：

1. **慢性内存泄漏（Memory Leak）**：每次处理请求 `malloc` 了结构体和缓冲区，用完既没越界也没乱改，只是忘了 `free()`——跑十分钟一切正常，跑三天把机器内存吃光被系统杀掉；
2. **未定义行为（Undefined Behavior, UB）**：代码里写了有符号整数溢出、移位超宽、或者把非对齐字节地址强转成 `uint32_t *` 解引用——`-O0` 下看似能跑，一开 `-O2` 编译器直接把你的判断分支删掉，或者换到 ARM 开发板上当场触发硬件异常崩溃。

进入本实验目录执行 `make`，[Makefile](Makefile) 会一次编出 4 个演示程序：

```bash
cd /home/debug-learning-lab/labs/04-memory/03-lsan-ubsan-and-init-order
make
ls -lh leak_demo ub_raw_o2 ub_san init_order_bad
```

| 可执行文件 | 源文件与核心编译参数 | 用途 |
|---|---|---|
| `leak_demo` | [leak_demo.c](leak_demo.c)（`-O1 -fsanitize=address`） | 演示 LSan 区分可达内存、直接泄漏、间接泄漏与 [lsan.supp](lsan.supp) 抑制规则 |
| `ub_raw_o2` | [ub_demo.c](ub_demo.c)（普通 `-O2`，不带 Sanitizer） | 亲眼观察 `-O2` 如何因未定义行为直接删掉溢出保护 `if` 分支 |
| `ub_san` | [ub_demo.c](ub_demo.c)（`-O1 -fsanitize=address,undefined`） | 演示 ASan + UBSan 黄金组合抓获溢出、非法移位与未对齐指针访问 |
| `init_order_bad` | [init_a.cpp](init_a.cpp) + [init_b.cpp](init_b.cpp)（`g++ -fsanitize=address`） | 补充演示 C++ 跨文件全局初始化顺序灾难与 `f6` 影子毒化 |

---

## 二、内存泄漏追踪：LeakSanitizer（LSan）原理与报告逐行拆解

在 Linux x86-64 / ARM64 上，**只要编译时开启了 `-fsanitize=address`，默认就已经自动内置启用了 LeakSanitizer（LSan）**（如果只想单独测泄漏、不要越界插桩开销，也可以单独编译 `-fsanitize=leak`）。

### 2.1 先看懂 [leak_demo.c](leak_demo.c) 的四块堆内存

开始运行前，先看一遍 [leak_demo.c](leak_demo.c) 申请了哪四块堆内存、退出时谁还指着它们：

```c
 5  typedef struct PacketNode {
 6      char *payload;             // 子指针：指向另一块 128 字节堆内存
 7      struct PacketNode *next;
 8  } PacketNode;                  // 两个 8 字节指针，共 16 字节

11  static char *g_global_cache = NULL;   // 全局指针

// ① 模拟无法改源码的第三方 SDK：申请 64 字节后局部指针丢失
15  void legacy_sdk_init(void) {
17      volatile char *sdk_buf = (char *)malloc(64);
...
22  }

// ② 构造函数：第 28 行申请 16 字节节点，第 31 行申请 128 字节 payload 挂在 node->payload 上
26  static PacketNode *create_packet(const char *msg) {
28      PacketNode *node = (PacketNode *)malloc(sizeof(PacketNode));
31      node->payload = (char *)malloc(128);
...
36      return node;
37  }

// ③ 业务处理：拿到 pkt 打印完，忘了调 free(pkt->payload) 和 free(pkt) 就退出了函数！
40  void process_one_request(void) {
42      PacketNode *pkt = create_packet("sensor-frame-data");
...
49  }

// ④ main()：第 53 行给全局指针 g_global_cache 申请 256 字节（退出时全局变量仍指着它）
```

### 2.2 LSan 的可达性扫描原理：为什么 `g_global_cache` 不算泄漏？

LSan 平时几乎不拖慢程序运行，它只在 **进程即将退出的那一刻** 启动一次全局盘点：从 **根集合（Root Set：所有全局变量、静态变量、当前存活线程的栈与寄存器）** 出发，顺着里面的指针往下找所有能访问到的堆块：

```mermaid
flowchart TD
    ROOT["根集合 Root Set（全局变量 / 存活栈 / 寄存器）"]
    G["g_global_cache（256 字节）"]
    SDK["sdk_buf（64 字节，第 17 行）"]
    NODE["PacketNode 结构体（16 字节，第 28 行）"]
    PAY["node 的 payload 缓冲区（128 字节，第 31 行）"]

    ROOT -->|"全局指针仍指向它 → 可达（不算泄漏）"| G
    NODE -->|"内部字段指向它，但父节点自身已失联 → Indirect leak"| PAY
    SDK -.->|"无任何存活指针指向 → Direct leak"| X1["孤儿堆块"]
    NODE -.->|"无任何存活指针指向 → Direct leak"| X1

    style ROOT fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style G fill:#dcfce7,stroke:#16a34a,color:#14532d
    style SDK fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style NODE fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style PAY fill:#fef3c7,stroke:#d97706,color:#78350f
```

- **可达块（Reachable）**：`g_global_cache` 直到退出时仍有全局变量指着它，随时还能访问，因此 LSan 不把它算作泄漏；
- **直接泄漏（`Direct leak`）**：没有任何其他存活内存块指向它（彻底断线的“源头孤儿”，如 `sdk_buf` 和链表头 `node`）；
- **间接泄漏（`Indirect leak`）**：虽然有指针指向它（`node->payload` 指着那 128 字节），但指向它的 `node` 自己都已经泄漏失联了。

### 2.3 运行 `leak_demo` 并逐行拆解 LSan 报告

直接运行 `./leak_demo`：

```bash
./leak_demo
```

完整输出如下：

```text
[leak] handled packet: sensor-frame-data
[leak] program finishing normally...

=================================================================
==2796299==ERROR: LeakSanitizer: detected memory leaks

Direct leak of 64 byte(s) in 1 object(s) allocated from:
    #0 0x75aad5ea9887 in __interceptor_malloc ...
    #1 0x5897920b331c in legacy_sdk_init .../leak_demo.c:17
    #2 0x5897920b33c4 in main .../leak_demo.c:58

Direct leak of 16 byte(s) in 1 object(s) allocated from:
    #0 0x75aad5ea9887 in __interceptor_malloc ...
    #1 0x5897920b329c in create_packet .../leak_demo.c:28
    #2 0x5897920b337f in process_one_request .../leak_demo.c:42
    #3 0x5897920b33c9 in main .../leak_demo.c:59

Indirect leak of 128 byte(s) in 1 object(s) allocated from:
    #0 0x75aad5ea9887 in __interceptor_malloc ...
    #1 0x5897920b32ae in create_packet .../leak_demo.c:31
    #2 0x5897920b337f in process_one_request .../leak_demo.c:42
    #3 0x5897920b33c9 in main .../leak_demo.c:59

SUMMARY: AddressSanitizer: 208 byte(s) leaked in 3 allocation(s).
```

逐行解读这份报告：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `[leak] program finishing normally...` 之后才打出 `==2796299==ERROR: LeakSanitizer: detected memory leaks` | 证明 LSan 是在 `main()` 返回、进程即将退出阶段统一做可达性扫描，发现存在未释放孤儿块（并会把进程退出码改为非 0，方便单元测试拦截失败） |
| `Direct leak of 64 byte(s) in 1 object(s) allocated from:` + `#1 legacy_sdk_init:17` | **第 1 处直接泄漏**：共 1 个对象、总计 64 字节，诞生于 `legacy_sdk_init` 第 17 行的 `malloc(64)`（如果是循环泄漏了 100 次同一行分配，这里会自动聚合成 `6400 byte(s) in 100 object(s)`） |
| `Direct leak of 16 byte(s) in 1 object(s) allocated from:` + `#1 create_packet:28` → `#2 process_one_request:42` | **第 2 处直接泄漏**：16 字节的 `PacketNode` 头节点，由 `process_one_request` 第 42 行调用 `create_packet` 第 28 行分配 |
| `Indirect leak of 128 byte(s) in 1 object(s) allocated from:` + `#1 create_packet:31` | **间接泄漏**：128 字节的 `payload`，在 `create_packet` 第 31 行分配。**排障诀窍**：看到成百上千行 `Indirect leak` 先别慌，永远 **优先盯住上面的 `Direct leak` 头节点**——只要把头节点的销毁函数补齐，挂在它下面的整棵树/链表间接泄漏会一并解决 |
| `SUMMARY: AddressSanitizer: 208 byte(s) leaked in 3 allocation(s).` | 汇总总泄漏量：`64 + 16 + 128 = 208` 字节（共 3 次分配；而 256 字节的 `g_global_cache` 因仍可达未计入） |

### 2.4 用抑制文件 `lsan.supp` 屏蔽第三方库噪音

假设 `legacy_sdk_init` 是厂商闭源 `.so` 里的初始化函数，你改不了它的源码，但又不想每次跑 CI 都因为它报错掩盖了你自己业务代码的泄漏。查看本目录的 [lsan.supp](lsan.supp)：

```text
leak:legacy_sdk_init
```

语法很简单：`leak:<函数名或库文件名子串>`，凡是分配调用栈里命中该名字的泄漏都会被单独归类屏蔽。带上 **`LSAN_OPTIONS=suppressions=lsan.supp`** 再跑一次：

```bash
LSAN_OPTIONS=suppressions=lsan.supp ./leak_demo
```

核心新增输出段：

```text
-----------------------------------------------------
Suppressions used:
  count      bytes template
      1         64 legacy_sdk_init
-----------------------------------------------------

SUMMARY: AddressSanitizer: 144 byte(s) leaked in 2 allocation(s).
```

逐行解读变化：
- 刚才 `legacy_sdk_init` 的 64 字节 `Direct leak` 消失了，只剩下我们自己业务函数 `process_one_request` 的 `16 + 128 = 144` 字节泄漏；
- `Suppressions used:` 明确列出本次命中了哪条抑制规则（`template = legacy_sdk_init`）、共压制了 `count = 1` 处、`bytes = 64` 字节，透明可审计，不怕规则写错偷偷吞掉真 bug。

---

## 三、未定义行为捕手：UBSan（`-fsanitize=undefined`）实战与逐行解读

### 3.1 先看懂 [ub_demo.c](ub_demo.c) 与一个震撼现场：`-O2` 删掉了你的溢出检查！

快速浏览 [ub_demo.c](ub_demo.c) 里的三个典型 C 语言未定义行为场景：

```c
// ① 有符号整数加法溢出（第 10 ~ 17 行）：传入 base = 2147483640（离 INT_MAX 只差 7）
10  void demo_signed_overflow(int base) {
12      if (base + 100 < base) {                         // 程序员以为这样能防溢出
13          printf("[overflow] caught overflow safely!\n");
14      } else {
15          printf("[overflow] check bypassed! %d + 100 = %d\n", base, base + 100);
16      }
17  }

// ② 移位超宽（第 22 ~ 26 行）：对 32 位 int 左移 bit_pos = 32 位
22  void demo_bad_shift(int bit_pos) {
24      int mask = 1 << bit_pos;                         // 第 24 行
25      printf("[shift] 1 << %d = 0x%x\n", bit_pos, mask);
26  }

// ③ 未对齐指针强转读取（第 31 ~ 36 行）：嵌入式解包高频坑！偏移 +1 地址不能被 4 整除
31  void demo_misaligned_load(int offset) {
33      uint8_t raw_packet[16] = {0xAA, 0x78, 0x56, 0x34, 0x12, 0x00};
34      uint32_t *p_magic = (uint32_t *)(raw_packet + offset);
35      printf("[align] magic = 0x%08x\n", *p_magic);    // 第 35 行：解引用非 4 字节对齐地址
36  }
```

先跑一下不带 Sanitizer 的普通 `-O2` 优化版 `./ub_raw_o2 overflow`：

```bash
./ub_raw_o2 overflow
```

输出：

```text
[overflow] check bypassed! 2147483640 + 100 = -2147483556
```

**停下来看这行匪夷所思的输出**：`2147483640 + 100` 算出来明明是负数 **`-2147483556`**（比 `2147483640` 小得多），为什么第 12 行 `if (base + 100 < base)` 却判断为假、直接走进了 `else` 分支？！

因为 C 语言标准规定：**无符号整数（`unsigned int`）溢出是合法的模回绕，但有符号整数（`int`）溢出属于“未定义行为（UB）”**。编译器在 `-O2` 下的逻辑如下：

```mermaid
flowchart LR
    CODE["源码：if (base + 100 小于 base)"] --> O2["普通 -O2 编译器：有符号数绝不可能溢出，所以 X + 100 永远大于 X，直接删掉整个 if 分支！"]
    CODE --> UBSAN["开启 -fsanitize=undefined：在算术/移位/解引用指令前插入边界检查，溢出瞬间立刻报警！"]

    style CODE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style O2 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style UBSAN fill:#dcfce7,stroke:#16a34a,color:#14532d
```

（正确的防溢出写法必须在相加**之前**判断：`if (base > INT_MAX - 100)`！）

### 3.2 用 `ub_san` 抓获三类未定义行为并逐行拆解输出

ASan 管的是“内存地址合不合法”，而算术溢出、移位越界、未对齐指针属于 **UBSan（`-fsanitize=undefined`）** 的管辖范围。两者在现代 GCC / Clang 中可以同时开启（`-fsanitize=address,undefined`），互不冲突、一次编译双重保护。

> **重要实操细节**：与 ASan 一出错就退出不同，**UBSan 默认只打印一行 `runtime error` 就继续往下跑，且不打印调用栈**。排查时建议配上环境变量 **`UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`**，让它像 ASan 一样打出完整调用栈并立刻停在第一现场！

依次运行三个模式：

```bash
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 ./ub_san overflow
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 ./ub_san shift
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 ./ub_san align
```

三段核心输出如下：

```text
# 1. overflow 输出：
ub_demo.c:12:14: runtime error: signed integer overflow: 2147483640 + 100 cannot be represented in type 'int'
    #0 0x5cb03192c3a8 in demo_signed_overflow .../ub_demo.c:12
    #1 0x5cb03192c772 in main .../ub_demo.c:43

# 2. shift 输出：
ub_demo.c:24:18: runtime error: shift exponent 32 is too large for 32-bit type 'int'
    #0 0x5fe4823a842a in demo_bad_shift .../ub_demo.c:24
    #1 0x5fe4823a87ab in main .../ub_demo.c:45

# 3. align 输出：
ub_demo.c:35:5: runtime error: load of misaligned address 0x7ffeaca76f01 for type 'uint32_t', which requires 4 byte alignment
0x7ffeaca76f01: note: pointer points here
 00 00 00  aa 78 56 34 12 00 00 00 ...
              ^
    #0 0x5d1c5ea4a5af in demo_misaligned_load .../ub_demo.c:35
    #1 0x5d1c5ea4a7ce in main .../ub_demo.c:47
```

逐行解读这三组输出：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `ub_demo.c:12:14: runtime error: signed integer overflow: 2147483640 + 100 cannot be represented in type 'int'` | 精确到 **第 12 行第 14 列**（`+` 号位置）！直接把运行时的两个真实操作数 `2147483640` 和 `100` 打印出来，指出相加结果超出了 32 位有符号 `int` 的上限 `2147483647` |
| `ub_demo.c:24:18: runtime error: shift exponent 32 is too large for 32-bit type 'int'` | 第 24 行第 18 列（`<<` 位置）：对 32 位类型左移了 `32` 位（C 标准规定移位位数必须严格在 `0 ~ 31` 之间；在 x86 上硬件会把移位数对 32 取模变成移动 0 位，而在 ARM 上可能变成 0，极易酿成跨平台隐患；若要移 32 位以上应改用 `1ULL << bit_pos`） |
| `ub_demo.c:35:5: runtime error: load of misaligned address 0x...f01 for type 'uint32_t', which requires 4 byte alignment` | 第 35 行 `*p_magic`：试图从末尾为 `1`（不能被 4 整除）的地址读取 `uint32_t`（要求 4 字节对齐）。虽然 x86 CPU 硬件能容忍非对齐读，但在部分 ARM 嵌入式指令或编译器生成 SIMD 向量化指令时会直接触发硬件 **`SIGBUS` 总线错误**！（安全做法是用 `memcpy(&magic, raw_packet + offset, sizeof(magic));`） |
| `0x7ffeaca76f01: note: pointer points here` + `aa 78 56 34 12` 下方的 `^` | UBSan 贴心地把该指针附近的原始内存字节打印出来，并用尖角号 `^` 准确指在跳过 `0xaa` 后的 `0x78`（未对齐起始字节）上 |

---

## 四、C++ 补充小节：跨文件全局初始化顺序错误（`f6`）

在纯 C 语言里，全局变量只能用编译期常量初始化，不存在顺序问题；但在 **C++（或 C/C++ 混合工程）** 中，全局变量可以调用函数做运行期动态初始化——而 **C++ 标准没有规定不同 `.cpp` 文件之间全局变量的初始化先后顺序**！

先看本目录两个极简 C++ 文件的关键代码：

```cpp
// init_b.cpp（提供基础端口 8080）
 3  static int fetch_default_port() { return 8080; }
 8  int g_base_port = fetch_default_port();       // 运行期动态初始化为 8080

// init_a.cpp（依赖 g_base_port 计算服务端口）
 4  extern int g_base_port;
 8  int g_service_port = g_base_port + 1;         // 期望得到 8081，但若 init_a 先初始化会读到 0！
10  int main() { std::printf("[cpp-init] g_base_port=%d, g_service_port=%d\n", ...); }
```

先直接运行 `./init_order_bad`，再开启 ASan 的初始化顺序严格检测开关对比：

```bash
# 1. 默认运行：ASan 默认关闭初始化顺序检查，程序静默算出错误端口 1！
./init_order_bad

# 2. 开启 check_initialization_order=1 与 strict_init_order=1：当场抓获！
ASAN_OPTIONS=check_initialization_order=1:strict_init_order=1 ./init_order_bad
```

第 1 条输出 `[cpp-init] g_base_port=8080, g_service_port=1`（进 `main` 前 `init_a` 先跑，读到了尚未动态初始化的 `0` 算出 `1`，随后 `init_b` 才把 `g_base_port` 填成 `8080`）！

第 2 条命令的机制与完整输出如下：

```mermaid
flowchart LR
    STEP1["启动 init_a.cpp 全局构造期"] --> POISON["ASan 将尚未初始化的其他文件动态全局变量（init_b 的 g_base_port）临时毒化为 f6"]
    POISON --> HIT["init_a 第 8 行一旦提前偷读 g_base_port，立刻撞上 f6 报警！"]

    style STEP1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style POISON fill:#fef3c7,stroke:#d97706,color:#78350f
    style HIT fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

```text
=================================================================
==2795699==ERROR: AddressSanitizer: initialization-order-fiasco on address 0x569e955a91a0 at pc ...
READ of size 4 at 0x569e955a91a0 thread T0
    #0 0x569e955a634a in __static_initialization_and_destruction_0 .../init_a.cpp:8
    #1 0x569e955a634a in _GLOBAL__sub_I_g_service_port .../init_a.cpp:15
    #2 0x7a8c959cceba in call_init ../csu/libc-start.c:145

0x569e955a91a0 is located 0 bytes inside of global variable 'g_base_port' defined in 'init_b.cpp:8:5' (0x569e955a91a0) of size 4
  registered at:
    #0 0x7a8c95f37928 in __asan_register_globals ...
...
SUMMARY: AddressSanitizer: initialization-order-fiasco .../init_a.cpp:8 in __static_initialization_and_destruction_0
Shadow bytes around the buggy address:
=>0x0ad452aad230: 00 00 00 00[f6]f6 f6 f6 f6 f6 f6 f6 00 00 00 00
```

逐行解读这份报告：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `ERROR: AddressSanitizer: initialization-order-fiasco on address ...` | 定性为 C++ 著名的 **全局初始化顺序灾难（`initialization-order-fiasco`）** |
| `READ of size 4 ...` + `#0 __static_initialization_and_destruction_0 .../init_a.cpp:8` → `#2 call_init` | 发生在 `main()` 启动前的 `call_init` 静态构造阶段，`init_a.cpp` 第 8 行读取了 4 字节 |
| `... is located 0 bytes inside of global variable 'g_base_port' defined in 'init_b.cpp:8:5'` | 指认被偷读的对象是另一个文件 `init_b.cpp` 第 8 行定义的 `'g_base_port'`（此时尚未完成动态初始化） |
| `=>0x0ad452aad230: 00 00 00 00[f6]f6 ...` | 影子字节 **`[f6]`** 对应图例中的 **`Global init order`**——专门用来在全局构造期间保护尚未轮到初始化的跨文件全局变量！（修复方法：改用局部静态单例函数 `int get_base_port() { static int p = fetch_default_port(); return p; }` 按需首次调用初始化） |

---

## 五、联动模块 01：在日常 Makefile 与 CMake 中规范集成 Sanitizers

至此，编译期 Sanitizers 家族（ASan + LSan + UBSan）已全部亮相。在真实项目里，不要去硬改默认发布编译参数，而是像 [模块 01](../../01-build-systems/) 学过的那样提供一个 **可选构建开关**（日常开发和 CI 单元测试打开，正式打包发布关闭）：

### 5.1 Makefile 标准开关写法

```makefile
CFLAGS  := -Wall -Wextra -g -O1
LDFLAGS :=

# 用法：make SAN=1 开启全套地址/泄漏/未定义行为检测；普通 make 则不开启
ifeq ($(SAN),1)
    SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer
    CFLAGS    += $(SAN_FLAGS)
    LDFLAGS   += $(SAN_FLAGS)   # 切记：链接阶段也必须传入 -fsanitize，才能链入运行时库！
endif
```

### 5.2 现代 CMake（Target 级）标准开关写法

```cmake
option(ENABLE_SANITIZERS "Enable ASan + LSan + UBSan for development & CI" OFF)

if(ENABLE_SANITIZERS)
    add_library(project_sanitizers INTERFACE)
    target_compile_options(project_sanitizers INTERFACE
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
        -g -O1
    )
    target_link_options(project_sanitizers INTERFACE
        -fsanitize=address,undefined
    )
    # 让你的业务目标直接链接这个 INTERFACE 目标即可同时继承编译与链接参数
    target_link_libraries(my_app PRIVATE project_sanitizers)
endif()
```

---

## 六、高频选项速查与动手练习

### 6.1 本节高频选项速查

| 编译 / 运行期选项 | 示例 | 作用 |
|---|---|---|
| `-fsanitize=address,undefined` | `gcc -g -O1 -fsanitize=address,undefined a.c` | 一次编译同时开启 ASan + LSan + UBSan |
| `ASAN_OPTIONS=detect_leaks=0` | `ASAN_OPTIONS=detect_leaks=0 ./leak_demo` | 临时关闭 LSan 内存泄漏检查（仅查越界与 UAF 时提速） |
| `LSAN_OPTIONS=suppressions=lsan.supp` | `LSAN_OPTIONS=suppressions=lsan.supp ./leak_demo` | 加载泄漏抑制规则文件，屏蔽第三方库已知泄漏 |
| `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1` | `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 ./ub_san` | 让 UBSan 打印完整调用栈并在首个 UB 处立即终止退出 |
| `ASAN_OPTIONS=check_initialization_order=1:strict_init_order=1` | 见第 4 节 C++ 示例 | 开启 C++ 跨文件全局动态初始化顺序严格检测（影子字节 `f6`） |

### 6.2 动手练习

1. **验证“修掉头节点 `Direct leak` 即可一锅端掉 `Indirect leak`”**：在 `leak_demo.c` 的 `process_one_request` 返回前只加上 `free(pkt->payload); free(pkt);`（或先试一下如果只写 `free(pkt);` 忘了先释放 `pkt->payload`，观察 `pkt->payload` 是不是从 `Indirect leak` 升级成了 `Direct leak`！）（练完恢复原代码）。
2. **用 `memcpy` 安全修复嵌入式未对齐读取**：把 `ub_demo.c` 第 34~35 行的指针强转解引用改为 `uint32_t magic = 0; memcpy(&magic, raw_packet + offset, sizeof(magic));`，重新编译运行 `./ub_san align`，确认 UBSan 零报错且正确输出小端魔数 `0x12345678`（练完恢复原代码）。
3. **验证链接顺序如何掩盖 C++ 初始化 bug，而 `strict_init_order=1` 仍能揪出它**：手动把 `g++` 编译参数里的文件顺序倒过来：`g++ -Wall -Wextra -g -O1 -fsanitize=address init_b.cpp init_a.cpp -o init_order_ok`，直接跑 `./init_order_ok` 会看到表面输出变成了正常的 `8081`；但再执行 `ASAN_OPTIONS=check_initialization_order=1:strict_init_order=1 ./init_order_ok`，观察 ASan 是否依然能识破这处脆弱的跨文件顺序依赖！（练完执行 `make clean`）。
4. **测试临时关闭 LSan**：执行 `ASAN_OPTIONS=detect_leaks=0 ./leak_demo`，确认程序以退出码 `0` 安静退出。

---

## 下一步

到这里为止，编译期三剑客（ASan / LSan / UBSan）已经全部拿下。但它们有两个先天局限：
1. **必须拿源码重新编译**——如果你手里只有一个现成的二进制程序或闭源第三方库，根本没法加 `-fsanitize`；
2. **抓不到“读取未初始化内存（Uninitialized Read）”**——比如 `int x; if (x > 0) ...`，变量 `x` 的栈地址本身完全合法（影子内存是 `00`），ASan 完全不会报警，但程序每次跑出来的分支结果全看栈上残留垃圾值！

下一节 **实验 04 · 免重编二进制排障：Valgrind Memcheck、未初始化读取、`memcpy` 重叠与四类泄漏** 将正式进入 Valgrind 动态二进制插桩世界，补上这块关键拼图。

返回模块首页：[04 - 内存故障与并发安全专题](../README.md)
