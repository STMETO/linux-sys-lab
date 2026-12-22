# 实验 02：符号表、重定位与静态链接排障

> 🎯 **目标**：承接实验 01 的单文件 ELF 解剖，彻底打开链接器 `ld` 把多个 `.o` 拼成一个可执行程序的黑盒——理解 **符号表（`.symtab`）** 与 **重定位表（`.rela.text`）** 的结构，亲眼见证 `main.o` 机器码里的 `e8 00 00 00 00` 占位符如何被 `ld` 修补成真实跳转偏移；掌握 `static` 隐藏、强/弱符号（`weak`）覆盖规则与 C/C++ 混编 Name Mangling，独立排查 `undefined reference` 和 `multiple definition` 报错。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 35 分钟
>
> 📖 **前置要求**：[实验 01：ELF 文件解剖 —— 从文件结构到内存加载](../01-elf-anatomy/)

---

## 一、承接实验 01：多个 `.o` 到底是怎么被拼成 `app` 的？

在实验 01 里，我们只编译了一个 `capture.c`，并发现刚编出来的 `.o` 目标文件有三个鲜明特征：

- 文件类型是 `REL`（可重定位文件），所有节的虚拟地址全都是 **`0x0`**；
- 没有 Program Header Table，不能直接运行；
- 节头表里除了 `.text`、`.rodata`、`.data`、`.bss`，还有两个当时还没展开的节：**`.symtab`（符号表）** 和 **`.rela.text`（重定位表）**。

现在把问题推进一步：真实项目不会只有一个 `.c` 文件。假设我们把程序拆成 [`main.c`](main.c) 和 [`calc.c`](calc.c)：

```c
/* main.c：调用了外部函数 compute()、board_name()，读取外部变量 global_factor */
int main(void) {
    int ans = compute(7);
    printf("board=%s factor=%d compute(7)=%d\n", board_name(), global_factor, ans);
    return 0;
}
```

当我们执行 **`gcc -c main.c -o main.o`** 时，编译器 **根本没有读过 `calc.c`**！

这就抛出了本实验要解决的核心问题：

1. **编译 `main.c` 时连 `compute` 在哪都不知道，生成的机器指令里“调用 `compute` 的目标地址”该填什么？**
2. **链接器 `ld` 同时拿到 `main.o` 和 `calc.o` 时，怎么知道 `main.o` 缺什么、`calc.o` 能提供什么？**
3. **日常开发最常见的三个链接报错——`undefined reference`、`multiple definition`、C/C++ 混编找不到函数——在 ELF 底层到底发生了什么？**

先用一张总览图建立完整模型——链接器 `ld` 干的其实就是 **两件核心大事**：

