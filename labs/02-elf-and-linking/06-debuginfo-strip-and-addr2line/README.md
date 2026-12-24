# 实验 06：调试信息分离（`objcopy` / `strip`）、`Build ID` 与 `addr2line` 崩溃定位

> **目标**：学会在发布程序时删掉不必要的调试信息以减小体积，同时保留崩溃后将机器指令地址精准还原回源码行号、汇编指令与调用栈的能力；彻底理清 `.dynsym` / `.symtab` / `.debug_*`、`Build ID`、PIE 地址换算、调用帧减 1 以及 `addr2line` / `objdump` / GDB 三件套的分工配合。
>
> **预计耗时**：50 ~ 70 分钟（含分离构建、触发崩溃、地址换算、调用栈还原与 GDB 挂符号实测）
>
> **前置实验**：[实验 01：ELF 文件解剖](../01-elf-anatomy/)、[实验 02：符号表与重定位](../02-symbols-and-relocation/)

---

## 一、为什么可以删除调试信息，删完后又怎么定位源码？

### 1.1 CPU 执行程序根本不需要函数名和行号

假设你在嵌入式开发板（或 Linux 服务器）上写了一个传感器数据处理程序，开发时习惯用 `gcc -g` 编译。生成的可执行文件里同时装了多种节，但 **并不是所有节都参与程序运行**：

| ELF 节 | 存放内容 | 程序正常运行是否需要 |
|---|---|---|
| `.text` | CPU 执行的机器指令 | 需要 |
| `.rodata` / `.data` / `.bss` | 只读数据与全局/静态变量 | 按需 |
| `.dynsym` | 动态链接与 `dlsym` 使用的动态符号 | 动态链接时按需 |
| `.symtab` | 普通符号表（函数名、变量名与地址映射） | **不需要** |
| `.debug_info` / `.debug_line` 等 | 变量类型、源码文件名、指令地址与行号映射（DWARF） | **不需要** |

看看 [crash_demo.c](crash_demo.c) 中的故障函数：

```c
static void write_reading(int *out_slot, int scaled_value)
{
    *out_slot = scaled_value;
}
```

编译后，CPU 真正执行的只是三条机器指令：

```text
mov -0x8(%rbp), %rax
mov -0xc(%rbp), %edx
mov %edx, (%rax)
```

CPU 只关心指令、寄存器和内存地址；至于“函数名叫 `write_reading`”“`out_slot` 是 `int *`”“对应源码第 62 行”，全是给开发者和调试工具看的元数据。因此在最终发布到设备端时，完全可以把它们删除以减小体积。

### 1.2 核心原理：代码地址布局不变，离线查映射表即可还原

既然删掉了调试信息，设备端崩溃后怎么找回源码？秘密在于下面这张映射表：

| ELF 虚拟地址 | 汇编指令 | 对应源码行 |
|---|---|---|
| `0x153d` | `mov -0x8(%rbp), %rax` | `crash_demo.c:62` |
| `0x1541` | `mov -0xc(%rbp), %edx` | `crash_demo.c:62` |
| `0x1544` | `mov %edx, (%rax)` | `crash_demo.c:62` |
| `0x1546` | `nop` | `crash_demo.c:63` |

在标准剥离流程中，**`strip` 不会修改 `.text` 中的机器指令，也不会改变指令的 ELF 虚拟地址**。因此只需在构建时把这份“地址 ↔ 源码”映射单独提取成 `.debug` 文件保存在开发机，把瘦身后的可执行文件部署到目标设备；将来设备崩溃吐出指令地址 `0x1544`，拿回开发机查表即可精准定位第 62 行：

