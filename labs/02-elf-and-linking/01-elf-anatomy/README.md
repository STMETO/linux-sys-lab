# 实验 01：ELF 文件解剖 —— 从文件结构到内存加载

> 🎯 **目标**：先建立完整的 ELF 宏观认知（文件头、节头表、程序头表三大结构），搞清 C 代码里的函数与变量分别落在 `.text` / `.rodata` / `.data` / `.bss` 哪个节；亲手验证为什么 16,000 字节的程序能装下 1 MiB 的全局数组；彻底理解为什么 ELF 要同时设计 **Section（节）** 与 **Segment（段）** 两套视角，看懂 Linux 加载器如何通过 `p_filesz` 和 `p_memsz` 把磁盘文件变成运行中的进程，并分清文件偏移、虚拟地址与 PIE 加载基址。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 35 分钟
>
> 📖 **前置要求**：熟悉 `gcc -c` 编译与链接的基本流程（参考 [模块 01：构建系统](../../01-build-systems/)）

---

## 一、先立全貌：这节课到底在学什么？

在模块 01 中，我们已经熟练掌握了怎么用 Makefile 和 CMake 把 `.c` 源码编成 `.o`、静态库 `.a`、动态库 `.so` 和可执行程序。

回顾一条最熟悉的编译运行链条：

```mermaid
flowchart LR
    A["main.c (C 源码)"] -->|"预处理/编译/汇编"| B["main.o (目标文件)"]
    B -->|"链接器 ld"| C["app (可执行文件)"]
    C -->|"Linux 加载运行"| D["内存中的进程"]

    style B fill:#fef3c7,stroke:#d97706,color:#78350f
    style C fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style D fill:#dcfce7,stroke:#16a34a,color:#14532d
```

以前我们把 `main.o` 和 `app` 当作黑盒；从这一节开始，我们要把这两个二进制文件切开，集中回答 **4 个最根本的问题**：

1. **`main.o` 和 `app` 里面到底装了什么？**
2. **代码、只读字符串、已初始化变量、未初始化数组分别存放在哪里？**
3. **为什么同样包含 1 MiB 数组，一个程序磁盘上只有 16 KB，改一个初值就暴涨到 1 MB？**
4. **Linux 操作系统拿到磁盘上的 `app` 后，怎么把它变成内存里能跑的进程？**

---

## 二、ELF 到底是什么？

**ELF（Executable and Linkable Format，可执行与可链接格式）** 是 Linux 下最标准的二进制文件组织规范。

你可以用嵌入式开发中非常熟悉的场景来类比它：假设让你自己设计一种固件文件格式交给 Bootloader 去加载，你很自然会先在文件开头定义一个“文件头结构体”：

```c
struct firmware_header {
    unsigned int magic;       /* 魔数：校验这是不是合法固件 */
    unsigned int code_offset; /* 机器指令从文件第几个字节开始 */
    unsigned int code_size;   /* 机器指令有多大 */
    unsigned int data_offset; /* 全局变量初始值从哪开始 */
    unsigned int data_size;   /* 全局变量初始值有多大 */
    unsigned int entry_addr;  /* 加载完成后 CPU 从哪个地址开始执行 */
};
```

这样 Bootloader 只要先读懂文件开头这个结构体，就知道代码在哪、数据在哪、加载到内存什么地址、从哪开始跳进去执行。

**ELF 干的就是一模一样的事**，只不过它把这套格式设计得更通用，覆盖了 Linux 下几乎所有编译产物：

| 文件类型 | 是否为 ELF 格式 | 典型用途 |
|---|---|---|
| `main.c` / `main.s` | 否 | 人类可读的 C 源码 / 汇编源码 |
| `main.o` | **是（`REL` 可重定位文件）** | 单个 `.c` 编出的半成品，留待链接器拼接 |
| `app` | **是（`EXEC` 或 `DYN`）** | 可直接运行的 Linux 程序 |
| `libfoo.so` | **是（`DYN` 共享目标文件）** | 动态链接库 |
| `driver.ko` | **是（`REL` 可重定位文件）** | Linux 内核驱动模块 |
| `vmlinux` | **是（`EXEC`）** | 未压缩的 Linux 内核本体 |

这也是为什么你学会了 `readelf` 一套命令后，既能剖析应用程序，也能直接拿去分析 `.o` 目标文件、`.so` 动态库，甚至你以后写的内核驱动 `.ko`！

---

## 三、先看整体骨架：一个 ELF 文件到底长什么样？

在看任何一条命令的输出之前，先在脑子里记住一个典型 ELF 可执行文件的宏观布局（实际各块顺序可调整，但逻辑由三大核心结构支撑）：