```mermaid
flowchart TD
    O1["main.o (.text + .symtab 欠条 + .rela.text 填空清单)"] --> P1["第 1 步: 合并同类节 + 符号解析 (核对所有欠条与存货, 给每个函数和变量定最终虚拟地址)"]
    O2["calc.o (.text + .data + .symtab 存货)"] --> P1
    P1 --> P2["第 2 步: 重定位修补 (按 .rela.text 把机器码里的 00 00 00 00 占位符改成真实地址偏移)"]
    P2 --> APP["最终可执行程序 app (所有地址就位, 生成程序头表)"]

    style P1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style P2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

接下来我们就顺着这两步，把符号表和重定位表彻底拆开看个明白。

---

## 二、什么是符号（Symbol）与符号表（`.symtab`）？

用一句大白话讲：**在 ELF 的眼里，每一个函数名、全局变量名、`static` 静态变量名，都是一个“符号（Symbol）”。**（注意：普通函数内的局部变量存在栈或寄存器里，不参与跨文件链接，因此不会放进符号表。）

每个 `.o` 文件里都有一张 **符号表（`.symtab` 节）**，本质上就是一个 C 结构体数组 `Elf64_Sym symtab[]` —— 相当于这个 `.o` 文件随身携带的 **“对外通讯录 + 欠条清单”**：

```c
typedef struct {
    uint32_t      st_name;  /* 符号名在 .strtab 字符串表中的偏移（如 "compute"） */
    unsigned char st_info;  /* 高 4 位是绑定属性 Bind(LOCAL/GLOBAL/WEAK)，低 4 位是类型 Type(FUNC/OBJECT) */
    unsigned char st_other; /* 可见性 Visibility（默认 DEFAULT，实验 05 会细讲 HIDDEN） */
    uint16_t      st_shndx; /* 定义在哪个节？1=.text, 3=.data, UND=本文件未定义（欠条！） */
    uint64_t      st_value; /* 符号地址（在 .o 中是节内偏移；链接成 app 后是最终虚拟地址） */
    uint64_t      st_size;  /* 符号占用的字节数（函数字节长度或变量字节大小） */
} Elf64_Sym;
```

平时查符号表最常用的两个工具是 **`nm`**（精简速览）和 **`readelf -sW`**（完整原始结构体）。

### 30 秒记住 `nm` 的单字母含义

`nm` 会用一个字母概括每个符号的归属与可见范围，规律极其好记 —— **大写 = `GLOBAL`（对外公开，别的文件能看到），小写 = `LOCAL`（本文件私有，对外隐藏）**：

| 字母                    | 含义（对应哪个节与绑定属性）                                                      | 本实验实例                              |
| ----------------------- | --------------------------------------------------------------------------------- | --------------------------------------- |
| **`T` / `t`** | 代码节 `.text` 中的函数（`T` = 全局公开，`t` = `static` 私有）            | `T compute` / `t internal_add`      |
| **`D` / `d`** | 已初始化数据节 `.data` 中的变量（`D` = 全局，`d` = `static`）             | `D global_factor` / `d secret_bias` |
| **`B` / `b`** | 零初始化数据节 `.bss` 中的变量（`B` = 全局，`b` = `static`）              | 实验 01 的 `B samples`                |
| **`R` / `r`** | 只读数据节 `.rodata` 中的常量                                                   | 实验 01 的 `R channel`                |
| **`U`**         | **Undefined（未定义）**：本文件引用了它，但定义在别的 `.o` 或库里（欠条） | `main.o` 里的 `U compute`           |
| **`W`**         | **Weak（弱符号）**：默认实现，如果其他 `.o` 提供了同名强符号就会让位      | `calc.o` 里的 `W board_name`        |

---

## 三、实战对照：`main.o` 的“欠条”如何与 `calc.o` 的“存货”配对？

先看 [`calc.c`](calc.c) 里刻意安排的 5 个代表性符号：

```c
static int secret_bias = 5;                             /* LOCAL  .data  -> d */
static int internal_add(int a, int b) { return a + b; } /* LOCAL  .text  -> t */
int global_factor = 10;                                 /* GLOBAL .data  -> D */
int compute(int x) { ... }                              /* GLOBAL .text  -> T */
__attribute__((weak)) const char *board_name(void) {    /* WEAK   .text  -> W */
    return "generic-board";
}
```

在容器里编译出 `main.o` 和 `calc.o` 后，用 `nm -n` 查看两份符号表：

```text
--- nm -n main.o ---
                 U board_name
                 U compute
                 U global_factor
                 U printf
0000000000000000 T main

--- nm -n calc.o ---
0000000000000000 t internal_add
0000000000000000 d secret_bias
0000000000000004 D global_factor
0000000000000018 T compute
0000000000000042 W board_name
```

再对照 **`readelf -sW calc.o`** 看完整结构体字段（注意 `Ndx` 列对应节号：`1 = .text`，`3 = .data`）：

```text
   Num:    Value          Size Type    Bind   Vis      Ndx Name
     4: 0000000000000000     4 OBJECT  LOCAL  DEFAULT    3 secret_bias
     5: 0000000000000000    24 FUNC    LOCAL  DEFAULT    1 internal_add
     7: 0000000000000004     4 OBJECT  GLOBAL DEFAULT    3 global_factor
     8: 0000000000000018    42 FUNC    GLOBAL DEFAULT    1 compute
     9: 0000000000000042    17 FUNC    WEAK   DEFAULT    1 board_name
```

链接器 `ld` 执行第 1 步（符号解析）时，就是拿着两张表逐项核对配对：

```mermaid
flowchart LR
    subgraph M["main.o 符号表 (欠条清单)"]
        M1["U compute"]
        M2["U global_factor"]
        M3["U board_name"]
        M4["U printf"]
    end
    subgraph C["calc.o 符号表 (对外存货)"]
        C1["T compute (GLOBAL)"]
        C2["D global_factor (GLOBAL)"]
        C3["W board_name (WEAK)"]
        C4["t internal_add / d secret_bias (LOCAL, 闭门谢客)"]
    end
    subgraph LIB["系统 C 库 libc.so.6"]
        L1["T printf"]
    end

    M1 -->|"配对成功"| C1
    M2 -->|"配对成功"| C2
    M3 -->|"配对成功"| C3
    M4 -->|"动态库配对"| L1

    style C1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style C2 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style C3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style C4 fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

所有 `U`（欠条）都被销账后，链接器合并两个 `.o` 的 `.text` 与 `.data`，给每个符号分配最终虚拟地址（用 `nm -n app` 核对）：

- `main` → `0x401136`
- `compute` → **`0x40119c`**
- `board_name` → `0x4011c6`
- `global_factor` → **`0x404034`**

---

## 四、拆解链接器的“填空术”：重定位表（`.rela.text`）与机器码修补全过程

符号配对好了、最终地址也算出来了，现在看链接器最核心的第 2 步：**编译器编 `main.o` 时压根不知道 `compute` 和 `global_factor` 最终在哪，它是怎么把空白的机器指令留给链接器，链接器又是怎么逐字节算出补丁并改写机器码的？**

