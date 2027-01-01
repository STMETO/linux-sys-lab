# 实验 04：免重编二进制排障 —— Valgrind Memcheck、未初始化读取、内存重叠与四类泄漏

> **目标**：搞懂为什么 ASan 抓不到“未初始化内存读取”，而 Valgrind Memcheck 无需重新编译程序就能借助 **动态二进制插桩（LibVEX IR）** 与 **`A-bits` / `V-bits` 双层影子状态** 捕获非法访存与未初始化分支；逐行读懂 `--track-origins=yes` 溯源、免重编堆越界/UAF、`strcpy` 参数内存重叠以及 **四类内存泄漏（`definitely` / `indirectly` / `possibly` / `still reachable`）** 报告，并理清 `ASan / MSan / LSan / UBSan / Memcheck` 的互补边界。
>
> **预计耗时**：45 ~ 60 分钟
>
> **前置实验**：[实验 03：内存泄漏追踪 LSan、未定义行为 UBSan 与工程集成](../03-lsan-ubsan-and-init-order/)

---

## 一、小背景与实验代码速览

### 1.1 先亲眼看看 ASan 的盲区：未初始化变量把分支带偏了，ASan 却毫无反应

前三节学习的 ASan / LSan / UBSan 运行快、定位准，但在实际工程中很快会遇到两类它们覆盖不到的情况：

1. **手里没有源码或无法重新编译**：拿到的是已经编译好的可执行文件，或者调用了第三方闭源 `.so` 动态库，无法通过重新加 `-fsanitize=address` 编译来插桩；
2. **读取未初始化内存（Uninitialized Read）**：在栈上定义局部变量或用 `malloc` 申请堆块后，漏给某个成员赋初值就拿去做 `if` 判断。

这两类问题背后的核心差异在于——**“这块地址能不能访问”和“里面的数据有没有初始化”是两件完全不同的事**：

| 检查维度 | 典型代码示例（假设 `int *p = malloc(4);`） | ASan | Valgrind Memcheck |
|---|---|---|---|
| **地址能否合法访问** | `p[1] = 0;`（堆越界）或 `free(p); x = p[0];`（释放后使用） | ✅ 能检测 | ✅ 能检测 |
| **数据是否已经初始化** | 刚 `malloc(4)` 还没赋值就执行 `if (p[0] == 100)` | ❌ 不追踪 | ✅ 能检测 |

在 ASan 的影子内存里，只要 `p[0]` 落在合法申请且尚未释放的区间内，对应的影子字节就是允许访问状态（整 8 字节可访问记为 `00`，末尾部分字节可访问记为 `01 ~ 07`）。至于这 4 个字节里装的是刚赋的业务值还是内存残留的随机垃圾，ASan 并不记录。

先把本实验的两个对照程序编译出来验证一下：

```bash
cd /home/debug-learning-lab/labs/04-memory/04-valgrind-memcheck-and-uninit
make
./memcheck_asan uninit
```

运行输出：

```text
[uninit] CRC enabled (device=42, baud=115200)
```

可以看到：尽管 `memcheck_asan` 同时开启了 `-fsanitize=address,undefined`，面对未初始化的 `enable_crc` 字段依然 **零报错、退出码 `0`**。接下来我们就把 **未加任何 `-fsanitize` 编译选项的普通二进制 `memcheck_raw`** 直接交给 `valgrind` 检测。

### 1.2 先看懂 [memcheck_demo.c](memcheck_demo.c) 的 4 个实验场景

动手运行前，先对照行号浏览一遍 [memcheck_demo.c](memcheck_demo.c) 中的 4 个函数：

```c
// 串口配置结构体：其中 enable_crc 在快速模式（profile == 1）下被漏掉了初始化
 5  typedef struct { int device_id; int baud_rate; int enable_crc; } SerialConfig;

21  static void fill_serial_config(SerialConfig *cfg, int profile) {
23      cfg->device_id = 42;
24      cfg->baud_rate = 115200;
25      if (profile == 0) { cfg->enable_crc = 1; }   // profile == 1 时漏填了 enable_crc
28  }

// ① 场景 uninit（第 32 ~ 48 行）：第 33 行进入函数开辟栈帧 -> 第 34 行声明 local_cfg
//    -> 第 38 行整块结构体复制给 backup_cfg -> 第 41 行用 backup_cfg.enable_crc 做 if 判断
32  static void demo_uninit_read(void)
33  {
34      SerialConfig local_cfg;
35      fill_serial_config(&local_cfg, 1);
38      SerialConfig backup_cfg = local_cfg;         // 单纯复制只传播未初始化状态，不报警
41      if (backup_cfg.enable_crc != 0) { ... }      // 真正决定条件分支跳转时触发报警
48  }

// ② 场景 invalid（第 52 ~ 63 行）：第 54 行 malloc(8) -> 第 58 行 buf[8] = 'Z' 越界写 1 字节
//    -> 第 59 行 free(buf) -> 第 62 行释放后继续读取 buf[0]

// ③ 场景 overlap（第 66 ~ 79 行）：第 76 行 frame = "HEAD:1234567890"
//    -> 第 77 行调用 strip_header_unsafe(frame, frame + 5)，第 69 行 strcpy 源与目的区间重叠

// ④ 场景 leaks（第 83 ~ 107 行）：一次构造出 Valgrind 四种未释放堆块：
//    - 第 86 行：128 B 首地址赋给全局变量 g_reachable_cache（still reachable）
//    - 第 92 行：48 B 偏移 +8 后赋给全局变量 g_interior_ptr（possibly lost）
//    - 第 99 行：8 B 父节点局部指针丢失（definitely lost），连带第 101 行 64 B 子块（indirectly lost）
```