```mermaid
flowchart TD
    SRC["crash_demo.c"] --> GCC["gcc -g 编译"]
    GCC --> FULL["crash_full（完整 ELF）"]
    FULL --> OBJ["objcopy 提取调试信息"]
    FULL --> STR["strip 剥离符号与调试节"]
    OBJ --> DBG["symbols/crash_stripped.debug（研发机保存）"]
    STR --> REL["release/crash_stripped（部署到目标设备）"]
    REL --> CRASH["现场崩溃，回传地址 0x1544"]
    CRASH --> A2L["addr2line 查询"]
    DBG --> A2L
    A2L --> LINE["定位到 crash_demo.c 第 62 行"]

    style FULL fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style DBG fill:#fef3c7,stroke:#d97706,color:#78350f
    style REL fill:#dcfce7,stroke:#16a34a,color:#14532d
    style CRASH fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style LINE fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

## 二、分清三套元数据：`.dynsym`、`.symtab` 与 `.debug_*`

在动手分离之前，先把最容易混淆的三类符号/调试信息彻底分清：

| 对比维度 | `.dynsym` | `.symtab` | `.debug_*`（DWARF） |
|---|---|---|---|
| **主要使用者** | 动态加载器 `ld.so`、`dlsym` | 链接器与静态分析工具（`nm` 等） | 调试与还原工具（GDB、`addr2line`） |
| **包含函数名** | 仅动态符号子集 | 较完整 | 可以包含 |
| **包含源码行号** | 无 | 无 | **有**（`.debug_line`） |
| **包含局部变量与类型** | 无 | 通常无 | **可以包含**（`.debug_info`） |
| **是否依赖 `-g`** | 否 | 否（不加 `-g` 通常也有） | 通常是 |
| **执行 `strip --strip-all` 后** | 保留动态链接所需部分 | **删除** | **删除** |

记住三句关键词即可：
- **`.dynsym`** 服务动态链接（对于需要动态符号解析的程序，普通 `strip` 会保留它；静态链接等无动态符号需求的 ELF 可以没有该节）；
- **`.symtab`** 只提供函数/变量名与地址的对应（能看出在哪个函数，看不出哪一行）；
- **`.debug_*`（DWARF）** 提供源码行号、局部变量、结构体布局和内联调用关系。

---

## 三、动手构建分离流水线与版本防错（`Build ID` / `.gnu_debuglink`）

### 3.1 工业界标准分离四步操作

进入本实验目录并运行 `make`：

```bash
cd /home/debug-learning-lab/labs/02-elf-and-linking/06-debuginfo-strip-and-addr2line
make
```

[Makefile](Makefile) 完整演练了标准分离流水线，并额外生成了一份只删 DWARF 保留 `.symtab` 的对照文件 `crash_no_dwarf`：

```makefile
# 1. 编译完整程序（带 -g DWARF + .symtab + 默认 PIE + 自动生成 Build ID）
gcc -Wall -Wextra -g -O0 crash_demo.c -ldl -o build/crash_full

# 2. 提取独立调试文件（保留 .debug_*、.symtab 与地址布局，.text 变为 NOBITS）
objcopy --only-keep-debug build/crash_full build/symbols/crash_stripped.debug

# 3. 剥离发布版的 .symtab 与 .debug_*
cp build/crash_full build/release/crash_stripped
strip --strip-all build/release/crash_stripped

# 4. 在发布版中写入 .gnu_debuglink（记录配套 .debug 文件名与 CRC32 校验和）
objcopy --add-gnu-debuglink=build/symbols/crash_stripped.debug build/release/crash_stripped
```

查看产物大小与类型：

```bash
ls -lh build/crash_full build/crash_no_dwarf build/release/crash_stripped build/symbols/crash_stripped.debug
```

真实输出：

```text
-rwxr-xr-x 1 root root 24K ... build/crash_full
-rwxr-xr-x 1 root root 17K ... build/crash_no_dwarf
-rwxr-xr-x 1 root root 15K ... build/release/crash_stripped
-rw-r--r-- 1 root root 13K ... build/symbols/crash_stripped.debug
```

四个文件各自的分工非常明确：
- `build/crash_full`：完整开发版（保留在构建机/研发电脑，方便反汇编对照）；
- `build/symbols/crash_stripped.debug`：独立调试文件（`.text` 节被 `objcopy` 置为 `NOBITS`，不含真实机器码，不能直接运行，专门归档在研发电脑或符号服务器）；
- `build/release/crash_stripped`：瘦身发布版（部署到开发板或线上服务器，同目录不放 `.debug`）；
- `build/crash_no_dwarf`：中间对照版（`strip --strip-debug` 只删 DWARF、保留 `.symtab`）。

### 3.2 为什么必须校验 `Build ID` 与 `.gnu_debuglink`？

假设你的程序发过三个版本，函数偏移每次构建都可能变动：

| 版本 | `write_reading()` 起始地址 | `0x1544` 对应的位置 |
|---|---|---|
| V1.0 | `0x152e` | `crash_demo.c:62` |
| V1.1 | `0x1510` | `crash_demo.c:71` |
| V1.2 | `0x1600` | 其他函数 |

如果设备上跑的是 V1.0，你却拿 V1.1 的 `.debug` 去查 `0x1544`，`addr2line` **不会报错**，而是静默返回错误的第 71 行——这比查不到结果更危险！

因此每次排查前必须确认发布程序与 `.debug` 属于同一份构建产物。ELF 提供了两套校验机制：

| 对比项 | `Build ID`（`.note.gnu.build-id`） | `.gnu_debuglink` |
|---|---|---|
| 生成阶段 | 链接阶段由 `ld` 自动生成 | 发布阶段用 `objcopy --add-gnu-debuglink` 添加 |
| 记录内容 | 构建产物唯一标识（如 SHA-1） | 配套 `.debug` 文件名 + CRC32 校验和 |
| 适用场景 | 符号服务器管理大量历史版本 | 本地调试文件快速关联与校验 |

动手核对我们刚分离出的两个文件：

```bash
readelf -n build/release/crash_stripped | grep "Build ID"
readelf -n build/symbols/crash_stripped.debug 2>/dev/null | grep "Build ID"
readelf --debug-dump=links build/release/crash_stripped 2>/dev/null
```

真实输出：

```text
# 两者来自同一次构建分离，Build ID 完全一致：
    Build ID: a6f919ea7842bffc8a4d06d20af62dee95c91731
    Build ID: a6f919ea7842bffc8a4d06d20af62dee95c91731