### 4.1 先补两块必备前置知识：CPU 怎么调用函数？什么是相对跳转？

不用背整本 x86-64 汇编手册，只要先弄懂这两个硬件事实，后面的每一行反汇编你都能看懂：

1. **指令指针与 `call` / `ret`**：CPU 里有一个专门指向“接下来要执行的指令地址”的寄存器（ARM 叫 `PC`，x86-64 叫 **`RIP`**）。执行函数调用 `call` 时，CPU 会把 **下一条指令的地址** 压入栈里当作返回地址，然后跳转到目标函数；等函数执行 `ret` 时，再把返回地址弹出来继续往下跑。
2. **`e8` 相对调用指令的 5 字节编码**：在 x86-64 中，最常见的函数调用指令 `call rel32` 总共占 **5 个字节**，可以用一个紧凑的 C 结构体来理解它的二进制长相：

```c
struct call_instruction {
    uint8_t opcode;  /* 第 1 字节：固定为 0xE8，告诉 CPU 这是一次相对调用 */
    int32_t offset;  /* 后 4 字节：有符号 32 位相对跳转距离（不是绝对地址！） */
} __attribute__((packed));
```

CPU 执行这条 `E8` 指令时，**不是**直接把后 4 字节当目标地址，而是以 **下一条指令的地址（`RIP`）** 为基准做加法：

```text
目标函数地址 = 下一条指令地址 + 相对偏移量
```

举个小例子感受一下：假设 `call` 指令放在 `0x1000`（占 `0x1000 ~ 0x1004` 共 5 字节），下一条指令就是 `0x1005`，目标函数在 `0x2000`。那么相对偏移量就是 `0x2000 - 0x1005 = 0x0FFB`（小端序存成 `FB 0F 00 00`）。

为什么要麻烦地用“相对偏移”而不是直接写死“绝对地址 `0x2000`”？**因为这样整个程序整体搬家（比如从 `0x1000` 搬到 `0x5000`，目标函数也一起从 `0x2000` 搬到 `0x6000`）时，两者的相对距离依然是 `0x0FFB`，机器码一个字节都不用改！** 这也是实验 01 里的 PIE 能够整体随机换基址的根本原因。

---

### 4.2 逐行、逐字节拆解链接前的 `objdump -dr main.o`

现在回头看 [`main.c`](main.c) 里的第一句代码：

```c
int ans = compute(7);
```

执行 **`objdump -dr main.o`**（`-d` 反汇编，`-r` 把 `.rela.text` 的重定位记录贴在指令下面），看对应的 4 行输出：

```text
   d:  bf 07 00 00 00          mov    $0x7,%edi
  12:  e8 00 00 00 00          call   17 <main+0x17>
                       13: R_X86_64_PLT32      compute-0x4
  17:  89 45 ec                mov    %eax,-0x14(%rbp)
```

逐行拆开看懂每一个细节：

1. **`d: bf 07 00 00 00  mov $0x7, %edi`**：把参数 `7` 放进 `EDI` 寄存器（Linux x86-64 调用约定规定，第 1 个整数参数通过 `EDI` 传递）。
2. **`12: e8 00 00 00 00  call 17 <main+0x17>`**：这就是调用 `compute` 的 5 字节指令。因为编译 `main.o` 时还不知道 `compute` 在哪，汇编器先把后 4 个偏移字节全填成 **`00 00 00 00`** 占坑！反汇编工具只认当前机器码，按 `下一条指令 0x17 + 偏移 0 = 0x17` 算出来，所以才显示成看似诡异的 `call 17 <main+0x17>`。
3. **`13: R_X86_64_PLT32  compute-0x4`**：**特别注意——这一行根本不是 CPU 指令，不占 `.text` 的任何字节！** 它是 `objdump -r` 从 `.rela.text` 表里读出来、专门插在这里给你看的“修补便利贴”。
   - 为什么上一条指令地址是 **`0x12`**，这张便利贴写的却是 **`0x13`**？把这 6 个字节逐字节摊开就一目了然了：

| `.text` 内偏移 | 机器码 | 含义 |
|---|---|---|
| `0x12` | `e8` | `call` 操作码（已经确定，链接器不要动它） |
| **`0x13`** | **`00`** | **待修补偏移量的第 1 字节（重定位起点！）** |
| `0x14` | `00` | 待修补偏移量的第 2 字节 |
| `0x15` | `00` | 待修补偏移量的第 3 字节 |
| `0x16` | `00` | 待修补偏移量的第 4 字节 |
| **`0x17`** | `89` | 下一条 `mov` 指令的起点 |

4. **`17: 89 45 ec  mov %eax, -0x14(%rbp)`**：`compute()` 返回时把结果放在 `EAX` 寄存器里，这条指令把它存入当前栈帧的局部变量 `ans`。