```mermaid
flowchart TD
    H["1. ELF Header (文件头 —— 固定在文件偏移 0，相当于总目录)"]
    P["2. Program Header Table (程序头表 —— 给 Linux 加载器看的目录)"]
    T[".text (机器指令)"]
    R[".rodata (只读常量与字符串)"]
    D[".data (非零初始化的全局/静态变量)"]
    O["其他节 (.symtab 符号表、.strtab 字符串表、调试信息等)"]
    S["3. Section Header Table (节头表 —— 给编译器、链接器与调试器看的目录)"]

    H --> P --> T --> R --> D --> O --> S

    style H fill:#fef3c7,stroke:#d97706,color:#78350f
    style P fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style T fill:#dcfce7,stroke:#16a34a,color:#14532d
    style R fill:#dcfce7,stroke:#16a34a,color:#14532d
    style D fill:#dcfce7,stroke:#16a34a,color:#14532d
```

先牢记这 **三个核心表**：

| 英文名 | 中文名 | 谁看它？ | 核心作用 |
|---|---|---|---|
| **ELF Header** | ELF 文件头 | 所有工具与内核 | 固定位于文件开头 64 字节（64 位 ELF），记录文件类型、CPU 架构、入口地址，以及下面两张表的位置 |
| **Section Header Table** | 节头表 | 编译器、链接器、`gdb`/`readelf` | 列出文件里有哪些 **Section（节）**，分别在文件什么偏移、有多大 |
| **Program Header Table** | 程序头表 | Linux 操作系统加载器 | 列出程序启动时要把哪几块 **Segment（段）** 映射到内存，以及每块的读/写/执行权限 |

> 为什么偏偏要搞“节头表”和“程序头表”两份目录？先留个悬念，第六节我们会把这件事彻底讲透。

### 3.1 掀开 ELF Header 的底牌：`Elf64_Ehdr`

在 Linux 头文件 `<elf.h>` 里，64 位 ELF 文件头就是一个普通的 C 结构体（这里保留最核心的成员）：

```c
typedef struct {
    unsigned char e_ident[16]; /* 魔数 7f 45 4c 46、64/32位、大小端等 */
    uint16_t      e_type;      /* 文件类型：REL(.o) / EXEC(可执行) / DYN(.so或PIE) */
    uint16_t      e_machine;   /* 目标 CPU 架构：x86-64 / AArch64 等 */
    uint64_t      e_entry;     /* 程序入口虚拟地址（.o 没有入口，为 0x0） */
    uint64_t      e_phoff;     /* 程序头表在文件中的起始偏移 */
    uint64_t      e_shoff;     /* 节头表在文件中的起始偏移 */
    uint16_t      e_phnum;     /* 程序头表有多少项（.o 通常为 0） */
    uint16_t      e_shnum;     /* 节头表有多少项 */
} Elf64_Ehdr;
```

所以执行 **`readelf -h zero`** 没有任何黑魔法——它就是把磁盘开头这 64 字节读进 `Elf64_Ehdr` 结构体，逐个成员打印出来：

```text
  Magic:   7f 45 4c 46 02 01 01 00 00 00 00 00 00 00 00 00
  Class:                             ELF64
  Data:                              2's complement, little endian
  Type:                              EXEC (Executable file)
  Machine:                           Advanced Micro Devices X86-64
  Entry point address:               0x401050
  Start of program headers:          64 (bytes into file)
  Start of section headers:          14016 (bytes into file)
  Number of program headers:         13
  Number of section headers:         31
```

其中前 4 个字节 `7f 45 4c 46` 的 ASCII 分别是 `0x7f`、`'E'`、`'L'`、`'F'`。Linux 内核执行一个文件时，第一眼就是核对这 4 个魔数字节来确认它是 ELF 文件。

对比一下尚未链接的 `zero.o`（执行 `readelf -h zero.o`）：
- `Type` 是 **`REL (Relocatable file)`**；
- `Entry point address` 是 **`0x0`**；
- **`Number of program headers` 是 `0`**（没有程序头表！），只有 `14` 个节头表项。

---

## 四、C 代码和变量到底存放在哪里？—— 认识 Section（节）

现在来看本实验的源码 [`capture.c`](capture.c)（略去 `printf` 打印细节，只看核心定义）：

```c
#define CAPACITY (1024 * 1024)         /* 1 MiB */

const char channel[] = "sensor-A";     /* ① 只读全局数组 */
int period_ms = 20;                    /* ② 非零初始化的全局变量 */

#ifdef MARK_FIRST
unsigned char samples[CAPACITY] = {1}; /* ③-B 首元素初始化为 1 */
#else
unsigned char samples[CAPACITY];       /* ③-A 未显式初始化（默认全 0） */
#endif

int main(void) { ... }                 /* ④ 函数代码 */
```