# .gnu_debuglink 记录的文件名与 CRC32：
Contents of the .gnu_debuglink section:

  Separate debug info file: crash_stripped.debug
  CRC value: 0x8c59b469
```

> **工程铁律**：`Build ID` 标识的是构建产物的内容本身（完全相同的可复现构建可以产生相同 `Build ID`，但只要代码、编译选项或工具链环境变化，地址布局就可能错位）。务必把 **发布程序、对应 `.debug` 文件和该版本源码** 在同一次构建时同步归档，切忌等线上崩溃后再临时重新编译凑调试文件。

---

## 四、程序崩溃时拿到了什么地址？这些日志怎么采集出来的？

现在模拟设备端运行瘦身发布版（注意 `build/release/` 下没有任何 `.debug` 文件）：

```bash
./build/release/crash_stripped --crash
```

真实输出（运行时十六进制地址每次会因 ASLR 随机变化，但换算后的 ELF 虚拟地址恒定）：

```text
[ok] packet #1 stored value = 15
[run] feeding malformed packet #2 (triggering NULL write)...

=== CRASH REPORT (signal 11: SIGSEGV) ===
faulting memory addr : (nil)
module               : ./build/release/crash_stripped
runtime RIP (PC)     : 0x5ce0c379d544
PIE load base        : 0x5ce0c379c000
ELF virtual addr     : 0x1544  (RIP - load_base)

--- raw backtrace (9 frames) ---
  #0 ./build/release/crash_stripped(+0x1452) [0x5ce0c379d452]
  #1 /lib/x86_64-linux-gnu/libc.so.6(+0x424b0) [0x77d651a884b0]
  #2 ./build/release/crash_stripped(+0x1544) [0x5ce0c379d544]
  #3 ./build/release/crash_stripped(+0x157f) [0x5ce0c379d57f]
  #4 ./build/release/crash_stripped(+0x15d0) [0x5ce0c379d5d0]
  #5 ./build/release/crash_stripped(+0x16ee) [0x5ce0c379d6ee]
  ...