---

### 4.3 拆穿 `.rela.text` 结构体 `Elf64_Rela`：三张表如何联动？

执行 **`readelf -rW main.o`**，第一条重定位记录如下：

```text
    Offset             Info             Type               Symbol's Value  Symbol's Name + Addend
0000000000000013  0000000500000004 R_X86_64_PLT32         0000000000000000 compute - 4
```

它在 `<elf.h>` 里对应一个 24 字节的 C 结构体 `Elf64_Rela`，把实测数字填进去就是：

```c
typedef struct {
    uint64_t r_offset; /* 0x13：去 .text 偏移 0x13 处修改那 4 个零 */
    uint64_t r_info;   /* 0x0000000500000004：高 32 位是符号索引，低 32 位是重定位类型 */
    int64_t  r_addend; /* -4：参与地址计算的修正常量 */
} Elf64_Rela;
```

重点看 **`r_info = 0x0000000500000004`** 是怎么把两张表连起来的：
- **高 32 位**（`r_info >> 32`）= **`5`** → 去 `main.o` 的 `.symtab` 里查 **第 5 号符号**（执行 `readelf -sW main.o` 可以验证第 5 号正好是 `UND compute`！）；
- **低 32 位**（`r_info & 0xffffffff`）= **`4`** → 对应重定位类型编号 `4`，即 `R_X86_64_PLT32`，告诉链接器按什么公式计算补丁值。

```mermaid
flowchart TD
    R[".rela.text 重定位条目"] --> OFF["r_offset = 0x13"]
    R --> INF["r_info = 0x0000000500000004"]
    R --> ADD["r_addend = -4"]
    OFF --> POS["定位 .text 中待修改的 4 个零字节"]
    INF --> HI["高 32 位 = 5 -> 查 .symtab 第 5 号符号: compute"]
    INF --> LO["低 32 位 = 4 -> 确定计算规则: R_X86_64_PLT32"]
    POS --> LD["链接器计算补丁并覆写机器码"]
    HI --> LD
    LO --> LD
    ADD --> LD

    style R fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style LD fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

### 4.4 最关键的疑问：为什么是 `compute - 4`？公式 `S + A - P` 彻底讲透

很多新手看到 `R_X86_64_PLT32 compute - 4` 都会卡在这里：**为什么偏偏要减 4，而不是减 5 或不减？**

先看链接成 `app` 后的最终布局（`main` 从 `0x401136` 开始，所以 `main.o` 里的偏移 `0x12` 落在了 `0x401136 + 0x12 = 0x401148`）：

| `main.o` 内偏移 | `app` 虚拟地址 | 机器码（链接前 → 链接后） | 角色说明 |
|---|---|---|---|
| `0x12` | `0x401148` | `e8` → `e8` | `call` 操作码 |
| **`0x13`** | **`0x401149`** | `00` → **`4f`** | **重定位字段起点 `P`**（链接器的计算基准） |
| `0x14` | `0x40114a` | `00` → `00` | 偏移量第 2 字节 |
| `0x15` | `0x40114b` | `00` → `00` | 偏移量第 3 字节 |
| `0x16` | `0x40114c` | `00` → `00` | 偏移量第 4 字节 |
| **`0x17`** | **`0x40114d`** | `89` → `89` | **下一条指令起点 `RIP`**（CPU 的跳转基准） |
| …… | **`0x40119c`** | …… | **`compute` 函数入口 `S`** |

看清这两者之间的 **4 字节落差**，谜底瞬间揭开：
- **链接器手里记录的基准地址**，是被修改字段的起点 **`P = 0x401149`**；
- **CPU 执行 `call` 时的基准地址**，却是下一条指令的起点 **`RIP = 0x40114d`**；
- **`RIP` 比 `P` 正好大了 4 个字节**（也就是这 4 字节偏移字段自身的长度）！

```mermaid
flowchart TD
    A["0x401148: e8 操作码"] -->|"1 字节"| B["0x401149: 重定位字段起点 P"]
    B -->|"4 字节偏移量字段"| C["0x40114d: 下一条指令地址 RIP"]
    C -->|"CPU 真正需要的跳转距离: 0x4f"| D["0x40119c: compute 函数入口 S"]
    B -.->|"如果忘了 -4, 直接 S - P 会算出 0x53 (跳过头 4 字节!)"| D

    style B fill:#fef3c7,stroke:#d97706,color:#78350f
    style C fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style D fill:#dcfce7,stroke:#16a34a,color:#14532d