编译器把这份 C 代码翻译成机器码和数据时，不会把所有东西混成一锅粥，而是按用途分门别类放进不同的 **Section（节）**。

先记住最核心的 **4 个节**：

| 节名称 | 存放内容 | 本实验源码对应物 |
|---|---|---|
| **`.text`** | CPU 可执行的机器指令 | `main()` 函数 |
| **`.rodata`** | 只读数据（Read-Only Data）：常量、字符串字面量 | `const char channel[] = "sensor-A"` 以及 `printf` 格式串 |
| **`.data`** | 已初始化为 **非零值** 的全局变量与 `static` 局部变量 | `int period_ms = 20;` |
| **`.bss`** | **未初始化或初始化为 0** 的全局变量与 `static` 局部变量 | `unsigned char samples[CAPACITY];` |

```mermaid
flowchart LR
    subgraph C["capture.c 源代码"]
        F1["main() 函数指令"]
        F2["const char channel[] = sensor-A"]
        F3["int period_ms = 20"]
        F4["unsigned char samples[1 MiB]"]
    end
    subgraph ELF["ELF 目标文件 zero.o"]
        S1[".text (机器指令)"]
        S2[".rodata (只读字符串)"]
        S3[".data (存有 4 字节整数 20)"]
        S4[".bss (只记大小 1 MiB, 不占磁盘)"]
    end

    F1 --> S1
    F2 --> S2
    F3 --> S3
    F4 --> S4

    style S1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S2 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style S3 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style S4 fill:#fef3c7,stroke:#d97706,color:#78350f
```

### 4.1 节头表（Section Header Table）长什么样？

文件里塞了几十个节，链接器怎么知道 `.text` 从第几个字节开始、`.data` 有多大？靠的就是节头表——本质上也是一个结构体数组 `Elf64_Shdr sections[e_shnum]`：

```c
typedef struct {
    uint32_t sh_name;   /* 节名索引（指向字符串表，如 ".text"） */
    uint32_t sh_type;   /* 节类型：关键看 PROGBITS 还是 NOBITS！ */
    uint64_t sh_flags;  /* 属性标志：A(加载进内存) / W(可写) / X(可执行) */
    uint64_t sh_addr;   /* 运行时虚拟地址（.o 中尚未链接，全为 0） */
    uint64_t sh_offset; /* 在 ELF 文件中的字节偏移 */
    uint64_t sh_size;   /* 该节占用的字节大小 */
} Elf64_Shdr;
```

用 **`readelf -SW zero.o`**（`-S` 看节头表，`-W` 宽行输出不折行）查看核心 4 行实测输出：

```text
  [Nr] Name      Type      Address          Off    Size   ES Flg Lk Inf Al
  [ 1] .text     PROGBITS  0000000000000000 000040 0000f1 00  AX  0   0  1
  [ 3] .data     PROGBITS  0000000000000000 000134 000004 00  WA  0   0  4
  [ 4] .bss      NOBITS    0000000000000000 000140 100000 00  WA  0   0 32
  [ 5] .rodata   PROGBITS  0000000000000000 000140 00009e 00   A  0   0  8
```

盯住 **`Type`** 列与 **`Off`** 列，你立刻就会发现一个震撼的细节：
- `.text`、`.data`、`.rodata` 的类型都是 **`PROGBITS`** —— 意思是 **磁盘文件里真真切切存着这些字节**；
- `.bss` 的类型却是 **`NOBITS`**（No Bits，没有实际数据位）！注意看第 4 行 `.bss` 的 `Off = 0x000140`、`Size = 0x100000`（正好 1 MiB），而紧接着第 5 行 `.rodata` 的 `Off` **依然是 `0x000140`**！
- **`.bss` 在磁盘文件里一丁点空间都没占**，它只在节头表里写了一张“欠条”：“程序跑起来的时候，请给我留出 `0x100000`（1 MiB）全零内存！”

---

## 五、核心实验现象：为什么 16,000 字节的程序能装下 1 MiB 的数组？

[`Makefile`](Makefile) 用同一份 `capture.c` 编出了两个固定地址的可执行程序：
- **`zero`**：不定义 `MARK_FIRST`，数组是 `unsigned char samples[CAPACITY];`（C 语言规定全局数组默认全 0）；
- **`marked`**：编译时加上 `-DMARK_FIRST`，数组变成 `unsigned char samples[CAPACITY] = {1};`（首字节是 `1`，后面 1,048,575 个字节仍是 `0`）。

看看两者在编译链接后实测的体积差异：