```

### 4.1 务必分清崩溃日志里的三个不同地址

| 日志里的地址 | 含义 |
|---|---|
| `0x0`（`(nil)`） | CPU 试图访问的 **非法内存地址**（`*(int *)0 = 25` 中的 `0`） |
| `0x5ce0c379d544` | 执行这次非法访问的 **故障指令地址 `RIP`**（在 ARM64 开发板上对应 `PC` 寄存器） |
| `0x5ce0c379c000` | 本次启动时程序被随机映射到的 **加载偏移量（load base）** |

**拿去反查源码的是 `RIP` / `PC`，绝不是空指针地址 `0x0`！** `0x0` 告诉你“踩到了什么非法地址”，而 `RIP` 告诉你“是哪条代码指令踩上去的”。

### 4.2 这些崩溃信息是怎么获取到的？

普通程序触发段错误时，Linux 默认只会安静地终止进程（或在开启 `ulimit -c unlimited` 时生成 `core dump`），并不会自动打印上面这么完整的报告。[crash_demo.c](crash_demo.c) 是通过注册带 `SA_SIGINFO` 标志的 `SIGSEGV` 信号处理器采集到现场信息的：

```c
struct sigaction sa;
sa.sa_sigaction = segv_handler;
sigemptyset(&sa.sa_mask);
sa.sa_flags = SA_SIGINFO;
sigaction(SIGSEGV, &sa, NULL);
```

在回调函数 `segv_handler(int sig, siginfo_t *si, void *ucontext_ptr)` 中：
- `si->si_addr` 给出触发故障的非法内存地址（`0x0`）；
- `ucontext_t` 保存了崩溃瞬间的 CPU 寄存器上下文（x86-64 读取 `gregs[REG_RIP]`，ARM64 读取 `pc`）；
- `dladdr((void *)pc, &info)` 返回该指令所属 ELF 模块的加载基址 `info.dli_fbase`；
- `backtrace()` 采集当前原始调用栈帧地址。

---

## 五、PIE 地址换算与调用栈还原（`addr2line` + “返回地址减 1”）

### 5.1 为什么不能直接拿 `RIP` 查源码？分清 ELF 里的三种地址

由于现代 Linux 默认编译成 PIE 并开启 ASLR，同一条指令 `1544: mov %edx, (%rax)` 每次运行时的真实地址都会跟着加载偏移量一起漂移：

| 运行次数 | 加载偏移量 | 运行时指令地址（`RIP`） | 链接时 ELF 虚拟地址 |
|---|---:|---:|---:|
| 第 1 次 | `0x55555000` | `0x55556544` | **`0x1544`** |
| 第 2 次 | `0x5ce0c379c000` | `0x5ce0c379d544` | **`0x1544`** |

`addr2line` 和 `objdump` 查询的是 **链接时 ELF 虚拟地址**，因此必须先减掉加载偏移量：

```text
ELF 虚拟地址 = 运行时指令地址 - 加载偏移量
0x1544      = 0x5ce0c379d544 - 0x5ce0c379c000
```

这里顺便严格区分 ELF 排障中最容易混为一谈的三个地址概念：

| 地址类型 | 含义 |
|---|---|
| **File Offset（磁盘文件偏移）** | 数据在磁盘文件中的字节位置 |
| **ELF Virtual Address（链接时 ELF 虚拟地址）** | 链接阶段为指令/数据分配的虚拟地址（`addr2line`、`objdump` 使用它；本例为 `0x1544`） |
| **Runtime Address（运行时地址）** | 程序加载进进程后的实际虚拟地址（本例为 `0x5ce0c379d544`） |

> **查 `/proc/<pid>/maps` 时的经典深坑**：在一些 ELF 文件中前两者数值恰好相等，但概念完全不同。如果你从 `/proc/<pid>/maps` 手工读取加载偏移量，看到类似下面三行映射：
> ```text
> 55555000-55556000 r--p 00000000 app   <-- 典型零起始 PIE 布局，应减这个 0x55555000！
> 55556000-55557000 r-xp 00001000 app   <-- 不能直接拿 r-xp 代码段起始地址当加载偏移量！
> 55557000-55558000 r--p 00002000 app
> ```
> 务必减去文件偏移为 `00000000` 的模块基址 `0x55555000`（动态库 `.so` 崩溃换算同理），否则算出的地址会整体偏小 `0x1000`！

### 5.2 `addr2line` 三对照实测：亲眼看清 `.symtab` 与 DWARF 的分工

拿换算好的 ELF 虚拟地址 `0x1544` 分别查询三个产物：

```bash
# 1. 瘦身发布版（无 .symtab、无 DWARF，且同目录没有 .debug）
addr2line -e build/release/crash_stripped -f -p -i -C 0x1544

# 2. 中间对照组（保留 .symtab，仅剥离了 DWARF）
addr2line -e build/crash_no_dwarf -f -p -i -C 0x1544