```

因此链接器在重定位时套用统一公式 **`结果 = S + A - P`**（注：`R_X86_64_PLT32` 规范公式为 `L + A - P`，本例 `compute` 直接在本程序内静态绑定，无需绕道 PLT，故 `L` 即目标符号地址 `S`）：

| 符号 | 含义 | 本例真实数值 |
|---|---|---|
| **`S`** | 目标符号最终虚拟地址（Symbol） | `0x40119c`（`compute` 入口） |
| **`A`** | 附加修正值（Addend） | `-4`（补偿 `P` 到下一条指令 `RIP` 的 4 字节距离） |
| **`P`** | 被修改字段的最终虚拟地址（Place） | `0x401149`（`0x401136 + 0x13`） |

代入计算：

```text
结果 = S + A - P
     = 0x40119c + (-4) - 0x401149
     = 0x40119c - 0x40114d
     = 0x4f
```

**反证一下：如果没有 `-4` 会怎样？**
算出来会变成 `0x40119c - 0x401149 = 0x53`。写入 `e8 53 00 00 00` 后，CPU 运行时计算 `0x40114d + 0x53 = 0x4011a0`，直接跳过 `compute` 入口 `0x40119c` 整整 4 字节，程序立刻跑飞！

---

### 4.5 链接器具体怎么修改机器码？—— 10 行伪代码看穿修补过程

算出 32 位整数 `0x0000004f` 后，因为 x86-64 是小端序，在内存里排列为 **`4f 00 00 00`**。如果用 C 语言写一段链接器的重定位核心逻辑，简化后就只有这几行：

```c
uint32_t sym_idx = rela.r_info >> 32;              /* 从 r_info 高 32 位取出符号索引 5 */
uint64_t S       = resolve_symbol(sym_idx);        /* 查出 compute 最终地址 0x40119c */
int64_t  A       = rela.r_addend;                  /* 取出附加值 -4 */
uint64_t P       = input_text_vaddr + rela.r_offset; /* 算出待修改处地址 0x401149 */

int32_t  patch   = (int32_t)(S + A - P);           /* 算出相对偏移 0x0000004f */
memcpy(output_text + rela.r_offset, &patch, sizeof(patch)); /* 小端序覆写 4f 00 00 00 */
```

执行 **`objdump -d app`** 核对结果——`e8 00 00 00 00` 真的变成了 **`e8 4f 00 00 00`**：

```text
  401148:  e8 4f 00 00 00          call   40119c <compute>
  40114d:  89 45 ec                mov    %eax,-0x14(%rbp)
  401150:  8b 1d de 2e 00 00       mov    0x2ede(%rip),%ebx   # 404034 <global_factor>
  401156:  e8 6b 00 00 00          call   4011c6 <board_name>
```

---

### 4.6 趁热打铁：用同一套公式再拆一次全局变量 `global_factor`

紧接着下一句读取外部全局变量 `global_factor`，原理完全一模一样：

- **链接前（`main.o`）**：
  ```text
  1a:  8b 1d 00 00 00 00    mov    0x0(%rip),%ebx
       1c: R_X86_64_PC32    global_factor-0x4
  ```
  这是一条 **6 字节** 的 `RIP` 相对寻址指令（前 2 字节 `8b 1d` 是操作码与寻址模式，后 4 字节从偏移 `0x1c` 开始放相对偏移），意思是把 `*(int *)(下一条指令 RIP + 偏移)` 读进 `EBX` 寄存器。
- **套用公式 `S + A - P`**（`main = 0x401136`，故 `P = 0x401136 + 0x1c = 0x401152`，下一条指令是 `0x401156`，`global_factor` 在 `.data` 的最终地址 `S = 0x404034`）：
  ```text
  结果 = 0x404034 + (-4) - 0x401152 = 0x404034 - 0x401156 = 0x2ede
  ```
- 按小端序写入 **`de 2e 00 00`**，`8b 1d 00 00 00 00` 就变成了 **`8b 1d de 2e 00 00`**！运行时 CPU 计算 `0x401156 + 0x2ede = 0x404034`，精准拿到 `global_factor` 的值 `10`。

### 4.7 第四节总览对比：函数调用 vs 全局变量重定位

| 对比项 | `compute()` 函数调用 | `global_factor` 变量读取 |
|---|---|---|
| 重定位类型 | `R_X86_64_PLT32` | `R_X86_64_PC32` |
| 指令总长度 / 待改字段长度 | 5 字节 / 4 字节 | 6 字节 / 4 字节 |
| 待改字段地址 `P` | `0x401149` | `0x401152` |
| 目标符号最终地址 `S` | `0x40119c` | `0x404034` |
| 附加值 `A` | `-4` | `-4` |
| `S + A - P` 计算结果 | `0x4f` | `0x2ede` |
| 链接前 → 链接后机器码 | `e8 00 00 00 00` → **`e8 4f 00 00 00`** | `8b 1d 00 00 00 00` → **`8b 1d de 2e 00 00`** |

```mermaid
flowchart TD
    M["main.c 调用 compute()"] --> O["编译生成 main.o"]
    O --> T[".text: e8 00 00 00 00 (留白占坑)"]
    O --> S[".symtab: 第 5 号 UND compute (欠条)"]
    O --> R[".rela.text: 偏移 0x13, 符号 5, PLT32, -4 (便利贴)"]
    C["calc.o 提供 T compute"] --> P1["第 1 步: 符号解析与地址布局 (compute = 0x40119c)"]
    S --> P1
    P1 --> P2["第 2 步: 重定位计算 S + A - P = 0x4f"]
    R --> P2
    T --> P2
    P2 --> APP["覆写机器码为 e8 4f 00 00 00 -> 生成可执行程序 app"]

    style P1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style P2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