```mermaid
flowchart TD
    ARR["1 MiB 全局数组 samples"] --> Q{"全部元素初始值都为 0 吗?"}
    Q -->|"是 (zero)"| BSS["放入 .bss (NOBITS)"]
    Q -->|"否, 首字节为 1 (marked)"| DATA["整个数组放入 .data (PROGBITS)"]
    BSS --> F1["磁盘不存这 1 MiB 零字节 -> zero 仅 16,000 字节"]
    DATA --> F2["把 1 和后面 1,048,575 个 0 全写进磁盘 -> marked 暴涨至 1,064,616 字节"]

    style F1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style F2 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

容器内实测对比表（`wc -c` 看真实磁盘字节数，`readelf -SW` 看节归属）：

| 对比项目 | `zero`（默认全 0） | `marked`（`= {1}`） | 说明 |
|---|---|---|---|
| 目标文件 `.o` 磁盘大小 | `2,360 B` | `1,050,968 B` | 早在编译成 `.o` 时体积就已经拉开 1 MiB 差距 |
| 可执行程序磁盘大小 | **`16,000 B`** | **`1,064,616 B`** | 相差 `1,048,616 B`（1 MiB + 40 字节布局对齐差异） |
| `samples` 所在节 | `.bss`（`Size = 0x100020`） | `.data`（`Size = 0x100040`） | 只要数组有一个元素非零，GCC 就把整块数组放进 `.data` |
| 运行时可用内存 | 1 MiB（可正常读写首尾字节） | 1 MiB（可正常读写首尾字节） | 运行起来后两者占用的 RAM 完全一样 |

### 嵌入式开发马上能用上的实战技巧

在嵌入式板子（Flash 容量紧张、RAM 相对宽松）上，如果你定义了一个 1 MiB 的全局大缓冲区，但只想让第一个字节为 `1`：
- ❌ `unsigned char samples[1024 * 1024] = {1};` → 固件白白膨胀 **1 MiB Flash**！
- ✅ 先让它进 `.bss`（`unsigned char samples[1024 * 1024];`），然后在 `main()` 初始化阶段写一句 `samples[0] = 1;` → 固件体积依然只有 **16 KB**，省下整整 1 MiB Flash！

---

## 六、最关键的问题：既然有了 Section，为什么还要有 Segment？

到这里你可能已经产生了一个核心疑问：**既然节头表把 `.text`、`.rodata`、`.data`、`.bss` 分得这么清楚了，为什么 ELF 还要多此一举再搞一套 Program Header Table 和 Segment（段）？**

答案在于 **“使用者的关注点完全不同”**：

### 6.1 链接器看的是 Section（按内容精细分类）

回想你用 Makefile 编译多文件工程：

```bash
gcc -c main.c -o main.o
gcc -c uart.c -o uart.o
gcc -c gpio.c -o gpio.o
gcc main.o uart.o gpio.o -o app
```

链接器 `ld` 需要把三个 `.o` 里同类的细碎内容合并到一起（把所有 `.text` 拼一块、所有 `.data` 拼一块、所有 `.bss` 拼一块，同时还要读取 `.symtab` 和重定位表修正函数调用地址）。所以链接阶段必须按 **Section（节）** 精细管理。

### 6.2 操作系统加载器看的是 Segment（按内存读写执行权限打包）

等 `app` 链接完成后，Linux 内核要启动它时，**根本不关心里面叫 `.init`、`.text` 还是 `.fini`**，更不需要把 `.symtab`（符号表）或 `.debug_info`（调试信息）搬进内存浪费 RAM！

操作系统只关心按 CPU 内存页权限（**只读 `R`**、**可读可执行 `RX`**、**可读可写 `RW`**）成批映射进虚拟内存。如果让内核把几十个小 Section 逐个按 4 KiB 内存页对齐去映射，既慢又极度浪费内存页！

于是链接器在生成最终可执行程序时，顺手把 **权限相同的相邻 Section 打包成少数几个 Segment（段）**，记在程序头表里专门给 Linux 加载器看：

```mermaid
flowchart LR
    subgraph SEC["Section 节 (编译与链接视角: 31 个细碎节)"]
        S0["ELF 头 / 动态链接元数据"]
        S1[".init / .plt / .text / .fini"]
        S2[".rodata / .eh_frame"]
        S3[".dynamic / .got / .data / .bss"]
        S4[".symtab / .strtab / .debug_*"]
    end
    subgraph SEG["Segment 段 (OS 内存加载视角: 4 个 LOAD 段)"]
        L1["LOAD 1: 只读 R"]
        L2["LOAD 2: 可读可执行 R E"]
        L3["LOAD 3: 只读 R"]
        L4["LOAD 4: 可读可写 RW"]
        NO["不加载进进程内存 (仅留在磁盘供调试)"]
    end

    S0 --> L1
    S1 --> L2
    S2 --> L3
    S3 --> L4
    S4 -.-> NO

    style L1 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style L2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style L3 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style L4 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style NO fill:#fef3c7,stroke:#d97706,color:#78350f