---

## 二、底层原理：为什么 Valgrind 不用重编，还能追踪到每一个未初始化 Bit？

### 2.1 动态二进制插桩（LibVEX 中间表示翻译）

一条普通的 C 语句 `buf[8] = 'Z';` 编译后对应类似 `movb $0x5a, 8(%rax)` 的机器指令：

- **ASan 的做法（编译期插桩）**：GCC / Clang 在编译源码时，直接把检查影子内存的指令一起编进最终的 ELF 可执行文件中。如果手里只有一个普通 ELF 文件，没法靠加个运行参数让它凭空长出 ASan 检查逻辑。
- **Valgrind 的做法（运行期动态二进制插桩）**：执行 `valgrind ./memcheck_raw` 时，磁盘上的 ELF 文件一字节都不用改。Valgrind 先接管进程执行，通过核心引擎 **`LibVEX`** 在运行期读取即将执行的机器指令，将其 **翻译为平台无关的中间表示（VEX IR）**，由 `Memcheck` 插件在 IR 层面插入地址与初始化状态检查逻辑，再重新生成机器指令交给物理 CPU 执行（翻译后的代码块会缓存起来供循环重复执行）：

```mermaid
flowchart LR
    ELF["磁盘上的普通 ELF<br/>(memcheck_raw 保持不变)"] --> VEX["LibVEX 读取机器指令<br/>翻译为中间表示 VEX IR"]
    VEX --> INST["Memcheck 插入 A-bits<br/>与 V-bits 状态检查逻辑"]
    INST --> JIT["重新生成机器码并缓存<br/>交给物理 CPU 执行"]

    style ELF fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style VEX fill:#fef3c7,stroke:#d97706,color:#78350f
    style INST fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style JIT fill:#dcfce7,stroke:#16a34a,color:#14532d
```

把两者放在一起对比，就能明白各自的适用边界：

| 对比项目 | ASan（`-fsanitize=address`） | Valgrind Memcheck |
|---|---|---|
| **插桩时机** | 编译期间（修改生成的 ELF 指令与栈/全局布局） | 运行期间（动态翻译机器指令 + `vgpreload` 接管分配器） |
| **是否需要源码重新编译** | 通常需要 | **不需要**（普通二进制与第三方闭源 `.so` 均可直接跑） |
| **典型运行耗时** | 约慢 **2 倍** | 约慢 **10 ~ 30 倍** |
| **堆越界 / UAF / 重复释放** | ✅ 精准 | ✅ 精准 |
| **栈数组 / 全局数组轻度越界** | ✅ 编译期插入了栈红区与全局红区 | ⚠️ 有限（无法改写已编好二进制的栈帧局部变量间距） |
| **未初始化内存读取** | ❌ 不支持 | ✅ 逐 bit 精准追踪 |

> **与 [模块 02 实验 06（`strip` 与调试符号）](../../02-elf-and-linking/06-debuginfo-strip-and-addr2line/) 的联动**：哪怕一个二进制已经执行过 `strip` 剥离了全部符号和调试信息，Valgrind 依然能照常检出非法访存和未初始化错误——只是报错位置会从 `demo_invalid_heap (memcheck_demo.c:58)` 退化成 `0x10933A: ???`。也就是说，**“能否检出内存错误”与“能否把地址还原成源码行号”是两码事**；保留 `-g` 或归档独立的 `.debug` 符号文件能让排障直达源码行。

---

### 2.2 双层影子状态（`A-bits` + `V-bits`）与结构体复制防误报机制

为了同时检查“地址能不能碰”和“值有没有初始化”，Memcheck 在后台维护了 **两套** 影子状态——可以简单记为 **`A-bit` 管地址，`V-bit` 管数据**：

1. **`A-bits`（Addressability，每字节对应 1 个 bit）**：记录该字节地址当前是否允许访问。
   假设执行 `char *p = malloc(4);`，Memcheck 接管 `malloc` 后在堆块两侧围上不可访问的红区：
   - `p[-1]`、`p[4]`：`A-bit = 0`（不可访问，一旦读写立刻报 `Invalid read/write`）；
   - `p[0] ~ p[3]`：`A-bit = 1`（合法可访问）；
   - 执行 `free(p)` 后：`p[0] ~ p[3]` 的 `A-bit` 全部翻回 `0`（再读就报 UAF）。
2. **`V-bits`（Validity，每字节对应 8 个 bits，连 CPU 寄存器也配套维护 V-bits）**：精确到 **每一个二进制位** 记录该位是否已经写入过确定值。这也是 Memcheck 能够识别结构体位域（bit-field）初始化、同时运行开销较大的核心原因。

对比常见内存操作对两套状态位的影响：

| 内存操作 | `A-bits`（地址可访问性） | `V-bits`（数据已定义性） |
|---|---|---|
| `malloc(4)` 刚返回 | `1`（可访问） | **未初始化**（地址合法，但内容是随机残留值） |
| `calloc(1, 4)` 刚返回 | `1`（可访问） | **已初始化**（由 `calloc` 保证清零） |
| 执行 `p[0] = 'A'` | `1`（可访问） | `p[0]` 变为 **已初始化**，`p[1..3]` 仍为 **未初始化** |
| 执行 `free(p)` | `0`（不可访问） | 地址本身已禁止访问，不再关心数据位 |

理解了 `V-bits`，再看一个非常关键的设计细节：**为什么在 [memcheck_demo.c](memcheck_demo.c) 第 38 行执行 `SerialConfig backup_cfg = local_cfg;` 整块复制时，明明 `enable_crc` 还没初始化，Memcheck 却不在这行报警，非要等到第 41 行 `if (backup_cfg.enable_crc != 0)` 才报警？**