一句话分清三个节的配合：
- **`.text`**：存放机器指令（待链接处先填零占位）；
- **`.symtab`**：符号解析的依据，回答 **“我要找的函数/变量到底在哪定义”**；
- **`.rela.text`**：重定位修补的清单，回答 **“知道地址后，该去 `.text` 的哪个字节、按什么公式填空”**。

---

## 五、符号作用域、强弱符号与两大经典链接报错

看懂了符号表和重定位表，日常最头疼的链接器报错全都能一眼看穿本质。

### 5.1 报错一：`undefined reference` —— 有欠条（`U`），没存货

执行 **`make fail-undef`**（只把 `main.o` 交给 `ld`，故意漏掉 `calc.o`），观察实测报错：

```text
/usr/bin/ld: main.o: in function `main':
main.c:(.text+0x13): undefined reference to `compute'
main.c:(.text+0x1c): undefined reference to `global_factor'
main.c:(.text+0x21): undefined reference to `board_name'
collect2: error: ld returned 1 exit status
```

看那三个括号里的偏移量 **`+0x13`、`+0x1c`、`+0x21`** —— 跟刚才第四节 `readelf -rW main.o` 打印出来的 `.rela.text` 偏移 **一模一样**！
链接器报错的意思非常直白：“我在修补 `main.o` 里 `.text+0x13` 处的坑位时，翻遍了所有输入 `.o` 和库，找不到任何地方定义了 `compute`！”

排查三板斧：

1. `nm -u main.o` 确认到底缺哪几个符号；
2. `nm -A *.o | grep compute` 在所有 `.o` / `.a` 中搜谁定义了它（看是不是漏传了 `.o` / `-lxxx`，或者实验 05 讲的静态库顺序写反了，或者定义处不小心加了 `static`！）。

---

### 5.2 `static` 关键字的 ELF 底层真相

回看第三节的 `readelf -sW calc.o`：

- `internal_add` 和 `secret_bias` 前面加了 `static`，它们的绑定属性变成了 **`LOCAL`**（`nm` 显示小写 `t` / `d`）；
- `ld` 在跨文件符号解析时 **完全无视其他 `.o` 里的 `LOCAL` 符号**。

因此，就算 `main.c` 和 `calc.c` 里各自都定义一个 `static int secret_bias = 99;`，也绝不会报重名冲突——这就是 C 语言用 `static` 实现模块内部封装的底层机制。

---

### 5.3 强符号 vs 弱符号（`weak`）：`multiple definition` 与默认钩子覆盖

在 ELF 中，所有 `GLOBAL` 定义的普通函数和已初始化全局变量都是 **强符号（Strong Symbol）**；用 GCC 扩展 `__attribute__((weak))` 修饰的定义（如 `calc.c` 里的 `board_name`）则是 **弱符号（Weak Symbol，`nm` 显示 `W`）**。

当多个 `.o` 里出现同名符号时，链接器按下面三条铁律裁决：

```mermaid
flowchart TD
    DUP["链接器发现多个 .o 定义了同名非 LOCAL 符号"] --> Q{"检查两者的强弱属性"}
    Q -->|"强 + 强 (如 calc.o 与 dup_factor.o)"| ERR["报错: multiple definition!"]
    Q -->|"强 + 弱 (如 board_override.o 与 calc.o)"| WIN["强符号静默胜出, 弱符号自动让位"]
    Q -->|"弱 + 弱"| ANY["链接器任选其一 (通常取先遇到的)"]

    style ERR fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style WIN fill:#dcfce7,stroke:#16a34a,color:#14532d
    style ANY fill:#fef3c7,stroke:#d97706,color:#78350f
```

1. **强 + 强 → 复现 `multiple definition`**：
   执行 **`make fail-dup`**，同时链接 `calc.o`（`int global_factor = 10;`）与 [`dup_factor.c`](dup_factor.c)（`int global_factor = 99;`）：
   ```text
   /usr/bin/ld: dup_factor.o:(.data+0x0): multiple definition of `global_factor'; calc.o:(.data+0x4): first defined here
   ```

   （工程中最常见的触发原因：不小心把 `int x = 10;` 这种**带定义的变量**写进了 `.h` 头文件里，被多个 `.c` 同时 `#include`！头文件里只应放 `extern int x;` 声明。）