```

把多文件链接再到 Linux 加载的全链路串成一张图，两套视角的分工瞬间清晰：

```mermaid
flowchart TD
    O1["main.o (.text .data .bss)"] --> LD["链接器 ld (按 Section 合并同类节、修补符号)"]
    O2["uart.o (.text .data .bss)"] --> LD
    O3["gpio.o (.text .data .bss)"] --> LD
    LD --> APP["生成可执行程序 app (既保留节头表, 又新生成程序头表)"]
    APP --> OS["Linux ELF 加载器 (只读程序头表, 按 R / RX / RW 映射 Segment)"]
    OS --> PROC["运行中的进程"]

    style LD fill:#fef3c7,stroke:#d97706,color:#78350f
    style APP fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style PROC fill:#dcfce7,stroke:#16a34a,color:#14532d
```

一张表彻底分清 **Section** 与 **Segment**：

| 对比维度 | Section（节） | Segment（段） |
|---|---|---|
| 主要服务对象 | 编译器、链接器、`gdb`、`objdump` | Linux 内核 ELF 加载器 |
| 划分依据 | 按 **内容用途**（指令、常量、初值、符号、调试信息） | 按 **运行时内存权限**（`R`、`R E`、`RW`） |
| 目录表名称 | 节头表（Section Header Table） | 程序头表（Program Header Table） |
| 查看命令 | `readelf -SW <文件>` | `readelf -lW <文件>` |
| `.o` 目标文件里有没有？ | **有**（供链接器使用） | **没有**（`.o` 不能直接运行，无需加载） |
| 包含关系 | 多个权限相同的 Section 合并成一个 Segment | 一个 `PT_LOAD` Segment 包含一个或多个 Section |

---

## 七、Linux 怎么把 ELF 加载进内存？—— 彻底看穿 `p_filesz` 与 `p_memsz`

现在执行 **`readelf -lW zero`**（`-l` 查看程序头表），挑出最核心的 4 条 `LOAD` 加载段（本容器实测值）：

| 段序号 | Type | Offset（文件偏移） | VirtAddr（虚拟地址） | FileSiz（文件占用） | MemSiz（内存占用） | Flg（权限） | 包含的核心节 |
|---|---|---|---|---|---|---|---|
| `LOAD 1` | `LOAD` | `0x000000` | `0x400000` | `0x000500` | `0x000500` | `R` | ELF 头、动态符号元数据 |
| `LOAD 2` | `LOAD` | `0x001000` | `0x401000` | `0x000235` | `0x000235` | `R E` | `.init` `.plt` `.text` `.fini` |
| `LOAD 3` | `LOAD` | `0x002000` | `0x402000` | `0x000184` | `0x000184` | `R` | `.rodata` `.eh_frame` |
| **`LOAD 4`** | **`LOAD`** | **`0x002e10`** | **`0x403e10`** | **`0x000224`** | **`0x100250`** | **`RW`** | `.dynamic` `.got` **`.data` `.bss`** |

每一行在 `<elf.h>` 里都对应一个 `Elf64_Phdr` 结构体：

```c
typedef struct {
    uint32_t p_type;   /* 段类型：PT_LOAD 表示需要加载进内存 */
    uint32_t p_flags;  /* 内存页权限：PF_R(读) / PF_W(写) / PF_X(执行) */
    uint64_t p_offset; /* 该段数据在 ELF 文件中的起始偏移 */
    uint64_t p_vaddr;  /* 映射到进程虚拟地址空间的起始地址 */
    uint64_t p_paddr;  /* 物理地址（Linux 常规进程忽略） */
    uint64_t p_filesz; /* 有多少字节直接从磁盘文件读入 */
    uint64_t p_memsz;  /* 运行时在虚拟内存中总共占多大空间 */
    uint64_t p_align;  /* 对齐要求（通常为 0x1000 = 4 KiB 页对齐） */
} Elf64_Phdr;
```

盯住 **`LOAD 4` 的 `p_filesz` 和 `p_memsz`**：
- 文件里只存了 **`0x000224`（548 字节）**；
- 内存里却要划出 **`0x100250`（1,049,168 字节，约 1 MiB）**！

### 7.1 用 15 行“伪加载器 C 代码”看穿内核是怎么干活的

暂时忽略 Linux 内核底层的文件映射（`mmap`）、匿名零页和按需分页细节，用下面这段教学版 C 伪代码模拟加载器的核心语义：

```c
for (int i = 0; i < ehdr.e_phnum; i++) {
    Elf64_Phdr *ph = &phdr[i];
    if (ph->p_type != PT_LOAD)
        continue;

    /* 1. 按 p_memsz 为该段预留虚拟地址空间 */
    reserve_memory(ph->p_vaddr, ph->p_memsz);

    /* 2. 把磁盘文件里真实存在的那 p_filesz 字节拷贝/映射进来 */
    memcpy((void *)ph->p_vaddr, file_base + ph->p_offset, ph->p_filesz);

    /* 3. 只要 p_memsz > p_filesz，把多出来的尾巴全部清零！ */
    if (ph->p_memsz > ph->p_filesz) {
        memset((void *)(ph->p_vaddr + ph->p_filesz), 0, ph->p_memsz - ph->p_filesz);
    }

    /* 4. 给整块内存页设上 R / RX / RW 硬件保护权限 */
    set_permission(ph->p_vaddr, ph->p_memsz, ph->p_flags);
}
```

（真正的 Linux 内核通过 `mmap` 映射文件页 + 匿名零页按需缺页分配来完成相同语义，不会在启动瞬间真的 `memset` 1 MiB 物理内存。）

看完这 15 行代码，一切豁然开朗：
- **Linux 加载器根本不需要知道 `.bss` 这个节名！**
- 只要看到 `p_memsz > p_filesz`，多出来的那段空间就自动变成全零内存——这就是 16,000 字节的 `zero` 启动后能凭空变出 1 MiB 全零数组 `samples` 的全部真相！
- 再回头看 `marked` 的 `LOAD 4`：`FileSiz = 0x100250`、`MemSiz = 0x100258` —— 因为数组进了 `.data`，这 1 MiB 被老老实实塞进了 `p_filesz`，磁盘文件也就跟着暴涨了 1 MiB。

---

## 八、分清两套坐标系：文件偏移 `Offset` vs 虚拟地址 `VirtAddr`

看 `readelf` 输出时，新手最容易把 **`Off`（文件偏移）** 和 **`Address / VirtAddr`（虚拟地址）** 混为一谈。它们其实是两套完全不同的坐标系：

| 坐标系 | 含义 | 谁在使用？ |
|---|---|---|
| **文件偏移（Offset）** | 距离 ELF 文件第 0 个字节有多少字节 | 磁盘、`readelf`、`hexdump`、加载器读文件 |
| **虚拟地址（VirtAddr）** | 进程跑起来以后，CPU 指令和 C 指针看到的内存地址 | CPU、`printf("%p", ...)`、`gdb` |

用我们代码里的 `int period_ms = 20;` 实测对照一下：
1. 运行 `./zero`，程序打印 `period_ms = 0x404030`（这是进程里的 **虚拟地址**）；
2. `period_ms` 落在 `LOAD 4`（`RW` 段）内：该段在磁盘上从 `Offset = 0x2e10` 开始，映射到虚拟内存 `VirtAddr = 0x403e10`；
3. 因为整段文件数据是原样平行映射过去的，段内相对距离不变，所以能直接算出 `period_ms` 的初始值 `20` 躺在磁盘文件的哪个字节：

```text
文件偏移 = 段文件偏移 + (变量虚拟地址 - 段虚拟起始地址)
         = 0x2e10 + (0x404030 - 0x403e10)
         = 0x2e10 + 0x220
         = 0x3030