# 3. 归档调试文件（完整符号 + DWARF）
addr2line -e build/symbols/crash_stripped.debug -f -p -i -C 0x1544
```

真实输出：

```text
# 1. release/crash_stripped -> 函数名和行号均缺失
?? ??:0

# 2. crash_no_dwarf -> .symtab 还原了函数名，缺少 DWARF 无法还原行号
write_reading at ??:?

# 3. symbols/crash_stripped.debug -> 函数名、源码文件路径、行号全部精准还原！
write_reading at /home/debug-learning-lab/labs/02-elf-and-linking/06-debuginfo-strip-and-addr2line/crash_demo.c:62
```

常用参数含义：`-e` 指定调试文件，`-f` 显示函数名，`-p` 单行输出，`-C` 自动 demangle C++ 符号，`-i` 展开 `-O2` 内联调用链。

### 5.3 为什么调用栈里的原始返回地址需要减 1？

再看崩溃日志中 `raw backtrace` 打印的 4 帧业务地址（`#0` 是信号处理器，`#1` 是 libc 跳板，业务栈从 `#2` 开始）：
- `#2`：`0x1544`（故障指令 `RIP`）
- `#3`：`0x157f`（`parse_sensor_frame` 的返回地址）
- `#4`：`0x15d0`（`handle_packet` 的返回地址）
- `#5`：`0x16ee`（`main` 的返回地址）

看看 `parse_sensor_frame()` 调用 `write_reading()` 那一行的真实反汇编：

```text
    write_reading(out_slot, scaled);    # 第 69 行
    157a:	e8 af ff ff ff       	call   152e <write_reading>
}                                       # 第 70 行
    157f:	90                   	nop
```

CPU 执行 `call` 时，压入栈中的是 **下一条指令的返回地址 `0x157f`**（已经落到了第 70 行的 `}` 上）。如果我们把它减 1 变成 `0x157e`，看看 `call` 指令占据的 5 个字节：

| ELF 虚拟地址 | 所属指令 | 对应源码行 |
|---|---|---|
| `0x157a` ~ `0x157d` | `call` 指令第 1 ~ 4 字节 | 第 69 行 |
| **`0x157e`** | **`call` 指令第 5 字节（`0x157f - 1`）** | **第 69 行** |
| `0x157f` | 下一条指令 `nop`（压栈返回地址） | 第 70 行 |

减 1 的目的就是让查询地址落回 `call` 指令覆盖范围内（并不要求指向 `call` 起始字节）。实测对比原始地址与调用者减 1 后的结果：

```bash
# 原始返回地址（调用者帧均偏后了一行）：
addr2line -e build/symbols/crash_stripped.debug -f -p -C 0x1544 0x157f 0x15d0 0x16ee

# 对调用者原始返回地址（#3 ~ #5）各减 1 字节：
addr2line -e build/symbols/crash_stripped.debug -f -p -C 0x1544 0x157e 0x15cf 0x16ed
```

| 调用层级 | 原始地址 | 查询地址 | 精准还原结果 |
|---|---|---|---|
| `write_reading`（故障指令） | `0x1544` | `0x1544`（不减 1） | `crash_demo.c:62`（`*out_slot = scaled_value;`） |
| `parse_sensor_frame` | `0x157f` | `0x157e`（减 1） | `crash_demo.c:69`（`write_reading(out_slot, scaled);`） |
| `handle_packet` | `0x15d0` | `0x15cf`（减 1） | `crash_demo.c:77`（`parse_sensor_frame(packet_id, target);`） |
| `main` | `0x16ee` | `0x16ed`（减 1） | `crash_demo.c:96`（`handle_packet(2, 1);`） |

完整的崩溃因果链一览无余：