2. **强 + 弱 → 覆盖默认实现（嵌入式 HAL / Linux 内核极常用！）**：
   - `app`（只链 `main.o + calc.o`）：没有同名强符号，使用 `calc.o` 的弱符号版本 → 运行输出 **`board=generic-board`**；
   - `app_custom`（多链一个 [`board_override.c`](board_override.c)，里面定义了强符号 `T board_name`）：强符号直接覆盖弱符号 → 运行输出 **`board=rk3566-tspi`**！
   - 你在 STM32 HAL 库里见过的 `__weak void HAL_UART_MspInit(...)`、或者 Linux 内核里的 `__weak` 默认架构钩子，底层靠的正是这个 ELF `WEAK` 机制：库提供兜底实现，用户需要定制时只需在自己文件里写一个同名普通函数即可无缝接管，不用改库源码！

---

## 六、C 与 C++ 混编为什么总报找不到函数？—— Name Mangling 与 `extern "C"`

在真实项目里（尤其驱动库用 C 写、上层业务用 C++ 写），经常出现一个让人抓狂的现象：明明已经把 `calc.o` 传给链接器了，函数名也一字不差，却依然报 `undefined reference`！

### 6.1 亲手复现并揪出真凶

执行 **`make fail-mangle`**（用 `g++` 编译 [`cpp_caller.cpp`](cpp_caller.cpp) 去调用 `gcc` 编出来的 `calc.o`）：

```text
/usr/bin/ld: cpp_bad.o: in function `main':
cpp_caller.cpp:(.text+0x13): undefined reference to `compute(int)'
cpp_caller.cpp:(.text+0x21): undefined reference to `board_name()'
collect2: error: ld returned 1 exit status
```

用 **`nm -u cpp_bad.o`** 掀开底牌，真相大白：

```text
--- nm -u cpp_bad.o ---
                 U _Z10board_namev
                 U _Z7computei
                 U global_factor

--- nm -n calc.o (回顾) ---
0000000000000004 D global_factor
0000000000000018 T compute
0000000000000042 W board_name
```

**原因就在 C++ 的函数重载！**
C++ 允许同时存在 `int compute(int)` 和 `double compute(double)`。如果它们在 `.symtab` 里都叫 `compute`，链接器就会报 `multiple definition`！因此 C++ 编译器必须做 **Name Mangling（名字修饰 / 改编）**，把函数名连同参数类型编码成唯一的内部符号名：

- `compute(int)` → **`_Z7computei`**（`7` 是函数名长度，`i` 代表 `int`）；
- `board_name()` → **`_Z10board_namev`**（`10` 是长度，`v` 代表 `void`）；
- 而 `global_factor` 是全局命名空间里的普通变量，不能重载，所以它没有被修饰，依然叫 `global_factor`（因此报错里没有报 `global_factor` 找不到！）。

当你看到满屏 `_Z...` 乱码符号时，随时可以用 **`c++filt`** 工具还原成人类可读的 C++ 签名：

```bash
c++filt _Z7computei _Z10board_namev
# 输出：
# compute(int)
# board_name()
```

### 6.2 用 `extern "C"` 彻底解决

```mermaid
flowchart LR
    B1["cpp_bad.o (未加 extern C): 寻找 _Z7computei"] -.->|"名字对不上! 报错"| C1["calc.o (C 编译器产出): 存货名 compute"]
    B2["cpp_good.o (加上 extern C): 寻找 compute"] -->|"精准匹配! 链接成功"| C1

    style B1 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style B2 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style C1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

在 [`cpp_caller.cpp`](cpp_caller.cpp) 里开启 `-DUSE_EXTERN_C`，用 `extern "C" { #include "calc.h" }` 告诉 `g++`：“括号里的函数按 C 语言的裸符号名规则生成符号，不要做 Name Mangling！”

在生产级 C 库的公开头文件里（供 C 和 C++ 共同包含），标准写法是直接把防护宏写进 `.h` 头文件自身：

```c
#ifdef __cplusplus
extern "C" {
#endif

int compute(int x);
const char *board_name(void);

#ifdef __cplusplus
}
#endif
```

---

## 七、动手验证全流程、命令速查与排障总结

### 7.1 在容器里按顺序亲手跑一遍

```bash
cd labs/02-elf-and-linking/02-symbols-and-relocation

# 1. 构建并运行三个正常目标（基础版、强符号覆盖版、C++ 正确混编版）
make
./app
./app_custom
./cpp_fixed

# 2. 查看并对照符号表（注意大小写 T/t/D/d/W/U 的区别）
nm -n main.o
nm -n calc.o
nm -n board_override.o
readelf -sW calc.o

# 3. 亲眼对比链接前后的机器码（e8 00 00 00 00 -> e8 4f 00 00 00）
readelf -rW main.o
objdump -dr main.o
objdump -d app | awk '/<main>:/,/^$/'
nm -n app | grep -E ' (main|compute|board_name|global_factor)$'

# 4. 逐个复现三大经典链接报错，并用 nm + c++filt 现场取证
make fail-undef  || true
make fail-dup    || true
make fail-mangle || true
nm -u cpp_bad.o | grep -E 'compute|board_name|global_factor'
c++filt _Z7computei _Z10board_namev

# 5. 验证完毕后清理
make clean
```