```

```mermaid
flowchart LR
    subgraph DISK["ELF 文件坐标系 (Offset)"]
        D1["文件偏移 0x2e10 (RW 段起点)"] -->|"相距 +0x220"| D2["文件偏移 0x3030 (存着 14 00 00 00 = 20)"]
    end
    subgraph VMEM["进程虚拟内存坐标系 (VirtAddr)"]
        V1["虚拟地址 0x403e10 (RW 段起点)"] -->|"相距 +0x220"| V2["虚拟地址 0x404030 (period_ms)"]
    end

    D1 -.->|"加载映射"| V1
    D2 -.->|"加载映射"| V2

    style D2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style V2 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

执行 **`readelf -x .data zero`** 查看 `.data` 十六进制内容，亲眼抓到小端序存储的 `20`（`0x14`）：

```text
Hex dump of section '.data':
  0x00404020 00000000 00000000 00000000 00000000 ................
  0x00404030 14000000                            ....
```

而对于 `.bss` 里的 `samples`（虚拟地址 `0x404060`）：它位于 `p_filesz` 结束位置（`0x403e10 + 0x224 = 0x404034`）之后，磁盘文件里根本没有这 1 MiB 字节，所以它**有虚拟地址、没有对应的文件数据**。

### 选读进阶核对：为什么 `MemSiz - FileSiz` 比 1 MiB 多了 44 字节？

如果你对每个字节的去向有强迫症，可以把 `LOAD 4` 的差值精确算一遍（初学可先跳过）：
- `MemSiz - FileSiz = 0x100250 - 0x000224 = 0x10002c = 1,048,620 B`，比 1 MiB（`1,048,576 B`）刚好多了 **44 字节**；
- 这 44 字节全都被内核一并清零，拆开看一分不差：