```mermaid
flowchart TD
    A["main（第 96 行）"] --> B["handle_packet（第 77 行）"]
    B --> C["parse_sensor_frame（第 69 行）"]
    C --> D["write_reading（第 62 行）"]
    D --> E["向空指针写入数据"]
    E --> F["SIGSEGV"]

    style E fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style F fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

> **使用边界**：故障指令的 `RIP` / `PC` 直接查询；普通调用者的**原始返回地址**通常可以减 1 后查询；如果地址已经被调试器（如 GDB `bt`）自动修正过，则无需重复减 1。

---

## 六、已经定位到源码行，为什么还需要 `objdump` 和 GDB？

面对 `a->b->c = d->e;` 这类复杂语句，一行 C 代码会被编译成多条机器指令。`addr2line` 只告诉你出了错在第 62 行，却回答不了“具体是哪一条指令、哪个指针为空”。此时就需要 `objdump` 和 GDB 接力：

| 工具 | 解决的问题 |
|---|---|
| **`addr2line`** | 哪个函数、哪一行源码出了错？ |
| **`objdump -dS`** | 这一行源码拆成多条汇编后，**具体是哪一条机器指令**出了错？ |
| **`GDB + core dump`** | 崩溃那一刻 **寄存器、内存、局部变量和完整调用栈** 是什么状态？ |

### 6.1 用 `objdump -dS` 锁定具体出错指令

对保存完整的 `build/crash_full`（同时拥有 `.text` 真实指令和 `.debug_line`，而 `.debug` 分离文件 `.text` 为 `NOBITS` 不能直接反汇编）执行源码汇编交错反汇编：

```bash
objdump -dS --disassemble=write_reading build/crash_full
```

真实输出：

```text
    /* 故障现场：当 out_slot 为 NULL 时，在此行触发空指针写入崩溃（SIGSEGV） */
    *out_slot = scaled_value;
    153d:	48 8b 45 f8          	mov    -0x8(%rbp),%rax      # 读取 out_slot (0x0)
    1541:	8b 55 f4             	mov    -0xc(%rbp),%edx      # 读取 scaled_value (25)
    1544:	89 10                	mov    %edx,(%rax)          # 崩溃指令！向 %rax 指向地址写入
```

崩溃地址 `0x1544` 精确对应 `mov %edx, (%rax)`，结合日志里 `faulting memory addr : (nil)`，立刻锁定根因就是向空指针 `out_slot` 写入。

### 6.2 用 GDB 给瘦身版外挂 `.debug` 文件

**重要提醒**：单独的 `.debug` 文件只保存静态调试描述信息，**并不包含崩溃时的变量值和内存状态**；运行时现场必须来自 `core dump`（`core-file ./core`）或正在调试的进程。

GDB 支持两种方式把离线 `.debug` 挂回瘦身版 `build/release/crash_stripped`：

**方式 1：手动 `symbol-file` 加载**

```bash
gdb -q -batch \
  -ex "file build/release/crash_stripped" \
  -ex "symbol-file build/symbols/crash_stripped.debug" \
  -ex "info line *0x1544" \
  -ex "list write_reading"
```

输出立刻还原出源码行与上下文：

```text
Line 62 of "crash_demo.c" starts at address 0x153d <write_reading+15> and ends at 0x1546 <write_reading+24>.
59	static void write_reading(int *out_slot, int scaled_value)
60	{
61	    /* 故障现场：当 out_slot 为 NULL 时，在此行触发空指针写入崩溃（SIGSEGV） */
62	    *out_slot = scaled_value;
63	}
```

如果手头还有现场回传的 `core` 文件，进入 GDB 后接着执行 `core-file ./core`，就能用 `bt`、`info registers`、`info locals`、`p out_slot` 还原崩溃瞬间的全部状态。

**方式 2：按 `Build ID` 目录自动匹配（符号服务器标准规范）**

按 `Build ID` 前 2 位作目录、剩余位作文件名建立归档路径后，GDB 只需指明 `debug-file-directory` 即可零人工干预自动校验匹配：

```bash
BID=$(readelf -n build/release/crash_stripped | awk '/Build ID/{print $3}')
mkdir -p "build/symbols/.build-id/${BID:0:2}"
ln -sfn "../../crash_stripped.debug" "build/symbols/.build-id/${BID:0:2}/${BID:2}.debug"

gdb -q -batch \
  -ex "set debug-file-directory build/symbols" \
  -ex "file build/release/crash_stripped" \
  -ex "info line *0x1544"