### 7.2 静态链接三大报错排障路由图

```mermaid
flowchart TD
    ERR["链接器 ld 报错"] --> Q{"看报错关键词"}
    Q -->|"undefined reference to foo"| U1["1. nm -u 检查是谁欠了 foo"]
    U1 --> U2["2. 检查: 漏传 .o/-l? 静态库顺序写反? 定义处误加了 static?"]
    Q -->|"undefined reference to foo(int)"| M1["C++ 调 C 库发生了 Name Mangling!"]
    M1 --> M2["用 nm -u + c++filt 核对 _Z... 符号, 在头文件补 extern C"]
    Q -->|"multiple definition of bar"| D1["存在两个同名 GLOBAL 强符号"]
    D1 --> D2["用 nm -A *.o 搜所有 D/T bar, 改用 extern 声明或加 static / weak"]

    style U2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style M2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style D2 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 7.3 本节必会命令速查

| 命令                      | 作用                                                             | 重要程度   |
| ------------------------- | ---------------------------------------------------------------- | ---------- |
| `nm -n <文件>`          | 按地址顺序列出符号，用 `T/t/D/d/B/b/U/W` 速判可见性与所在节    | ★★★★★ |
| `nm -u <文件>`          | 只列出本文件缺失的未定义符号（欠条清单）                         | ★★★★★ |
| `nm -A *.o \| grep <名>` | 在多个 `.o` / `.a` 中一次性搜索哪个文件定义或引用了该符号    | ★★★★★ |
| `readelf -sW <文件>`    | 查看完整 `.symtab`（含 `Bind`、`Type`、`Size`、`Ndx`） | ★★★★☆ |
| `readelf -rW <文件>`    | 查看重定位表 `.rela.text`（每一条待填补的地址便利贴）          | ★★★★☆ |
| `objdump -dr <文件.o>`  | 反汇编 `.o` 并将重定位条目直接贴在对应指令下方                 | ★★★★☆ |
| `c++filt <修饰名>`      | 将 C++ 修饰符号（如 `_Z7computei`）还原为源码函数签名          | ★★★★☆ |

### 7.4 本节最值得带走的 5 条核心结论

1. **链接器 `ld` 做两件事**：先合并同类节并把所有 `U`（欠条）与 `T/D/B/W`（存货）配对定址，再按 `.rela.*` 重定位表把机器码里的 `00 00 00 00` 占位符改写成真实偏移。
2. **`nm` 大小写决定能否跨文件可见**：大写是 `GLOBAL`（导出），小写是 `LOCAL`（`static` 隐藏，对外不可见）。
3. **同名符号裁决遵循“强强报错、强压弱、弱弱任选”**：`__attribute__((weak))` 是嵌入式 HAL 与 Linux 内核实现“默认钩子可覆写”的底层基石。
4. **`undefined reference` 的括号偏移（如 `.text+0x13`）直接对应 `.rela.text` 的重定位记录**，定位时先用 `nm -u` 查缺谁，再用 `nm -A` 查谁定义。
5. **C++ 为支持重载会对函数名做 Name Mangling（`_Z...`）**：供 C++ 调用的 C 头文件必须包裹 `#ifdef __cplusplus extern "C" { #endif`。

### 动手试试看

1. 把 `calc.c` 里 `compute` 函数前的 `int compute(int x)` 临时改成 `static int compute(int x)`，执行 `make app` 观察报错，再用 `nm calc.o` 确认 `T compute` 变成了 `t compute`（测完还原）。
2. 在 `main.c` 中把 `printf` 的反汇编也看一眼：注意 `objdump -d app` 里 `call 401040 <printf@plt>` 后面多了一个奇怪的 **`@plt`**——`printf` 在动态库 `libc.so.6` 里，为什么它不能像 `compute` 一样直接跳过去，而要绕道 `@plt`？带着这个问题直接进入下一节！
3. 给 `calc.h` 加上标准的 `#ifdef __cplusplus extern "C" { #endif` 保护，然后去掉 `Makefile` 中 `cpp_bad.o` 的报错限制验证 `make fail-mangle` 也能直接编译通过（测完还原）。

---

## 下一步

我们在 `objdump -d app` 里已经瞥见了动态链接留下的神秘线索 **`call <printf@plt>`**。下一节进入 **实验 03（亲手打造动态库 `.so`：`-fPIC`、`-shared` 与 GOT / PLT）**，亲手用 Makefile 编出动态库，彻底揭开 `-fPIC`、GOT 与 PLT 延迟绑定的面纱。