```mermaid
flowchart TD
    A["0x403e10: RW 段起点"] -->|"548 B 来自磁盘文件 (含 .data 的 period_ms)"| B["0x404034: 文件数据结束 (FileSiz 终点)"]
    B -->|"12 B 对齐空隙 (补零)"| C["0x404040: .bss 节起点 (32 字节对齐)"]
    C -->|"32 B 内部辅助变量空间 (补零)"| D["0x404060: samples[0] 数组起点"]
    D -->|"1,048,576 B (1 MiB) samples 数组 (补零)"| E["0x504060: RW 段终点 (MemSiz 终点)"]

    style B fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C fill:#fef3c7,stroke:#d97706,color:#78350f
    style D fill:#dcfce7,stroke:#16a34a,color:#14532d
    style E fill:#dcfce7,stroke:#16a34a,color:#14532d
```

`12 + 32 + 1,048,576 = 1,048,620` 字节，严丝合缝！

---

## 九、顺带认识 PIE：为什么现代 Linux 程序每次运行地址都会变？

细心的你一定注意到了 [`Makefile`](Makefile) 里还编了第三个程序 **`movable`**：
- `zero` 链接时用了 **`-no-pie`**：生成传统固定地址可执行程序（`readelf -h` 显示 `Type: EXEC`）；每次运行，`channel`、`period_ms`、`samples` 的地址纹丝不动（永远是 `0x402008`、`0x404030`、`0x404060`），所以前面我们才能直接拿它核对地址。
- `movable` 复用同一份 `zero.o`，链接时用了 **`-pie`（Position-Independent Executable，位置无关可执行文件）**：Ubuntu 等现代 Linux 发行版的 GCC **默认就开启 PIE**（`readelf -h` 显示 `Type: DYN`）。配合操作系统的 **ASLR（地址空间布局随机化）** 安全机制，每次运行，内核都会把整个程序整体搬到一个随机的新基址，防止攻击者猜中固定内存地址：

```mermaid
flowchart TD
    PIE["同一个 PIE 程序 movable"] --> R1["第 1 次运行: 装入随机基址 A"]
    PIE --> R2["第 2 次运行: 装入随机基址 B"]
    R1 --> A1["channel = 0x62b6c6914008 / period_ms = 0x62b6c6916010 / samples = 0x62b6c6916040"]
    R2 --> A2["channel = 0x5880b38c8008 / period_ms = 0x5880b38ca010 / samples = 0x5880b38ca040"]

    style R1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style R2 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

拿两次实测地址相减看看：
- 第 1 次：`samples - period_ms = 0x62b6c6916040 - 0x62b6c6916010 = 0x30`
- 第 2 次：`samples - period_ms = 0x5880b38ca040 - 0x5880b38ca010 = 0x30`

**虽然整体基址每次都在变，但程序内部各变量之间的相对距离始终不变！**（关于位置无关代码在汇编层面如何实现，我们会在实验 03 深入 `-fPIC` 与 GOT/PLT 时彻底剖开。）

---

## 十、全篇串联、动手验证与核心总结

### 10.1 一张总图把整节课串进脑子里

```mermaid
flowchart TD
    SRC["C 源码 (capture.c)"] -->|"gcc -c"| OBJ["ELF 目标文件 (.o): 只有 Section 节头表"]
    OBJ --> SEC["Section 节 (.text / .rodata / .data / .bss)"]
    SEC -->|"链接器 ld 合并同类节"| EXE["ELF 可执行文件 (zero): 文件头 + 节头表 + 程序头表"]
    EXE -->|"Linux 加载器只读程序头表"| SEG["按权限映射 Segment (R / RX / RW) 并按 p_memsz > p_filesz 补零"]
    SEG --> PROC["内存中的运行进程"]

    style OBJ fill:#fef3c7,stroke:#d97706,color:#78350f
    style EXE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style PROC fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 10.2 在容器里按顺序亲手跑一遍