想一下 C 语言结构体的内存对齐填充（Padding）：

```c
struct Example {
    char a;   // 偏移 0（1 字节）
              // 偏移 1 ~ 3（编译器自动塞入 3 字节未初始化 Padding！）
    int  b;   // 偏移 4 ~ 7（4 字节）
};
```

即便你老老实实给 `a` 和 `b` 都赋了初值，中间那 3 个对齐填充字节依然是未初始化的！当编译器生成一条 64 位寄存器读写指令把整个 `struct Example` 拷贝一份时，如果“一读到未初始化字节就报错”，全天下的 C 程序都会被误报淹没。

因此 Memcheck 采用了严密的 **状态传播 + 危险使用点拦截** 规则，对应 `demo_uninit_read` 的四步状态演化：

| 执行步骤 | `device_id` 状态 | `baud_rate` 状态 | `enable_crc` 状态 | Memcheck 动作 |
|---|---|---|---|---|
| ① 第 34 行 `SerialConfig local_cfg;` | ❌ 未初始化 | ❌ 未初始化 | ❌ 未初始化 | 栈上开辟空间，不报警 |
| ② 第 35 行 `fill_serial_config(&local_cfg, 1);` | ✅ 已初始化 (`42`) | ✅ 已初始化 (`115200`) | ❌ 未初始化 | 前两项标为已定义，不报警 |
| ③ 第 38 行 `backup_cfg = local_cfg;` | ✅ 已初始化 (`42`) | ✅ 已初始化 (`115200`) | ❌ **未初始化状态随数据同步传播** | 单纯数据搬运，**只传播 V-bits，不报警** |
| ④ 第 41 行 `if (backup_cfg.enable_crc != 0)` | — | — | ❌ 未初始化数据决定分支走向 | **立刻报警！** |