rm -rf build/symbols/.build-id
```

---

## 七、嵌入式交叉编译工程闭环、核心总结与动手练习

### 7.1 嵌入式 Linux（如 ARM64 开发板）完整排障流水线

在真实嵌入式项目中（例如开发电脑交叉编译、部署到 ARM64 开发板或 QEMU 靶机），整套离线排障流程与本实验完全一致，只需将工具替换为对应的交叉工具链前缀即可（`aarch64-linux-gnu-objcopy`、`aarch64-linux-gnu-strip`、`aarch64-linux-gnu-addr2line`、`aarch64-linux-gnu-objdump`、`gdb-multiarch`）：

```mermaid
flowchart TD
    DEV["开发电脑：交叉编译完整 ELF"] --> REL["瘦身发布版 → 部署到目标开发板"]
    DEV --> ARC["归档 .debug 调试文件与对应源码"]
    REL --> CRASH["客户现场崩溃，回传日志或 core dump"]
    CRASH --> BID["核对 Build ID 匹配归档文件"]
    ARC --> BID
    BID --> T1["addr2line 定位源码行"]
    BID --> T2["objdump -dS 定位具体指令"]
    BID --> T3["gdb-multiarch + core 分析现场"]
    T1 --> ROOT["确定故障根因"]
    T2 --> ROOT
    T3 --> ROOT

    style DEV fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style ARC fill:#fef3c7,stroke:#d97706,color:#78350f
    style CRASH fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style ROOT fill:#dcfce7,stroke:#16a34a,color:#14532d
```

即便开发板远在客户现场，只要拿到崩溃日志或 `core dump`，就能在开发电脑上完成全套精准定位。

### 7.2 核心要点（五点收束）

1. **调试信息不参与 CPU 正常执行**：可剥离 `.symtab` 与 `.debug_*` 瘦身发布，同时保留 `.text` 代码布局不变。
2. **调试信息本质是地址到源码的映射表**：发布程序、`.debug` 文件与源码需来自同一次构建并同步归档。
3. **`Build ID` 与 `.gnu_debuglink` 负责版本匹配校验**：防止拿错历史版本的 `.debug` 得出错误行号。
4. **PIE / `.so` 必须换算地址**：`ELF 虚拟地址 = 运行时指令地址 - 加载偏移量`；调用栈原始返回地址通常减 1 落回调用行。
5. **三件套各司其职**：`addr2line` 查源码行、`objdump -dS` 查机器指令、`GDB + core dump` 查运行现场。

### 7.3 动手练习

1. **对比 `nm` 查看三个产物**：分别运行 `nm build/crash_full | grep write_reading`、`nm build/crash_no_dwarf | grep write_reading` 与 `nm build/release/crash_stripped`，再执行 `nm -D build/release/crash_stripped` 确认动态符号表依然保留。
2. **触发一次 `.gnu_debuglink` 的 CRC32 报警**：把 `build/symbols/crash_stripped.debug` 临时拷到 `build/release/` 下，往副本末尾追加一个字节（`echo -n X >> build/release/crash_stripped.debug`），再用 `gdb -q -batch -ex "file build/release/crash_stripped"` 亲眼看到 GDB 报出 `CRC mismatch` 警告（验证完删除副本）。
3. **体验 `-O2` 内联优化下 `addr2line -i` 的作用**：临时删掉副本中的 `__attribute__((noinline))`（`sed 's/__attribute__((noinline))//g' crash_demo.c > /tmp/crash_o2.c`），用 `gcc -g -O2 /tmp/crash_o2.c -ldl -o /tmp/crash_o2` 编译并运行 `/tmp/crash_o2 --crash`，对崩溃 ELF 虚拟地址分别执行不带 `-i` 和带 `-i` 的 `addr2line -e /tmp/crash_o2 -f -p -C`，观察 `-i` 如何完整展开被内联折叠的三层调用链（验证完删除 `/tmp/crash_o2*`）。
4. **演练纯 `Build ID` 自动匹配**：按第 6.2 节方式 2 建立 `.build-id` 软链接，确认即使把 `.debug` 移出发布目录，GDB 依然能通过 `Build ID` 自动精准匹配。

---

## 模块 02 完结与下一步

至此，**模块 02（ELF、符号与动态链接排障）的全部 6 个实验已完整收官**！你已经把 ELF 磁盘结构、符号表与重定位、动态库 PIC / GOT / PLT、动态加载器与 `SONAME`、`dlopen` 与可见性控制、以及调试信息分离与崩溃定位串联成了一套完整的工程方法论。

接下来进入 **模块 03 · GDB 源码调试与 QEMU 远程调试实战**，把这些底层认知直接用于动态单步排障、core dump 现场分析与跨机远程调试。

返回模块首页：[02 - ELF、符号与动态链接排障](../README.md)