```bash
cd labs/02-elf-and-linking/01-elf-anatomy

# 1. 编译生成 zero.o / marked.o / zero / marked / movable
make

# 2. 对比文件类型、真实磁盘大小 (wc -c) 与节体积统计 (size)
file zero.o zero marked movable
wc -c zero.o marked.o zero marked movable
size zero.o marked.o zero marked movable

# 3. 对比 ELF 文件头（观察 .o 没有程序头表、zero 为 EXEC、movable 为 DYN）
readelf -h zero.o | grep -E 'Type|Entry|program headers|section headers'
readelf -h zero   | grep -E 'Magic|Type|Machine|Entry|program headers|section headers'
readelf -h movable | grep -E 'Type|Entry'

# 4. 查看 Section 节头表，对比 zero 与 marked 的 .data / .bss 大小
readelf -SW zero   | grep -E 'Name|\.text|\.rodata|\.data|\.bss'
readelf -SW marked | grep -E 'Name|\.text|\.rodata|\.data|\.bss'

# 5. 查看 Program Header 程序头表与 Section-to-Segment 映射关系
readelf -lW zero
readelf -lW marked | grep -E 'Type|LOAD'

# 6. 亲眼从 .rodata 与 .data 中读出 "sensor-A" 和小端序整数 20 (0x14)
readelf -p .rodata zero
readelf -x .data zero

# 7. 运行程序，并连续跑两次 movable 观察 PIE 随机基址
./zero
./marked
./movable | grep addr:
./movable | grep addr:

# 8. 验证完毕后清理产物
make clean
```

### 10.3 本节必会命令速查（按重要程度分层）

| 命令 | 作用 | 重要程度 |
|---|---|---|
| `file <文件>` | 一眼看清是不是 ELF、32/64 位、CPU 架构、REL/EXEC/PIE | ★★★★★ |
| `readelf -h <文件>` | 查看 ELF Header（魔数、类型、入口地址、两张表的位置和项数） | ★★★★★ |
| `readelf -SW <文件>` | 查看 Section Header Table（各节的类型 `PROGBITS`/`NOBITS`、偏移与大小） | ★★★★★ |
| `readelf -lW <文件>` | 查看 Program Header Table（`LOAD` 段权限、`FileSiz` vs `MemSiz` 与节段映射） | ★★★★★ |
| `size <文件>` | 快速查看 `.text` / `.data` / `.bss` 的汇总字节数 | ★★★★★ |
| `wc -c <文件>` | 查看文件真实占用的磁盘字节数 | ★★★★☆ |
| `readelf -p .rodata <文件>` | 以字符串形式打印 `.rodata` 只读数据节的内容 | ★★★☆☆ |
| `readelf -x .data <文件>` | 以十六进制导出 `.data` 节的原始字节 | ★★★☆☆ |

> **容易搞混的点**：`size zero` 看到的 `dec = 1050567` 包含了运行时才占内存的 `.bss`（1 MiB），且不含 ELF 文件头等元数据；而 `wc -c zero` 看到的 `16000` 才是文件在磁盘上真正占用的字节数。

### 10.4 本节最值得带走的 5 条核心结论

1. **ELF 是 Linux 通用的二进制封装格式**：`.o`、可执行程序、`.so`、驱动 `.ko` 与 `vmlinux` 全都是 ELF，一套 `readelf` 通吃。
2. **Section（节）服务于编译和链接**：按内容用途细分（`.text`、`.rodata`、`.data`、`.bss`、`.symtab` 等）。
3. **Segment（段）服务于操作系统加载**：把权限相同的相邻节打包成 `R` / `R E` / `RW` 几个大块，调试与符号节不加载进内存。
4. **`.bss`（`NOBITS`）省磁盘不省运行内存**：全零初始化的大全局数组在磁盘里只记一张大小欠条，但只要有一个元素非零就会整体挪进 `.data` 写满磁盘。
5. **加载器靠 `p_memsz > p_filesz` 自动清零**：内核无需认识 `.bss` 节名，把多出来的虚拟内存空间补零即可。

### 动手试试看

1. 把 `capture.c` 里 `MARK_FIRST` 分支改成：保持 `unsigned char samples[CAPACITY];`（进 `.bss`），改为在 `main()` 第一行写 `samples[0] = 1;`。重新 `make` 后用 `wc -c marked` 与 `./marked` 对比，验证它既保持了 `16,000` 字节的小身材，又让首元素变成了 `1`（测完还原）。
2. 在 `capture.c` 里新增一个 `static int counter = 0;` 和一个 `static int seed = 7;` 放在 `main()` 内部，重新编译后用 `nm -n zero` 观察两个函数内 `static` 局部变量分别落在哪个节（`b` = `.bss`，`d` = `.data`）。
3. 尝试直接执行 `./zero.o`（给它加上 `+x` 权限再跑），观察系统报什么错，回想为什么没有 Program Header Table 的 `REL` 文件无法运行。

---

## 下一步

现在你已经看清了单个 ELF 文件内部的节、段与加载布局。下一节进入 **实验 02（符号表、重定位与静态链接排障）**，切开多个 `.o` 拼接的过程，用 `nm`、`readelf -s/-r`、`objdump -dr` 看懂链接器怎么把分散在各个文件里的函数和变量连成一体，以及怎么秒杀 `undefined reference` 与 `multiple definition`。