```mermaid
flowchart TD
    S1["① 开辟栈帧创建 local_cfg<br/>(三个成员 V-bits 均未初始化)"] --> S2["② fill_serial_config 仅填前两项<br/>(enable_crc 仍为未初始化)"]
    S2 --> S3["③ backup_cfg = local_cfg 整块拷贝<br/>(V-bits 随数据复制到 backup_cfg，不误报)"]
    S3 --> S4["④ if (backup_cfg.enable_crc != 0)<br/>(未初始化值影响分支跳转 / 寻址 / 系统调用)"]
    S4 --> ERR["触发报警：Conditional jump or move depends on uninitialised value(s)"]

    style S1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S3 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style S4 fill:#fef3c7,stroke:#d97706,color:#78350f
    style ERR fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

---

## 三、实战一：未初始化读取、免重编越界/UAF 与参数重叠逐行拆解

### 3.1 抓获未初始化读取并溯源诞生地（`--track-origins=yes`）

由于未初始化数据可能在结构体和变量之间被拷贝了好几手才触发 `if` 报警，单看触发点往往不知道源头在哪。加上 **`--track-origins=yes`** 运行普通版 `memcheck_raw`，让 Memcheck 一并追查未初始化数据的诞生地：

```bash
valgrind --track-origins=yes ./memcheck_raw uninit
```

完整输出如下：

```text
==2946703== Memcheck, a memory error detector
==2946703== Copyright (C) 2002-2017, and GNU GPL'd, by Julian Seward et al.
==2946703== Using Valgrind-3.18.1 and LibVEX; rerun with -h for copyright info
==2946703== Command: ./memcheck_raw uninit
==2946703==
==2946703== Conditional jump or move depends on uninitialised value(s)
==2946703==    at 0x109260: demo_uninit_read (memcheck_demo.c:41)
==2946703==    by 0x1094B4: main (memcheck_demo.c:114)
==2946703==  Uninitialised value was created by a stack allocation
==2946703==    at 0x109221: demo_uninit_read (memcheck_demo.c:33)
==2946703==
[uninit] CRC disabled (device=42, baud=115200)
==2946703==
==2946703== HEAP SUMMARY:
==2946703==     in use at exit: 0 bytes in 0 blocks
==2946703==   total heap usage: 1 allocs, 1 frees, 4,096 bytes allocated
==2946703==
==2946703== All heap blocks were freed -- no leaks are possible
==2946703==
==2946703== For lists of detected and suppressed errors, rerun with: -s
==2946703== ERROR SUMMARY: 1 errors from 1 contexts (suppressed: 0 from 0)
```

逐行拆解上面每一条 Valgrind 输出语句：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `==2946703== Memcheck ...` + `Using Valgrind-3.18.1 and LibVEX` + `Command: ./memcheck_raw uninit` | Valgrind 每行报告都以 `==进程PID==` 开头，便于和程序自身的标准输出区分；默认工具即为 `Memcheck`，底层翻译引擎为 `LibVEX` |
| `Conditional jump or move depends on uninitialised value(s)` | **核心错误定性**：程序执行了条件跳转或条件传送指令（对应 C 代码里的 `if`），而决定条件真假的数据含有 **未初始化位** |
| `at 0x109260: demo_uninit_read (memcheck_demo.c:41)` / `by 0x1094B4: main (memcheck_demo.c:114)` | **危险使用点调用栈**：最内层 `at` 指向第 41 行 `if (backup_cfg.enable_crc != 0)`（第 38 行拷贝并未报警），外层 `by` 是调用者 `main` |
| `Uninitialised value was created by a stack allocation` + `at ... demo_uninit_read (memcheck_demo.c:33)` | **`--track-origins=yes` 溯源结果与栈精度说明**：尽管中间经过了 `backup_cfg = local_cfg` 复制，它仍追查出这份未初始化数据来自栈分配。**注意行号是第 33 行（函数入口 `{`）而非第 34 行变量声明**——因为编译器在函数序言处用一条 `sub %rsp` 指令一次性开辟整个栈帧，所以栈变量溯源通常只能定位到 **分配该栈帧的函数入口**，具体是函数里哪个局部变量或成员漏赋值需结合源码核对（若源自堆内存，则会显示 `created by a heap allocation` 并精确定位到那次 `malloc` 调用栈） |
| `total heap usage: 1 allocs, 1 frees, 4,096 bytes allocated` | `uninit` 业务代码虽未调用 `malloc`，但当前容器环境（glibc 2.35）下首次调用 `printf` 时标准库内部为 `stdout` 动态申请并在退出时释放了 4,096 字节缓冲区（具体大小及是否走堆分配取决于标准库实现与终端/管道输出设备类型） |
| `All heap blocks were freed -- no leaks are possible` | 进程退出时 `in use at exit` 为 0，无任何未释放堆内存 |
| `ERROR SUMMARY: 1 errors from 1 contexts (suppressed: 0 from 0)` | 全程在 1 处上下文检出 1 次错误；注意 Valgrind 默认报警后 **不会中止程序**，而是继续执行完后续逻辑以便一次收集多个问题 |

**修复建议**：在初始化函数 `fill_serial_config` 中显式写出默认分支（如 `cfg->enable_crc = (profile == 0);`），同时对于局部变量配置结构体，若零值符合业务默认语义，可在定义时直接写成 `SerialConfig local_cfg = {0};`。

---

### 3.2 免重编抓获堆越界写与释放后读（`invalid`）

哪怕手里只有一份未加 `-fsanitize=address` 的普通二进制 `memcheck_raw`，直接用 `valgrind` 运行 `invalid` 场景，同样能一次性抓出堆越界写与释放后读取（UAF）：

```bash
valgrind ./memcheck_raw invalid
```

真实输出如下：

```text
==2951214== Memcheck, a memory error detector
==2951214== Copyright (C) 2002-2017, and GNU GPL'd, by Julian Seward et al.
==2951214== Using Valgrind-3.18.1 and LibVEX; rerun with -h for copyright info
==2951214== Command: ./memcheck_raw invalid
==2951214==
==2951214== Invalid write of size 1
==2951214==    at 0x10933A: demo_invalid_heap (memcheck_demo.c:58)
==2951214==    by 0x1095C5: main (memcheck_demo.c:116)
==2951214==  Address 0x4a8e048 is 0 bytes after a block of size 8 alloc'd
==2951214==    at 0x4848899: malloc (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)
==2951214==    by 0x10930B: demo_invalid_heap (memcheck_demo.c:54)
==2951214==    by 0x1095C5: main (memcheck_demo.c:116)
==2951214==
==2951214== Invalid read of size 1
==2951214==    at 0x10934D: demo_invalid_heap (memcheck_demo.c:62)
==2951214==    by 0x1095C5: main (memcheck_demo.c:116)
==2951214==  Address 0x4a8e040 is 0 bytes inside a block of size 8 free'd
==2951214==    at 0x484B27F: free (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)
==2951214==    by 0x109348: demo_invalid_heap (memcheck_demo.c:59)
==2951214==    by 0x1095C5: main (memcheck_demo.c:116)
==2951214==  Block was alloc'd at
==2951214==    at 0x4848899: malloc (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)
==2951214==    by 0x10930B: demo_invalid_heap (memcheck_demo.c:54)
==2951214==    by 0x1095C5: main (memcheck_demo.c:116)
==2951214==
[invalid] after free buf[0] = A
==2951214==
==2951214== HEAP SUMMARY:
==2951214==     in use at exit: 0 bytes in 0 blocks
==2951214==   total heap usage: 2 allocs, 2 frees, 4,104 bytes allocated
==2951214==
==2951214== All heap blocks were freed -- no leaks are possible
==2951214==
==2951214== For lists of detected and suppressed errors, rerun with: -s
==2951214== ERROR SUMMARY: 2 errors from 2 contexts (suppressed: 0 from 0)
```

逐行拆解上面两段报错的每一个字段：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `Invalid write of size 1` + `at ... demo_invalid_heap (memcheck_demo.c:58)` | **错误 1 定性与第一现场**：在 `memcheck_demo.c` 第 58 行（`buf[idx] = 'Z'`）发生了一次 **1 字节非法写入**（目标地址 `A-bit = 0`） |
| `Address 0x4a8e048 is 0 bytes after a block of size 8 alloc'd` | **相对块尾边界的偏移量**：很多初学者疑惑“越界了 1 字节为什么写 `0 bytes after` 而不是 `1`？”——因为 Memcheck 计算的是 **距离合法块末尾之后隔了多少字节**（`0x4a8e040 ~ 0x4a8e047` 为合法的 `buf[0..7]`，紧挨块尾的第一个越界字节 `buf[8]` 即 `0x4a8e048` 偏移为 `0 bytes after`，`buf[9]` 则是 `1 byte after`），而写了几个字节由上一行 `size 1` 表示 |
| `at ... malloc (in .../vgpreload_memcheck-amd64-linux.so)` + `by ... (memcheck_demo.c:54)` | **免重编劫持原理**：`vgpreload_memcheck` 是 Valgrind 启动进程时自动动态预加载的替换库，直接接管了标准库的 `malloc` / `free`，在堆块前后加上 `A-bits = 0` 红区并记录第 54 行申请栈 |
| `Invalid read of size 1` + `at ... demo_invalid_heap (memcheck_demo.c:62)` | **错误 2 定性与继续运行特性**：不同于 ASan 默认遇错即退出，Valgrind 默认记录错误后继续运行，因此顺着捕获了第 62 行 `printf` 读取 `buf[0]` 的 **1 字节非法读取** |
| `Address 0x4a8e040 is 0 bytes inside a block of size 8 free'd` + `free`（第 59 行） + `Block was alloc'd at`（第 54 行） | **UAF 三段调用栈**：Memcheck 接管 `free` 后将释放块暂存于延迟复用队列并将整块标为 `A-bits = 0`，完整给出 **第 62 行非法读取 -> 第 59 行释放位置 -> 第 54 行最初申请位置**（注意随后仍打印出 `after free buf[0] = A`，说明 `free` 并不会立即把旧内存清零，这正是不用工具时 UAF 极难察觉的原因） |
| `total heap usage: 2 allocs, 2 frees, 4,104 bytes allocated` | 2 次堆分配分别是第 54 行的 `malloc(8)`（8 B）和当前环境下 `printf` 申请的 `stdout` 缓冲区（4,096 B），合计 `4,104` 字节 |
| `ERROR SUMMARY: 2 errors from 2 contexts (suppressed: 0 from 0)` | 本次运行共在 2 处代码上下文捕获了 2 个非法访存错误 |

> **工程边界与避坑提醒**：
> 1. **切勿混跑**：ASan 插桩二进制（`memcheck_asan`）与 Valgrind 各自接管了影子地址空间和 `malloc`/`free`，**绝不能执行 `valgrind ./memcheck_asan`**，必须用插桩版单独跑 ASan、用普通版（`memcheck_raw`）单独跑 Valgrind。
> 2. **互补而非绝对无盲区**：ASan 补齐了 Memcheck 难以捕获的栈/全局轻度越界，Memcheck 补齐了 ASan 无法追踪的未初始化读取与闭源库访存；但两者都属于 **动态检测工具**，只能检查本次运行实际走到过的代码路径（未触发的分支或恰好跳进另一块合法内存的大跨度野指针仍需结合单元测试覆盖率与静态分析）。

---

### 3.3 参数内存区间重叠（`overlap`）

在解析串口数据帧或网络报文时，为了省掉临时数组，有人会写出 `strcpy(frame, frame + 5)` 试图原地去掉前 5 个字节的 `"HEAD:"` 包头。对照 `char frame[24] = "HEAD:1234567890";` 的真实字节下标看一下：

| 数组下标 | `0..4` | **`5..10`（共 6 字节重叠！）** | `11..15` |
|---|---|---|---|
| **初始内容** | `H E A D :` | **`1 2 3 4 5 6`** | `7 8 9 0 \0` |
| **源区间 `src`（`frame + 5`，共 11 B）** | — | **属于源区间** | 属于源区间 |
| **目标区间 `dst`（`frame + 0`，共 11 B）** | 属于目标区间 | **也属于目标区间** | — |

可以看到，下标 `5 ~ 10` 这 6 个字节同时处于源区间和目标区间内！在 C 标准中，`strcpy`、`strncpy`、`strcat`、`memcpy` 的源和目的指针带有 `restrict`（互不重叠）约定；一旦区间重叠就属于未定义行为——某些平台或输入长度下触发 SIMD 向量指令、分块拷贝或反向拷贝时，数据会被静默写花。

运行 `overlap` 场景观察 Memcheck 的拦截报告：

```bash
valgrind ./memcheck_raw overlap
```

真实输出如下：

```text
==2951228== Memcheck, a memory error detector
==2951228== Copyright (C) 2002-2017, and GNU GPL'd, by Julian Seward et al.
==2951228== Using Valgrind-3.18.1 and LibVEX; rerun with -h for copyright info
==2951228== Command: ./memcheck_raw overlap
==2951228==
==2951228== Source and destination overlap in strcpy(0x1fff000a70, 0x1fff000a75)
==2951228==    at 0x484EF00: strcpy (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)
==2951228==    by 0x109394: strip_header_unsafe (memcheck_demo.c:69)
==2951228==    by 0x1093ED: demo_param_overlap (memcheck_demo.c:77)
==2951228==    by 0x1095E6: main (memcheck_demo.c:118)
==2951228==
[overlap] stripped frame = 1234567890
==2951228==
==2951228== HEAP SUMMARY:
==2951228==     in use at exit: 0 bytes in 0 blocks
==2951228==   total heap usage: 1 allocs, 1 frees, 4,096 bytes allocated
==2951228==
==2951228== All heap blocks were freed -- no leaks are possible
==2951228==
==2951228== For lists of detected and suppressed errors, rerun with: -s
==2951228== ERROR SUMMARY: 1 errors from 1 contexts (suppressed: 0 from 0)
```

逐行拆解输出：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `Source and destination overlap in strcpy(0x1fff000a70, 0x1fff000a75)` | **核心错误定性**：`strcpy(dst, src)` 的目的地址 `0x1fff000a70` 与源地址 `0x1fff000a75` 相距 5 字节，而待拷贝字符串（含 `'\0'`）长 11 字节，源与目的区间发生了 6 字节重叠 |
| `at ... strcpy (in .../vgpreload_memcheck-amd64-linux.so)` / `by ... strip_header_unsafe (memcheck_demo.c:69)` / `by ... demo_param_overlap (memcheck_demo.c:77)` | `vgpreload_memcheck` 接管了标准库的 `strcpy`，在拷贝前校验源与目的区间是否相交，并准确打印第 69 行与第 77 行调用栈 |
| `[overlap] stripped frame = 1234567890` | 当前环境下恰好从低地址向高地址复制没有写坏结果，容易给人“代码没问题”的假象；换用不同架构或触发宽指令优化时就会出故障 |

对照三个常用拷贝函数的分工与正确修复方式：

| 函数 | 是否允许内存重叠 | 适用场景与嵌入式注意事项 |
|---|---|---|
| `strcpy` | ❌ 不允许 | 仅用于确认互不重叠的以 `'\0'` 结尾的文本字符串 |
| `memcpy` | ❌ 不允许 | 仅用于确认互不重叠的二进制内存块复制（注：现代 x86-64 glibc 下 `memcpy` 与 `memmove` 共用 AVX 入口时 Valgrind 可能不重复报警，但 ASan 仍会严格报错拦截） |
| **`memmove`** | **✅ 允许** | **只要源和目的可能指向同一缓冲区的原地搬移，一律用 `memmove`** |

- **文本字符串原地前移**：`memmove(dst, src, strlen(src) + 1);`（`+ 1` 用于把末尾结束符 `'\0'` 一并搬过去）；
- **嵌入式串口/网络二进制帧原地前移**：二进制载荷中间完全可能出现合法的 `0x00` 字节，**绝不能用 `strlen()` 计算长度**，必须传入收包拿到的真实帧长度 `frame_len`：

  ```c
  if (frame_len >= 5) {
      memmove(frame, frame + 5, frame_len - 5);
      frame_len -= 5;
  }
  ```

---

## 四、实战二：彻底分清 Memcheck 四类内存泄漏（`leaks`）

进程退出时，Memcheck 会从 **根集合（Root Set：全局变量、静态变量、存活栈帧以及 CPU 寄存器中的指针）** 出发扫描所有尚未释放的堆块，并根据 **“是否还有指针能找到它”** 以及 **“指针指在块首地址还是块内部”**，将其划分为 **4 类**：

```mermaid
flowchart LR
    subgraph ROOT["退出时的根集合 Root Set (全局/静态变量 / 栈 / 寄存器)"]
        G1["g_reachable_cache"]
        G2["g_interior_ptr"]
        G3["(局部指针 parent 已随栈帧销毁)"]
    end

    B1["128 B 堆块 (首地址 +0)<br/>still reachable (仍然可达)"]
    B2["48 B 堆块 (指在内部 +8 处)<br/>possibly lost (疑似丢失)"]
    B3["8 B 父节点 LeakNode<br/>definitely lost (确定丢失)"]
    B4["64 B 子缓冲区 child_buf<br/>indirectly lost (间接丢失)"]

    G1 -->|指向块首地址| B1
    G2 -->|内部指针 +8| B2
    G3 -.->|无任何根指针指向| B3
    B3 -->|child_buf 字段指向| B4

    style B1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style B2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style B3 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style B4 fill:#ffedd5,stroke:#ea580c,color:#7c2d12
```

加上 `--leak-check=full --show-leak-kinds=all` 运行 `leaks` 场景，一次性观察全部四类记录：

```bash
valgrind --leak-check=full --show-leak-kinds=all ./memcheck_raw leaks
```

真实输出如下：

```text
==2951243== Memcheck, a memory error detector
==2951243== Copyright (C) 2002-2017, and GNU GPL'd, by Julian Seward et al.
==2951243== Using Valgrind-3.18.1 and LibVEX; rerun with -h for copyright info
==2951243== Command: ./memcheck_raw leaks
==2951243==
[leaks] created node with child='orphaned-child-data'
==2951243==
==2951243== HEAP SUMMARY:
==2951243==     in use at exit: 248 bytes in 4 blocks
==2951243==   total heap usage: 5 allocs, 1 frees, 4,344 bytes allocated
==2951243==
==2951243== 48 bytes in 1 blocks are possibly lost in loss record 1 of 4
==2951243==    at 0x4848899: malloc (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)
==2951243==    by 0x109485: demo_four_leaks (memcheck_demo.c:92)
==2951243==    by 0x109607: main (memcheck_demo.c:120)
==2951243==
==2951243== 64 bytes in 1 blocks are indirectly lost in loss record 2 of 4
==2951243==    at 0x4848899: malloc (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)
==2951243==    by 0x1094EF: demo_four_leaks (memcheck_demo.c:101)
==2951243==    by 0x109607: main (memcheck_demo.c:120)
==2951243==
==2951243== 72 (8 direct, 64 indirect) bytes in 1 blocks are definitely lost in loss record 3 of 4
==2951243==    at 0x4848899: malloc (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)
==2951243==    by 0x1094DA: demo_four_leaks (memcheck_demo.c:99)
==2951243==    by 0x109607: main (memcheck_demo.c:120)
==2951243==
==2951243== 128 bytes in 1 blocks are still reachable in loss record 4 of 4
==2951243==    at 0x4848899: malloc (in /usr/libexec/valgrind/vgpreload_memcheck-amd64-linux.so)
==2951243==    by 0x109435: demo_four_leaks (memcheck_demo.c:86)
==2951243==    by 0x109607: main (memcheck_demo.c:120)
==2951243==
==2951243== LEAK SUMMARY:
==2951243==    definitely lost: 8 bytes in 1 blocks
==2951243==    indirectly lost: 64 bytes in 1 blocks
==2951243==      possibly lost: 48 bytes in 1 blocks
==2951243==    still reachable: 128 bytes in 1 blocks
==2951243==         suppressed: 0 bytes in 0 blocks
==2951243==
==2951243== For lists of detected and suppressed errors, rerun with: -s
==2951243== ERROR SUMMARY: 2 errors from 2 contexts (suppressed: 0 from 0)
```

逐行拆解这份四类泄漏全集报告：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `in use at exit: 248 bytes in 4 blocks` | 退出时共有 4 个堆块未释放，总大小 `8 + 64 + 48 + 128 = 248` 字节 |
| `total heap usage: 5 allocs, 1 frees, 4,344 bytes allocated` | 累计 5 次分配、1 次释放（唯一释放的是 `printf` 的 4,096 B 缓冲区，`248 + 4,096 = 4,344` B） |
| `48 bytes in 1 blocks are possibly lost in loss record 1 of 4`（第 92 行） | **`possibly lost`（疑似丢失）**：没有任何指针指向块首地址，但 `g_interior_ptr` 指在块内部 `+8` 处。直接调用 `free(g_interior_ptr)` 是非法的；若属于自定义内存池故意跨过 8 字节头部保存载荷指针（销毁时执行 `free(g_interior_ptr - 8)`），则属于刻意设计；若是代码误执行 `ptr++` 弄丢了首地址，则是真泄漏 |
| `64 bytes in 1 blocks are indirectly lost in loss record 2 of 4`（第 101 行） | **`indirectly lost`（间接丢失）**：子块 `child_buf`（64 B）仅被已丢失的父节点 `parent` 引用，本身没有独立丢失，跟着父节点一起修复即可 |
| `72 (8 direct, 64 indirect) bytes in 1 blocks are definitely lost in loss record 3 of 4`（第 99 行） | **`definitely lost`（确定丢失，最高优先级修复目标）**：没有任何指针指向 `parent`（8 B），彻底失联。报告把整棵子树 `72`（`8 direct + 64 indirect`）汇总在此——提醒你修复时必须 **先释放成员再释放父结构体**：`free(parent->child_buf); free(parent);`（若只 `free(parent)`，那 64 B 子块就会直接变成新的 `definitely lost`！） |
| `128 bytes in 1 blocks are still reachable in loss record 4 of 4`（第 86 行） | **`still reachable`（仍然可达）**：退出时全局变量 `g_reachable_cache` 仍指着块首地址。启动时申请一次、贯穿进程全程的全局配置通常无需强求退出前 `free`；但若守护进程每处理一次请求就往全局链表里挂新节点却从不摘除，即便全部 `still reachable` 也会把内存撑爆 |
| `LEAK SUMMARY:` 五行汇总 | 分别汇总四类未释放字节数以及被抑制规则过滤的 `suppressed`（0 B） |
| `ERROR SUMMARY: 2 errors from 2 contexts` | **为什么展示了 4 条泄漏记录，错误数却是 `2`？** 因为 **“展示哪些记录”**（`--show-leak-kinds=all`）和 **“将哪些记录判定为错误”**（`--errors-for-leak-kinds=...`）是两个完全独立的开关！开启 `--leak-check=full` 时，`--errors-for-leak-kinds` 的默认值为 `definite,possible`，因此仅将 `definitely lost`（1 条）和 `possibly lost`（1 条）计入 `ERROR SUMMARY`（共 `2 errors`），而 `indirectly lost` 与 `still reachable` 默认均不单独计为错误 |

---

## 五、工程命令组合、Sanitizer 全家桶横向对比与动手练习

### 5.1 高频参数与 Makefile / CI 自动化集成

日常排障与接入自动化测试时，最常用的参数组合如下：

| 参数 | 工程作用与行为细节 |
|---|---|
| `--track-origins=yes` | 追查未初始化数据的源头（堆块定位到 `malloc` 调用栈，栈变量通常定位到分配栈帧的函数入口；额外增加约 1.5 ~ 2 倍开销） |
| `--leak-check=full` | 退出时除总表外，展开具体泄漏块的分配调用栈 |
| `--show-leak-kinds=all` | 展示全部四类未释放记录（含 `indirectly lost` 与 `still reachable`） |
| `--errors-for-leak-kinds=definite,possible` | 指定哪几类泄漏计入 `ERROR SUMMARY` 错误数（默认即为 `definite,possible`；若连可达块也要求清零可设为 `all`） |
| `--error-exitcode=99` | **Makefile / CI 自动化测试必加**：Valgrind 默认透传被测程序自身的退出码（只要 `main` 返回 `0`，即使检出越界 `$?` 仍是 `0`）；加上该参数后，Valgrind **默认仍会让程序继续运行至结束**，一旦全程检出计入 `ERROR SUMMARY` 的错误，就在 **进程最终退出时返回指定错误码 `99`** 让构建脚本感知失败 |
| `--log-file=valgrind-%p.log` | 将 Valgrind 报告单独写入带 PID 的日志文件，避免与程序的标准输出混杂 |

例如在之前学过的 `Makefile` 中增加一个自动化回归目标：

```makefile
memcheck: memcheck_raw
	valgrind --tool=memcheck \
		--track-origins=yes \
		--leak-check=full \
		--show-leak-kinds=all \
		--errors-for-leak-kinds=definite,possible \
		--error-exitcode=99 \
		./memcheck_raw

.PHONY: memcheck
```

只要检出非法访存、未初始化分支或确定/疑似泄漏，`make memcheck` 就会收到退出码 `99` 并立刻报错标红。

---

### 5.2 补齐拼图：`ASan / MSan / LSan / UBSan` 与 `Valgrind Memcheck` 横向对比

学到这里你可能会问：**既然 Sanitizers 家族里什么都有，难道就没有专门在编译期抓“未初始化内存读取”的 Sanitizer 吗？**

确实有，它叫 **`MemorySanitizer`（简称 `MSan`，编译选项 `-fsanitize=memory`）**。MSan 同样基于编译期逐 bit 影子内存插桩（且支持 `-fsanitize-memory-track-origins=2` 溯源），运行速度只慢约 **3 倍**，比 Valgrind 快得多。但它在 Linux C / C++ 工程落地上有两个硬门槛：

1. **编译器限制**：主流仅 **Clang / LLVM** 支持 `-fsanitize=memory`，标准 GCC 并未内置 MSan；
2. **全链路重编要求极苛刻**：使用 MSan 时，进程链接的 **所有动态库（包括 C++ 标准库 `libc++` 及全部第三方 `.so`）都必须用 `-fsanitize=memory` 重新编译一遍**！只要其中某个未插桩的第三方库函数往内存里写了初始化数据，MSan 看不到那次写入就会误以为内存仍未初始化，从而产生铺天盖地的假阳性误报。而 **Valgrind Memcheck 因为连标准库和闭源 `.so` 的机器指令都在运行期统一翻译插桩，天然没有这个问题**。

把前四节接触到的 5 款核心工具汇总成一张能力矩阵表：

| 检测维度 / 工程属性 | ASan (`address`) | MSan (`memory`) | LSan (`leak`) | UBSan (`undefined`) | Valgrind Memcheck |
|---|---|---|---|---|---|
| **是否需要源码重编** | ✅ 需要 | ✅ **全依赖链均需重编**（Clang） | ✅ 需要 | ✅ 需要 | **❌ 不需要** |
| **典型运行慢多少倍** | ~2x | ~3x | ~1.1x（退出扫描） | ~1.2x | **~10x ~ 30x** |
| **堆越界 / UAF / 双重释放** | ✅ 主力 | — | — | — | ✅ 主力（免重编） |
| **栈越界 / 全局变量越界** | ✅ 主力 | — | — | 部分（静态数组下标） | ⚠️ 有限 |
| **未初始化数据使用** | — | ✅ 主力（全源码可控时） | — | — | **✅ 主力（通用免重编）** |
| **内存泄漏** | 默认已集成 LSan | — | ✅ 主力 | — | ✅ 四类精细定性 |
| **有符号溢出 / 非法移位 / 对齐** | — | — | — | ✅ 主力 | — |

日常 Linux 与嵌入式开发推荐组合策略：
- **日常开发与单元测试默认开启**：`gcc -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer`（速度飞快，覆盖越界、UAF、泄漏与算术/移位 UB）；
- **专项排查未初始化变量或第三方闭源库故障**：使用不带 `-fsanitize` 的普通 `-g` 构建单独运行 `valgrind --track-origins=yes --leak-check=full`。

---

### 5.3 动手练习

1. **对比不加 `--track-origins=yes` 的输出差异**：执行 `valgrind ./memcheck_raw uninit`。观察输出依然能抓到第 41 行 `Conditional jump or move depends on uninitialised value(s)`，但少了第 33 行栈分配溯源，且末尾会提示 `Use --track-origins=yes to see where uninitialised values come from`。
2. **验证 `--show-leak-kinds` 与 `--errors-for-leak-kinds` 的独立控制**：依次对比以下两条命令的详细记录条数与末尾 `ERROR SUMMARY` 错误数：

   ```bash
   valgrind --leak-check=full ./memcheck_raw leaks
   valgrind --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all ./memcheck_raw leaks
   ```

   观察第一条默认只展开 `possibly lost` 与 `definitely lost` 两条记录；第二条加上 `--errors-for-leak-kinds=all`（等价于 `definite,indirect,possible,reachable`）后，四类记录全部计入错误，`ERROR SUMMARY` 会从 `2 errors from 2 contexts` 变为 `4 errors from 4 contexts`。
3. **验证 `--error-exitcode` 的运行与退出码行为**：执行下面两条命令，确认加上 `--error-exitcode=99` 后程序依然跑完全程（两处错误均被打印），并在结束时把退出码改为 `99`：

   ```bash
   valgrind -q ./memcheck_raw invalid ; echo "exit_code=$?"
   valgrind -q --error-exitcode=99 ./memcheck_raw invalid ; echo "exit_code=$?"
   ```

4. **修复未初始化与内存重叠缺陷并验收清零**：在 [memcheck_demo.c](memcheck_demo.c) 中给 `fill_serial_config` 补上 `cfg->enable_crc = (profile == 0);`，并将 `strip_header_unsafe` 中的 `strcpy(dst, src)` 改为 `memmove(dst, src, strlen(src) + 1);`，重新 `make` 后用 `valgrind --track-origins=yes --error-exitcode=99` 复测 `uninit` 与 `overlap`，确认两项均输出 `ERROR SUMMARY: 0 errors` 且退出码为 `0`（测完记得还原代码）。

---

## 下一步

到这里，我们已经能用 `ASan / LSan / UBSan`（有源码高速编译插桩）和 `Valgrind Memcheck`（免重编动态插桩抓越界、未初始化读取与退出泄漏）定位绝大多数**内存正确性**缺陷。

但实际系统里还有另一类棘手的内存问题：**程序跑完后 `Memcheck` 报告 `0 errors`、`in use at exit: 0 bytes`（所有堆块退出前都释放干净了，一字节都没漏），可守护进程在业务高峰期内存占用突然冲上几百 MB 被内核 OOM Killer 直接杀掉；或者申请了大量堆内存却只读写了其中极少数字节！**

下一节 **[实验 05：不泄漏为何也 OOM？—— Massif 堆/栈峰值剖析与 DHAT 访问效率诊断](../05-massif-and-dhat-profiling/)** 中，我们将用 Valgrind 工具集里的内存容量与效率剖析工具（`Massif` + `DHAT`）看清运行期内存水位曲线与短命冗余分配。
