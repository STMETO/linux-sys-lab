# 实验 03：亲手打造动态库 `.so` —— `-fPIC`、GOT 与 PLT 延迟绑定

> **目标**：手写 Makefile 编译一个动态链接库 `libcalc.so`；用 `objdump`、`readelf` 和 `gdb` 从头打通“位置无关代码（PIC）→ 符号抢占与 GOT → 用户态动态链接器 `ld.so` → PLT 延迟绑定 → Full RELRO”的完整链路。
>
> **预计耗时**：60 ~ 90 分钟（含动手编译、反汇编验算与 GDB 跟踪）
>
> **前置实验**：[实验 01：ELF 文件解剖](../01-elf-anatomy/)、[实验 02：符号表与重定位](../02-symbols-and-relocation/)

---

## 一、先看全貌：从静态链接走到动态库 `.so`

在 [实验 02](../02-symbols-and-relocation/) 中，我们把 `main.o` 和 `calc.o` 静态链接成了单个可执行文件 `app`。链接器 `ld` 在构建阶段就把所有目标文件的 `.text`、`.data` 合并到一起，并把跨文件调用 `e8 00 00 00 00` 直接改写成固定偏移 `e8 4f 00 00 00`。

这种把库代码直接拷进可执行文件的做法（`.o` 或静态库 `.a`）简单直接，但放到真实 Linux 系统里会马上暴露出两个工程痛点：

1. **不同程序之间无法共享库代码**：注意，如果同一个静态编译的可执行文件被同时启动 10 个进程，Linux 内核依然可以让这 10 个进程共享它自己的只读代码页；但系统里真正运行的是上百个 **不同的可执行程序** （`bash`、`sshd`、`curl`、`python`……），它们都要用到 `libc`、`libssl`、`zlib`。如果采用静态链接，每个可执行文件都得各拷一份完整的 `libc` 机器码，既浪费磁盘空间，更会在物理内存里同时驻留上百份一模一样的只读指令副本。
2. **修复库漏洞需要全量重编**：假设底层加密库 `libssl` 修复了一个高危安全漏洞。静态链接模式下，所有链接过它的程序都必须重新链接并重新发布；而动态链接模式下，只要替换磁盘上那一份 `.so` 文件并重启进程，所有依赖它的程序都会自动用上修复后的代码。

### 1.1 静态库 `.a` vs 动态库 `.so`

| 对比维度       | 静态库（`.a`）                                 | 动态库 / 共享对象（`.so`）                              |
| -------------- | ------------------------------------------------ | --------------------------------------------------------- |
| 文件本质       | 多个 `.o` 的归档包（`ar` 打包）              | 独立的 ELF 共享对象文件（`ET_DYN`）                     |
| 链接时机       | 构建期由 `ld` 把用到的 `.o` 拷进可执行文件   | 构建期只登记依赖名，运行时由 `ld.so` 映射到进程地址空间 |
| 跨程序内存占用 | 不同可执行文件各存一份独立副本，物理内存无法共享 | 多个不同进程通过页表共享同一份物理只读代码页              |
| 升级维护       | 改完库后所有下游程序必须重新链接                 | 兼容 ABI 时只需替换磁盘上的 `.so` 文件                  |
| 运行依赖       | 单个可执行文件自包含，不依赖外部库文件           | 目标环境必须存在对应版本的 `.so`                        |

### 1.2 动态库如何做到“代码段共享 1 份，数据段各自独立”？

很多初学者第一次接触动态库时都会卡在这个问题上：

> 进程 A 和进程 B 同时加载了 `libcalc.so`。如果进程 A 修改了库里的全局变量 `g_scale = 99`，难道不会把进程 B 的 `g_scale` 也改掉吗？而且进程 A 和进程 B 自己已经占用了不同的虚拟地址区域，怎么保证 `libcalc.so` 在两个进程里都能加载到同一个虚拟地址？

答案是：**不需要加载到同一个虚拟地址**，因为 Linux 有虚拟内存与页表机制：

- **代码段（`R-X` 只读可执行）**：磁盘上的 `libcalc.so` 代码页只需读入物理内存 **1 份**。内核把这份物理页帧映射到进程 A 的虚拟地址（例如 `0x7f100000`），同时映射到进程 B 的虚拟地址（例如 `0x7f200000`）。因为代码页是只读的，两个进程互不干扰。
- **数据段与 GOT（`RW-` 可读写）**：采用私有映射（`MAP_PRIVATE` + 写时复制 Copy-On-Write）。初始未修改时可暂且共享，一旦某个进程写入了全局变量或修改了自己的 GOT 表项，内核立刻为该进程分配一份独立的物理页帧，保证各进程的数据完全隔离。

```mermaid
flowchart TD
    subgraph PA["进程 A 的虚拟地址空间"]
        PA_CODE["0x7f100000：libcalc.so 代码段 (R-X)"]
        PA_DATA["0x7f103000：libcalc.so GOT 与 .data (RW-)"]
    end

    subgraph PB["进程 B 的虚拟地址空间"]
        PB_CODE["0x7f200000：libcalc.so 代码段 (R-X)"]
        PB_DATA["0x7f203000：libcalc.so GOT 与 .data (RW-)"]
    end

    subgraph PHY["物理内存 RAM"]
        PHY_CODE["物理页 1：libcalc.so 机器指令（全局仅存 1 份）"]
        PHY_DA["物理页 2：进程 A 私有 GOT / g_scale"]
        PHY_DB["物理页 3：进程 B 私有 GOT / g_scale"]
    end

    PA_CODE -->|"页表映射"| PHY_CODE
    PB_CODE -->|"页表映射（共享）"| PHY_CODE
    PA_DATA -->|"独立映射 / COW"| PHY_DA
    PB_DATA -->|"独立映射 / COW"| PHY_DB

    style PA_CODE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style PB_CODE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style PHY_CODE fill:#dcfce7,stroke:#16a34a,color:#14532d
    style PA_DATA fill:#fef3c7,stroke:#d97706,color:#78350f
    style PB_DATA fill:#fef3c7,stroke:#d97706,color:#78350f
    style PHY_DA fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style PHY_DB fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

仔细看上图左侧的虚拟地址：同一份物理代码页，在进程 A 里落在 `0x7f100000`，在进程 B 里落在 `0x7f200000`（再加上现代 Linux 开启了 ASLR 地址空间随机化，每次启动的基址都不同）。

这直接逼出了整个动态链接体系最核心的工程命题：

1. **同一份只读机器码，怎么做到加载到任意虚拟基址都能正确运行，而不去修改代码页本身？** → 引出 **位置无关代码（`-fPIC`）与 GOT**。
2. **主程序编译时根本不知道动态库运行时会被映射到哪，主程序怎么调用库里的函数？** → 引出 **动态链接器 `ld.so` 与 PLT 延迟绑定**。

接下来我们先亲手把动态库和主程序编译跑起来，再拿着真实生成的二进制文件，逐层揭开这两个问题的答案。

---

## 二、动手构建：用 Makefile 编译 `libcalc.so` 与主程序

进入本实验目录：

```bash
cd /home/debug-learning-lab/labs/02-elf-and-linking/03-shared-lib-and-pic
```

### 2.1 先看四份实验文件

为了让后面的反汇编对照最干净、没有无关机制干扰，本实验刻意设计了两个精巧细节：

- 在 `calc.c` 中同时放置一个 **文件内部静态变量 `static int s_bias = 1;`** 和一个 **全局导出变量 `int g_scale = 10;`**，由同一个函数 `scale_add()` 读取，这样一条 `objdump` 命令就能同屏对比两者的寻址差异。
- 在 `main.c` 中只通过函数接口调用 `scale_add()` 两次，**不直接读写动态库全局变量 `g_scale`**，避免非 PIE 主程序过早触发 Copy Relocation（`R_X86_64_COPY`）干扰主线理解。

[calc.h](calc.h)：

```c
#ifndef SYSLAB_SO_CALC_H
#define SYSLAB_SO_CALC_H

/* 位于动态库 libcalc.so 内部的默认可见全局变量（用于观察 -fPIC 经由 GOT 间接寻址） */
extern int g_scale;

/* 动态库导出函数：计算 base * g_scale + delta + s_bias
 * 同时读取：
 *   - 内部静态变量 s_bias（即使加 -fPIC 也直接 RIP 相对寻址，不经过 GOT）
 *   - 全局导出变量 g_scale（因可被符号抢占，加 -fPIC 时必须经由 GOT 间接访问） */
int scale_add(int base, int delta);

#endif /* SYSLAB_SO_CALC_H */
```

[calc.c](calc.c)：

```c
#include "calc.h"

/* 1. 仅限本文件内部可见的静态变量（落在 libcalc.so 的 .data 节）
 *    外部模块无法抢占该符号，开启 -fPIC 后编译器可直接用 RIP 相对偏移访问，无需经过 GOT */
static int s_bias = 1;

/* 2. 默认可见的全局导出变量（落在 libcalc.so 的 .data 节）
 *    ELF 默认允许主程序或其他先加载的动态库用同名符号抢占它，
 *    因此开启 -fPIC 时必须通过 GOT 间接寻址；关闭 PIC (-fno-pic) 时链接成 .so 会报错 */
int g_scale = 10;

int scale_add(int base, int delta)
{
    return base * g_scale + delta + s_bias;
}
```

[main.c](main.c)：

```c
#include "calc.h"
#include <stdio.h>

int main(void)
{
    /* 第 1 次调用动态库函数：
     *   在延迟绑定模式下，会先经由 PLT 进入动态链接器解析 scale_add 地址并回填 .got.plt */
    int r1 = scale_add(3, 5);

    /* 第 2 次调用动态库函数：
     *   .got.plt 槽位已经填好真实地址，PLT 跳板直接跳转到 libcalc.so 中的 scale_add */
    int r2 = scale_add(4, 2);

    printf("first  call: scale_add(3, 5) = %d\n", r1);
    printf("second call: scale_add(4, 2) = %d\n", r2);
    return 0;
}
```

[Makefile](Makefile)：

```makefile
CC     := gcc
CFLAGS := -Wall -Wextra -g -O0

.PHONY: all clean fail-nopic

all: libcalc.so app_lazy app_now

# 1. 带 -fPIC 编译目标文件，再链接打包成动态库 libcalc.so
calc_pic.o: calc.c calc.h
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

libcalc.so: calc_pic.o
	$(CC) -shared $< -o $@

# 2. 编译主程序目标文件
main.o: main.c calc.h
	$(CC) $(CFLAGS) -c $< -o $@

# 3. 延迟绑定版本（-Wl,-z,lazy）：首次调用 scale_add 时才解析真实地址并回填 .got.plt
app_lazy: main.o libcalc.so
	$(CC) -no-pie main.o -L. -lcalc -Wl,-z,lazy -Wl,-rpath,'$$ORIGIN' -o $@

# 4. 立即绑定 + Full RELRO 版本（显式组合 -z relro 与 -z now）
app_now: main.o libcalc.so
	$(CC) -no-pie main.o -L. -lcalc -Wl,-z,relro,-z,now -Wl,-rpath,'$$ORIGIN' -o $@

# 5. 故障复现：刻意关闭 PIC (-fno-pic) 编译 .o，再尝试打包成 .so
calc_nopic.o: calc.c calc.h
	$(CC) $(CFLAGS) -fno-pic -c $< -o $@

fail-nopic: calc_nopic.o
	$(CC) -shared $< -o libcalc_bad.so
```

整个构建流程关系如下：

```mermaid
flowchart LR
    C["calc.c"] -->|"-fPIC -c"| CO["calc_pic.o"]
    CO -->|"-shared"| SO["libcalc.so（动态库）"]
    M["main.c"] -->|"-c"| MO["main.o"]
    MO --> L1["app_lazy（-z lazy 延迟绑定）"]
    SO -->|"-L. -lcalc"| L1
    MO --> L2["app_now（-z relro -z now 立即绑定）"]
    SO -->|"-L. -lcalc"| L2

    style C fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style M fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style SO fill:#fef3c7,stroke:#d97706,color:#78350f
    style L1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L2 fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

这里先快速认识构建命令里新出现的几个关键参数（后面各节会逐一深挖它们的底层效果）：

| 编译 / 链接参数           | 作用                                                                                                                                                                                  |
| ------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `-fPIC`                 | 编译阶段使用，生成 **位置无关代码（Position Independent Code）**                                                                                                                |
| `-shared`               | 链接阶段使用，将 `.o` 打包成 ELF 共享对象 `.so`，而不是带 `_start` 入口的可执行程序                                                                                             |
| `-L. -lcalc`            | 链接阶段在当前目录 `.` 搜索名为 `libcalc.so` 的库并建立依赖关系                                                                                                                   |
| `-no-pie`               | 关闭主程序地址随机化，固定主程序代码段在 `0x401000` 附近，方便对照反汇编和 GDB 地址                                                                                                 |
| `-Wl,-rpath,'$$ORIGIN'` | 经由 GCC 把 `-rpath,$ORIGIN` 传给链接器 `ld`（Makefile 中 `$$` 转义成单个 `$`），告诉运行时加载器到可执行文件自身所在目录查找 `libcalc.so`（详细搜索规则将在实验 04 展开）  |
| `-Wl,-z,lazy`           | 显式开启函数调用延迟绑定，便于用 GDB 观察首次调用前后 `.got.plt` 的变化                                                                                                             |
| `-Wl,-z,relro,-z,now`   | 显式开启立即绑定 + 只读重定位保护（Full RELRO），作为现代安全加固对照组                                                                                                               |

### 2.2 编译运行并查看动态依赖

```bash
make
./app_lazy
./app_now
```

输出：

```text
gcc -Wall -Wextra -g -O0 -fPIC -c calc.c -o calc_pic.o
gcc -shared calc_pic.o -o libcalc.so
gcc -Wall -Wextra -g -O0 -c main.c -o main.o
gcc -no-pie main.o -L. -lcalc -Wl,-z,lazy -Wl,-rpath,'$ORIGIN' -o app_lazy
gcc -no-pie main.o -L. -lcalc -Wl,-z,relro,-z,now -Wl,-rpath,'$ORIGIN' -o app_now

first  call: scale_add(3, 5) = 36
second call: scale_add(4, 2) = 43
first  call: scale_add(3, 5) = 36
second call: scale_add(4, 2) = 43
```

核对算术结果：`3 * 10 + 5 + 1 = 36`，`4 * 10 + 2 + 1 = 43`。

再用 `ldd` 看看 `app_lazy` 运行时需要加载哪些动态库：

```bash
ldd ./app_lazy
```

输出（十六进制加载基址每次运行可能因 ASLR 不同）：

```text
	linux-vdso.so.1 (0x00007ffe933f5000)
	libcalc.so => /home/debug-learning-lab/labs/02-elf-and-linking/03-shared-lib-and-pic/./libcalc.so (0x000076932bf59000)
	libc.so.6 => /lib/x86_64-linux-gnu/libc.so.6 (0x000076932bd29000)
	/lib64/ld-linux-x86-64.so.2 (0x000076932bf60000)
```

可以看到三类成员：我们自己编的 `libcalc.so`、标准 C 库 `libc.so.6`，以及负责把它们装入进程并做动态重定位的 **动态链接器 `/lib64/ld-linux-x86-64.so.2`**（通常简称为 `ld.so`）。

---

## 三、位置无关代码（`-fPIC`）与 GOT：为什么有了相对寻址还需要一张表？

现在进入本实验最核心的第一个机制问题：`libcalc.so` 的机器码是如何做到无论被映射到哪个虚拟基址都能正常工作的？

### 3.1 从“绝对寻址”到“相对寻址”

先看反面：如果机器码把某个变量的绝对虚拟地址直接写死在指令里，例如假定 `g_scale` 一定在 `0x7f104024`：

| 对比项                  | 进程 A         | 进程 B                       |
| ----------------------- | -------------- | ---------------------------- |
| `libcalc.so` 加载基址 | `0x7f100000` | `0x7f200000`               |
| 变量相对库基址偏移      | `0x4024`     | `0x4024`                   |
| 变量真实虚拟地址        | `0x7f104024` | `0x7f204024`               |
| 指令里写死的绝对地址    | `0x7f104024` | `0x7f104024`（访问错位！） |

如果强行让加载器在启动时去改写 `.text` 里的机器指令（称为文本重定位 Text Relocation），就会触发写时复制，导致进程 A 和进程 B 原本共享的代码页分裂成两份物理副本，直接破坏共享库的初衷。

怎么破局？我们在 [实验 02](../02-symbols-and-relocation/) 学 `call` 指令时已经见过这个思想：**不用绝对地址，改用基于 `RIP`（下一条指令地址）的相对偏移！**

只要一个动态库加载进内存时，它的代码段和数据段是按固定相对布局映射的，那么库内某条指令与库内某个变量之间的 **相对距离** 就永远不变。无论进程 A 把库放在 `0x7f100000` 还是进程 B 把它放在 `0x7f200000`，`当前下一条指令的 RIP + 固定偏移` 算出来的永远是本进程里正确的虚拟地址，机器指令本身 **一个字节都不用改** —— 这就是 **位置无关代码（PIC）** 的本质。

> 想到这里，你应该会立刻冒出一个极其关键的疑问：
> **既然 `RIP + 固定偏移` 的相对寻址已经解决了位置无关问题，那为什么动态库里还需要 GOT（全局偏移表）？**

别猜，直接反汇编我们刚才用 `-fPIC` 编出来的 `calc_pic.o` 和 `libcalc.so`，看编译器到底对 `s_bias` 和 `g_scale` 分别生成了什么指令！

### 3.2 同屏实测：`static int s_bias` 不走 GOT，全局变量 `g_scale` 却绕了一圈

先看目标文件 `calc_pic.o` 的带重定位反汇编：

```bash
objdump -dr calc_pic.o
```

真实输出：

```text
0000000000000000 <scale_add>:
   0:	f3 0f 1e fa          	endbr64
   4:	55                   	push   %rbp
   5:	48 89 e5             	mov    %rsp,%rbp
   8:	89 7d fc             	mov    %edi,-0x4(%rbp)     # base
   b:	89 75 f8             	mov    %esi,-0x8(%rbp)     # delta
   e:	48 8b 05 00 00 00 00 	mov    0x0(%rip),%rax      # ① 访问 g_scale：先取指针！
			11: R_X86_64_REX_GOTPCRELX	g_scale-0x4
  15:	8b 00                	mov    (%rax),%eax         # ② 再对指针解引用，读出值 10
  17:	0f af 45 fc          	imul   -0x4(%rbp),%eax     # base * g_scale
  1b:	89 c2                	mov    %eax,%edx
  1d:	8b 45 f8             	mov    -0x8(%rbp),%eax
  20:	01 c2                	add    %eax,%edx           # + delta
  22:	8b 05 00 00 00 00    	mov    0x0(%rip),%eax      # ③ 访问 s_bias：直接读取值 1！
			24: R_X86_64_PC32	.data-0x4
  28:	01 d0                	add    %edx,%eax           # + s_bias
  2a:	5d                   	pop    %rbp
  2b:	c3                   	ret
```

再看链接成 `libcalc.so` 之后的结果：

```bash
objdump -d libcalc.so | sed -n '/<scale_add>:/,/^$/p'
```

真实输出：

```text
00000000000010f9 <scale_add>:
    10f9:	f3 0f 1e fa          	endbr64
    10fd:	55                   	push   %rbp
    10fe:	48 89 e5             	mov    %rsp,%rbp
    1101:	89 7d fc             	mov    %edi,-0x4(%rbp)
    1104:	89 75 f8             	mov    %esi,-0x8(%rbp)
    1107:	48 8b 05 e2 2e 00 00 	mov    0x2ee2(%rip),%rax        # 3ff0 <g_scale-0x34>
    110e:	8b 00                	mov    (%rax),%eax
    1110:	0f af 45 fc          	imul   -0x4(%rbp),%eax
    1114:	89 c2                	mov    %eax,%edx
    1116:	8b 45 f8             	mov    -0x8(%rbp),%eax
    1119:	01 c2                	add    %eax,%edx
    111b:	8b 05 ff 2e 00 00    	mov    0x2eff(%rip),%eax        # 4020 <s_bias>
    1121:	01 d0                	add    %edx,%eax
    1123:	5d                   	pop    %rbp
    1124:	c3                   	ret
```

同时核对一下 `s_bias`、`g_scale` 以及 `.got` 节在 `libcalc.so` 里的准确位置：

```bash
readelf -sW libcalc.so | grep -E "Num:|s_bias|g_scale|scale_add"
readelf -SW libcalc.so | grep -E "Name|\.text|\.data|\.got"
```

关键结果摘录：

```text
   Num:    Value          Size Type    Bind   Vis      Ndx Name
    10: 0000000000004020     4 OBJECT  LOCAL  DEFAULT   19 s_bias
    21: 00000000000010f9    44 FUNC    GLOBAL DEFAULT   10 scale_add
    25: 0000000000004024     4 OBJECT  GLOBAL DEFAULT   19 g_scale

  [17] .got     PROGBITS  0000000000003fd8  002fd8  000028  08  WA
  [19] .data    PROGBITS  0000000000004018  003018  000010  00  WA
```

这两组指令放在一起，把 `-fPIC` 的真相暴露得一清二楚：

1. **同样在 `-fPIC` 下，`static int s_bias` 根本没有经过 GOT！**
   - `111b: mov 0x2eff(%rip), %eax`
   - 下一条指令偏移 `0x1121 + 0x2eff = 0x4020`，正好一步直达 `.data` 里的 `s_bias`！
   - 所以 **不要把 `-fPIC` 和“所有变量都走 GOT”画等号**：对于文件内部 `static` 变量（以及隐藏可见性 `hidden` 变量），靠纯 `RIP` 相对寻址本身就已经完全位置无关，根本不需要 GOT。
2. **而默认可见的全局变量 `int g_scale` 却多绕了一步（两步间接访问）！**
   - 第一步：`1107: mov 0x2ee2(%rip), %rax` → 算出来的地址是 `0x110e + 0x2ee2 = 0x3ff0`！查上面节表，`0x3ff0` 并不在 `.data`（`0x4018`），而是落在 **`.got` 节（`0x3fd8 ~ 0x4000`）** 内部！
   - 第二步：`110e: mov (%rax), %eax` → 把 `%rax` 当作指针解引用，取出它指向的那个 `int` 值。

```mermaid
flowchart LR
    subgraph CODE["libcalc.so 的 .text（只读共享）"]
        I1["111b：mov 0x2eff(%rip), %eax"]
        I2["1107：mov 0x2ee2(%rip), %rax"]
        I3["110e：mov (%rax), %eax"]
        I2 --> I3
    end

    subgraph GOT["libcalc.so 的 .got（每进程私有）"]
        G0["偏移 0x3ff0：存放 g_scale 地址（运行时由 ld.so 填写）"]
    end

    subgraph DATA["libcalc.so 的 .data（每进程私有）"]
        D1["偏移 0x4020：s_bias = 1"]
        D2["偏移 0x4024：g_scale = 10"]
    end

    I1 -->|"直接 RIP 相对寻址（不走 GOT）"| D1
    I2 -->|"RIP 相对寻址找到 GOT 槽位"| G0
    G0 -.->|"指针指向最终生效的 g_scale"| D2
    I3 -->|"解引用取出数值"| D2

    style I1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style I2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style I3 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style G0 fill:#fef3c7,stroke:#d97706,color:#78350f
    style D1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style D2 fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

### 3.3 幕后推手：ELF 符号抢占（Symbol Interposition）与 GOT 的本质

既然 `g_scale` 明明就定义在 `calc.c` 自己家里（偏移 `0x4024`），就在 `s_bias`（`0x4020`）隔壁 4 个字节处，编译器为什么不敢像 `s_bias` 那样直接写 `mov 0x2f03(%rip), %eax`？

答案是：**在 ELF 动态链接规则下，共享库里默认可见（`DEFAULT`）的全局符号，允许被主程序或其他更早加载的动态库用同名符号“抢占”（Symbol Interposition）！**

来看一个最直白的场景：假设另一个主程序 `preempt.c` 里也定义了一个全局 `int g_scale = 100;`，然后链接我们的 `libcalc.so` 并调用 `scale_add(3, 5)`。在 ELF 默认规则下，动态链接器发现主程序已经定义了 `g_scale`，就会让整个进程（包括 `libcalc.so` 内部）都统一使用主程序的 `g_scale = 100`，最终 `scale_add(3, 5)` 会返回 `3 * 100 + 5 + 1 = 306`，而不是 `36`！

这就导致 `libcalc.so` 在编译和打包时 **根本无法确定运行时 `g_scale` 最终落在哪里**：

- 它可能在 `libcalc.so` 自己的 `.data` 节（`基址 + 0x4024`）；
- 也可能在主程序的 `.data` 节（地址 `0x4040xx`）；
- 还可能在另一个更早加载的动态库里（完全不同的高地址段）。

单靠“库内固定偏移 `RIP + 常量`”，绝对不可能同时覆盖“主程序 / 别的库 / 自己库”这三种可能；更不用说访问外部动态库里的变量（如 `libc` 的全局符号）时，两个库之间的距离本来就是随机的。

于是，ELF 引入了 **GOT（Global Offset Table，全局偏移表）**。用 C 语言来类比，GOT 就是放在当前模块可写数据区的一张 **指针数组**：

```c
/* 概念类比：libcalc.so 自己的可写数据段里有一张指针表 */
void *libcalc_got[];

/* 进程启动时，动态链接器查明最终哪个 g_scale 生效，把它的真实地址填进槽位 */
libcalc_got[slot_g_scale] = &最终生效的_g_scale;

/* scale_add() 编译后的核心访存逻辑等价于： */
int *p = (int *)libcalc_got[slot_g_scale];   /* mov 0x2ee2(%rip), %rax */
int val = *p;                                /* mov (%rax), %eax       */
```

这里巧妙地拆分出了 **两段距离**：

| 距离                                                                                  | 是否固定             | 说明                                                                                     |
| ------------------------------------------------------------------------------------- | -------------------- | ---------------------------------------------------------------------------------------- |
| `libcalc.so` 的 `.text` 指令 → `libcalc.so` 自己的 `.got` 槽位（`0x3ff0`） | **绝对固定**   | 同属 `libcalc.so` 内部，编译链接时即可确定偏移 `0x2ee2`，用 `RIP` 相对寻址直接定位 |
| `.got` 槽位里保存的指针 → 最终生效的 `g_scale`                                   | **运行时决定** | 程序启动时由动态链接器把真实虚拟地址写进 `.got` 槽位，`.text` 机器码全程零修改       |

```mermaid
flowchart TD
    CODE["libcalc.so 代码段 1107（只读共享，永不修改）"] -->|"固定相对偏移 +0x2ee2"| GOT["libcalc.so 的 .got 槽位 0x3ff0（每进程私有）"]
    GOT -->|"场景 1：正常情况，ld.so 填入库内地址"| SELF["libcalc.so 自己的 g_scale = 10"]
    GOT -->|"场景 2：被主程序抢占，ld.so 填入主程序地址"| MAIN["主程序定义的 g_scale = 100"]

    style CODE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style GOT fill:#fef3c7,stroke:#d97706,color:#78350f
    style SELF fill:#dcfce7,stroke:#16a34a,color:#14532d
    style MAIN fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

对照上面的原理，我们把各类变量在 `-fPIC` 下的寻址方式总结成一张速查表：

| 变量类型                                   | 可否被其他模块抢占 | `-fPIC` 下的典型访问方式        |
| ------------------------------------------ | ------------------ | --------------------------------- |
| `static` 内部变量（本例 `s_bias`）     | 不可抢占           | 直接 `RIP` 相对寻址（不走 GOT） |
| `hidden` 可见性变量（实验 05 详解）      | 不可抢占           | 直接 `RIP` 相对寻址（不走 GOT） |
| 默认可见的全局导出变量（本例 `g_scale`） | 允许抢占           | 经由 GOT 间接寻址                 |
| 来自其他动态库的外部变量                   | 位于另一模块       | 经由 GOT 间接寻址                 |

### 3.4 实测验算：把 `libcalc.so` 的机器码与 `.rela.dyn` 严丝合缝对上

假设本次运行中，`libcalc.so` 被加载到虚拟基址 `0x7f100000`。跟着机器码走一遍：

1. 指令 `1107: mov 0x2ee2(%rip), %rax`，下一条指令地址是 `0x7f10110e`。
2. CPU 计算 GOT 槽位地址：`0x7f10110e + 0x2ee2 = 0x7f103ff0`。
3. 那么 `0x7f103ff0` 这个槽位里的值是谁填的？查 `libcalc.so` 的动态重定位表：

```bash
readelf -rW libcalc.so | grep -E "Offset|g_scale"
```

真实输出：

```text
    Offset             Info             Type               Symbol's Value  Symbol's Name + Addend
0000000000003ff0  0000000600000006 R_X86_64_GLOB_DAT      0000000000004024 g_scale + 0
```

看偏移地址：**正好是 `0x3ff0`**！这条 `R_X86_64_GLOB_DAT` 记录就是 `ld` 留给动态链接器 `ld.so` 的施工单：

> “启动时，请帮我查出当前进程里最终生效的全局符号 `g_scale` 的真实虚拟地址（如果没人抢占，就是我这个库基址 `+ 0x4024`，即 `0x7f104024`），然后写进我这个库基址 `+ 0x3ff0` 的 8 字节 GOT 槽位里。”

于是：

- 第一条指令执行完，`%rax = 0x7f104024`；
- 第二条指令 `110e: mov (%rax), %eax` 解引用，直接读出 `%eax = 10`！

### 3.5 复现经典报错 `make fail-nopic`：为什么 `R_X86_64_PC32` 被链接器拒绝？

平时写 Makefile 或 CMake 编译动态库时，几乎每个人都撞见过这句经典报错。现在刻意关闭 `-fPIC` 亲手复现一次：

```bash
make fail-nopic
```

真实报错输出：

```text
gcc -Wall -Wextra -g -O0 -fno-pic -c calc.c -o calc_nopic.o
gcc -shared calc_nopic.o -o libcalc_bad.so
/usr/bin/ld: calc_nopic.o: warning: relocation against `g_scale' in read-only section `.text'
/usr/bin/ld: calc_nopic.o: relocation R_X86_64_PC32 against symbol `g_scale' can not be used when making a shared object; recompile with -fPIC
/usr/bin/ld: final link failed: bad value
collect2: error: ld returned 1 exit status
```

立刻用 `objdump -dr calc_nopic.o` 对比它和 `calc_pic.o` 的差别：

```bash
objdump -dr calc_nopic.o
```

真实输出（节选关键两处访存）：

```text
   e:	8b 05 00 00 00 00    	mov    0x0(%rip),%eax      # 访问 g_scale
			10: R_X86_64_PC32	g_scale-0x4
  ...
  1f:	8b 05 00 00 00 00    	mov    0x0(%rip),%eax      # 访问 s_bias
			21: R_X86_64_PC32	.data-0x4
```

**请务必看清这个经常被讲错的技术细节**：

- 注意 `1f` 行访问 `s_bias` 用的也是 `R_X86_64_PC32`，链接器 **并没有对 `s_bias` 报错** —— 因为 `mov 0x0(%rip), %eax` 本身就已经是相对寻址，`R_X86_64_PC32` 完全可以用于位置无关的库内局部符号！
- 真正报错的是 `e` 行：`R_X86_64_PC32` 指向了默认可见、可被外部抢占的全局符号 `g_scale`。链接器在打包 `.so` 时既无法把 `g_scale` 提前锁定在库内固定偏移（万一被主程序抢占就会出错），也无法把一条 32 位相对偏移指令留到运行时再去改写 `.text`（不仅破坏代码页共享，而且 64 位虚拟地址空间里两个模块相距可能超过 32 位有符号偏移的 ±2 GiB 寻址上限）。
- 所以链接器果断报错拦下，提示你加上 `-fPIC` 重新编译，让编译器把对 `g_scale` 的访问改为经由 GOT 间接寻址（`R_X86_64_REX_GOTPCRELX`）。

---

## 四、GOT 是谁创建的、又是谁填的？—— 静态重定位 vs 动态重定位

读到这里，你已经知道 `libcalc.so` 的 `.got` 里存着真实地址，也看到了 `.rela.dyn` 里的 `R_X86_64_GLOB_DAT` 记录。接下来把“**构建期 → 加载期 → 运行期**”三个阶段完整串起来，弄清楚到底是谁建了 GOT、谁分配了槽位、又是谁在什么时候把真实地址填进去的。

### 4.1 GCC、`ld`、内核与用户态 `ld.so` 的接力

很多人容易误以为“动态链接器 `ld.so` 是 Linux 内核的一部分”，其实 **不是** —— `ld.so`（在 x86-64 Ubuntu 上是 `/lib64/ld-linux-x86-64.so.2`）是一个标准的 **用户态程序**！

用 `readelf -lW ./app_lazy` 查看程序头表（Program Header Table），立刻能看到内核交给 `ld.so` 接力的证据：

```bash
readelf -lW ./app_lazy | grep -E "Type|INTERP|interpreter"
```

真实输出：

```text
  Type           Offset   VirtAddr           PhysAddr           FileSiz  MemSiz   Flg Align
  INTERP         0x000318 0x0000000000400318 0x0000000000400318 0x00001c 0x00001c R   0x1
      [Requesting program interpreter: /lib64/ld-linux-x86-64.so.2]
```

当你敲下 `./app_lazy` 触发 `execve()` 系统调用时，整个生命周期由四个角色接力完成：

```mermaid
flowchart TD
    S1["阶段 1：编译器 GCC（构建期）"] -->|"生成 GOT 寻址指令与 .rela.text 请求"| S2["阶段 2：静态链接器 ld（构建期）"]
    S2 -->|"分配 .got/.got.plt，生成 .rela.dyn/.rela.plt 与 PT_INTERP"| S3["阶段 3：Linux 内核 execve()（启动瞬间）"]
    S3 -->|"映射程序并按 PT_INTERP 加载用户态 ld.so，移交控制权"| S4["阶段 4：用户态动态链接器 ld.so（进入 main 前）"]
    S4 -->|"加载依赖 .so，填好 .rela.dyn 槽位，跳入入口 → main()"| S5["阶段 5：主程序 main() 执行"]

    style S1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S3 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style S4 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style S5 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

把三个构建/链接角色的职责压成一张对照表：

| 角色                           | 所在阶段                   | 对 GOT 的具体工作                                                                                                                                                       |
| ------------------------------ | -------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **编译器 `gcc`**       | 编译 `.c → .o`          | 生成“通过 GOT 间接访存”或“调用 PLT”的指令，留下 `.rela.text` 重定位条目（如 `R_X86_64_REX_GOTPCRELX`、`R_X86_64_PLT32`）                                      |
| **静态链接器 `ld`**    | 链接 `.o → .so / app`   | **创建并分配** `.got` / `.got.plt` 槽位，算出指令到自身 GOT 的固定偏移写死到 `.text`，同时把“运行期才能确定的目标地址”记进 `.rela.dyn` 和 `.rela.plt` |
| **动态链接器 `ld.so`** | 程序启动与运行期（用户态） | 按 `DT_NEEDED` 加载所有 `.so`，解析跨模块符号，**把真实运行时地址填进** `.got` 与 `.got.plt` 槽位                                                         |

### 4.2 静态重定位 vs 动态重定位

对比 [实验 02](../02-symbols-and-relocation/) 学过的静态重定位，你会发现两者的思想一脉相承，本质都是 **“先留空位 + 写重定位清单 → 等地址确定后再回填”**，只是执行时机与修改对象不同：

| 对比维度       | 静态重定位（实验 02）                                | 动态重定位（本实验）                                                                 |
| -------------- | ---------------------------------------------------- | ------------------------------------------------------------------------------------ |
| 执行者         | 静态链接器 `ld`                                    | 用户态动态链接器 `ld.so`                                                           |
| 执行时机       | 编译构建程序时                                       | 程序加载启动时（或首次调用函数时）                                                   |
| 依赖的重定位表 | `.o` 文件里的 `.rela.text` 等                    | 可执行文件 / `.so` 里的 `.rela.dyn`、`.rela.plt`                               |
| 修改目标       | 直接修改 `.text` 指令或 `.data` 数据里的占位字节 | **绝不修改 `.text` 指令**，只改写可写内存页中的 `.got` / `.got.plt` 槽位 |
| 典型重定位类型 | `R_X86_64_PC32`、`R_X86_64_PLT32`                | `R_X86_64_GLOB_DAT`、`R_X86_64_JUMP_SLOT`、`R_X86_64_RELATIVE`                 |

### 4.3 关键澄清：主程序和每个动态库，各有各的 GOT！

初学者在同时看 `libcalc.so` 和 `app_lazy` 的反汇编时，非常容易产生一个误解：“是不是整个进程里只有一张全局唯一的 GOT？”

**不是！每一个 ELF 模块（主程序以及它加载的每一个 `.so`）都有自己独立的 GOT。**

原因很简单：每个模块代码段里写死的是“我自己的指令到我自己 GOT 的相对偏移”。在我们的实验里，两张 GOT 各自管各自的账：

```mermaid
flowchart LR
    subgraph APP["模块 1：主程序 app_lazy（0x400000 段）"]
        APP_T[".text：main() 调用 scale_add() 和 printf()"]
        APP_G["app_lazy 自己的 .got / .got.plt（0x403ff0 ~ 0x404028）"]
        APP_T -->|"经由 app_lazy 的 PLT 查表"| APP_G
    end

    subgraph LIB["模块 2：动态库 libcalc.so（0x7fff... 段）"]
        LIB_T[".text：scale_add() 读取 g_scale"]
        LIB_G["libcalc.so 自己的 .got（基址 + 0x3ff0）"]
        LIB_D[".data：g_scale = 10（基址 + 0x4024）"]
        LIB_T -->|"RIP 相对寻址查表"| LIB_G
        LIB_G -->|"R_X86_64_GLOB_DAT 指向"| LIB_D
    end

    APP_G -->|"R_X86_64_JUMP_SLOT 指向 scale_add"| LIB_T

    style APP_T fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style APP_G fill:#fef3c7,stroke:#d97706,color:#78350f
    style LIB_T fill:#dcfce7,stroke:#16a34a,color:#14532d
    style LIB_G fill:#fef3c7,stroke:#d97706,color:#78350f
    style LIB_D fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

- **`libcalc.so` 的 `.got`**（相对库基址 `0x3ff0`）：由 `libcalc.so` 的 `.rela.dyn` 维护，负责记录 `libcalc.so` 内部要用到的 `g_scale` 真实地址。
- **`app_lazy` 的 `.got.plt`**（虚拟地址 `0x404018`、`0x404020`）：由 `app_lazy` 的 `.rela.plt` 维护，负责记录 `app_lazy` 要调用的外部函数 `printf` 和 `scale_add` 的真实地址。

记住这幅“各管各的 GOT”图，下一节看 `app_lazy` 的 PLT 和 GDB 内存地址时，就再也不会把两边的地址混淆了。

---

## 五、函数调用的延迟绑定：有了 GOT，为什么还需要 PLT？

前面两节解决了动态库访问全局变量的问题。现在转向 `main.c` 里的跨库函数调用：

```c
int r1 = scale_add(3, 5);
int r2 = scale_add(4, 2);
```

### 5.1 既然 GOT 也能存函数指针，为什么还要多一层 PLT？

先给出一个非常直接的答案：**如果单纯为了调用外部函数，确实可以不用 PLT，直接经由 GOT 里的函数指针调用。**

GCC 甚至专门提供了 `-fno-plt` 编译选项。如果你用 `gcc -O0 -fno-plt -c main.c` 编译，会看到调用指令变成：

```text
  16:	ff 15 00 00 00 00    	call   *0x0(%rip)
			18: R_X86_64_GOTPCRELX	scale_add-0x4
```

意思是：启动时让 `ld.so` 把 `scale_add` 的地址直接填进 GOT，调用时直接 `call *GOT槽位`。

那传统 ELF 为什么要额外引入 **PLT（Procedure Linkage Table，过程链接表）** 呢？核心目的有两个：提供统一的外部函数调用入口，并支持 **延迟绑定（Lazy Binding）**。

设想一个真实的桌面软件或后台服务：它和所依赖的动态库中，存在几百上千个需要重定位的外部函数引用，但某次运行过程中，大量错误处理函数、冷门子命令对应的函数可能根本不会被执行到。

| 策略                                     | 程序进入 `main()` 之前                                           | 某个外部函数第 1 次被调用时               | 适用侧重                                         |
| ---------------------------------------- | ------------------------------------------------------------------ | ----------------------------------------- | ------------------------------------------------ |
| **立即绑定（Eager / `-z now`）** | 把程序及其依赖中所有需要重定位的外部函数引用全部解析并填好         | 直接跳转执行                              | 安全性高（可配合只读保护）、运行时无首次解析抖动 |
| **延迟绑定（Lazy / `-z lazy`）** | 暂不查找这些外部函数地址，只在 `.got.plt` 里先填入“待解析入口” | 触发动态链接器按需查找并回填 `.got.plt` | 减少冷启动解析开销，未调用到的外部函数零解析成本 |

### 5.2 用 C 函数指针类比 PLT，并看懂 `push $0x1` 的来历

虽然 PLT 名字里带“表”，但它位于可执行代码段，本质上是 **一小段一小段充当跳板的机器指令**。

如果你写过 Linux 驱动，一定非常熟悉 `struct file_operations` 里的回调函数指针表：调用方始终通过表里的函数指针间接调用，底层可以随时切换指针指向的目标函数，而调用方的代码一字不改。PLT + `.got.plt` 采用了非常相似的间接调用思路，只不过把“首次调用时自动查找并回填真实函数指针”的逻辑藏进了表项初值里：

```c
/* 概念类比：app_lazy 可写区里的 .got.plt 函数指针表 */
static int (*got_plt_scale_add)(int, int) = scale_add_resolver_stub; /* 初始指向解析桩 */

/* ① PLT 跳板（位于只读代码段 .plt.sec，永不修改） */
int scale_add_plt(int a, int b)
{
    return got_plt_scale_add(a, b);   /* 每次都无脑读取 .got.plt 里的函数指针并跳转 */
}

/* ② 初次解析桩（位于 .plt）：只在第 1 次调用时执行一次 */
int scale_add_resolver_stub(int a, int b)
{
    /* 带着 .rela.plt 中的编号 1 求助动态链接器 ld.so */
    void *real_addr = _dl_runtime_resolve(module_app_lazy, /* reloc_index = */ 1);
    /* 把查到的真实地址回填进 .got.plt，以后再也不用走解析桩了 */
    got_plt_scale_add = real_addr;
    /* 顺势跳转执行真正的 scale_add(a, b) */
    return got_plt_scale_add(a, b);
}
```

下面直接拿容器里真实生成的 `app_lazy` 来逐行验证这段逻辑！

第一步，查看 `app_lazy` 的动态重定位表：

```bash
readelf -rW app_lazy
```

真实输出（因 `main.c` 未直接访问 `g_scale`，重定位表非常干净）：

```text
Relocation section '.rela.dyn' at offset 0x4f0 contains 2 entries:
    Offset             Info             Type               Symbol's Value  Symbol's Name + Addend
0000000000403ff0  0000000100000006 R_X86_64_GLOB_DAT      0000000000000000 __libc_start_main@GLIBC_2.34 + 0
0000000000403ff8  0000000400000006 R_X86_64_GLOB_DAT      0000000000000000 __gmon_start__ + 0

Relocation section '.rela.plt' at offset 0x520 contains 2 entries:
    Offset             Info             Type               Symbol's Value  Symbol's Name + Addend
0000000000404018  0000000200000007 R_X86_64_JUMP_SLOT     0000000000000000 printf@GLIBC_2.2.5 + 0
0000000000404020  0000000300000007 R_X86_64_JUMP_SLOT     0000000000000000 scale_add + 0
```

重点盯住 `.rela.plt` 里的两条 `R_X86_64_JUMP_SLOT` 记录，记住它们的 **从 0 开始的索引号**：

| `.rela.plt` 索引 | `.got.plt` 槽位地址 | 重定位类型             | 目标函数符号           |
| -----------------: | --------------------- | ---------------------- | ---------------------- |
|        **0** | `0x404018`          | `R_X86_64_JUMP_SLOT` | `printf@GLIBC_2.2.5` |
|        **1** | `0x404020`          | `R_X86_64_JUMP_SLOT` | `scale_add`          |

第二步，反汇编 `app_lazy` 的 `.plt`、`.plt.sec` 以及 `main` 函数：

```bash
objdump -d -j .plt -j .plt.sec app_lazy
objdump -d app_lazy | sed -n '/<main>:/,/^$/p'
```

真实输出：

```text
Disassembly of section .plt:

0000000000401020 <.plt>:                                    # PLT 公共入口（通往 ld.so）
  401020:	ff 35 e2 2f 00 00    	push   0x2fe2(%rip)     # 压入 0x404008（当前模块 link_map）
  401026:	f2 ff 25 e3 2f 00 00 	bnd jmp *0x2fe3(%rip)   # 跳入 0x404010（_dl_runtime_resolve）
  ...
  401030:	f3 0f 1e fa          	endbr64                 # 索引 0 (printf) 的初次解析桩
  401034:	68 00 00 00 00       	push   $0x0
  401039:	f2 e9 e1 ff ff ff    	bnd jmp 401020
  ...
  401040:	f3 0f 1e fa          	endbr64                 # 索引 1 (scale_add) 的初次解析桩
  401044:	68 01 00 00 00       	push   $0x1             # 压入 .rela.plt 索引 1！
  401049:	f2 e9 d1 ff ff ff    	bnd jmp 401020          # 跳往 PLT 公共入口

Disassembly of section .plt.sec:

0000000000401050 <printf@plt>:
  401050:	f3 0f 1e fa          	endbr64
  401054:	f2 ff 25 bd 2f 00 00 	bnd jmp *0x2fbd(%rip)   # 0x40105b + 0x2fbd = 0x404018

0000000000401060 <scale_add@plt>:
  401060:	f3 0f 1e fa          	endbr64
  401064:	f2 ff 25 b5 2f 00 00 	bnd jmp *0x2fb5(%rip)   # 0x40106b + 0x2fb5 = 0x404020

0000000000401156 <main>:
  ...
  40116c:	e8 ef fe ff ff       	call   401060 <scale_add@plt>   # 第 1 次调用
  ...
  40117e:	e8 dd fe ff ff       	call   401060 <scale_add@plt>   # 第 2 次调用
```

> **关于 `.plt.sec`、`endbr64` 和 `bnd`**：现代 x86-64 Ubuntu 22.04 为兼容 Intel CET 间接跳转保护，把每个函数的直接跳转跳板放进了 `.plt.sec`（`0x401060`），把初次解析桩留在 `.plt`（`0x401040`）。只需把 `endbr64` 和 `bnd` 当成硬件安全前缀，核心控制流与经典教科书的 PLT/GOT 机制完全一致。

现在把所有地址严丝合缝地对上号：

1. `main()` 中的两次 `call` 指令调的都是固定地址 **`0x401060 <scale_add@plt>`**（因为 `scale_add@plt` 就在 `app_lazy` 自己内部，静态链接器 `ld` 构建时就把相对偏移算死填好了）。
2. `0x401064` 执行 `jmp *0x2fb5(%rip)`，下一条指令地址 `0x40106b + 0x2fb5 = 0x404020` —— 正好是 `.rela.plt` 里 **`scale_add` 对应的 `.got.plt` 槽位**！
3. 首次调用时，动态链接器怎么知道要帮我们查 `scale_add` 而不是 `printf`？答案就在 `0x401044` 那条 **`push $0x1`**！它把 `.rela.plt` 的索引 `1` 压到栈上，再跳到公共入口 `0x401020` 把当前模块标识 `link_map`（位于 `0x404008`）也压栈，随后调用 `_dl_runtime_resolve(link_map, 1)`。动态链接器顺着模块 `app_lazy` 的 `.rela.plt[1]` → 动态符号表 `.dynsym` → 字符串表 `.dynstr`，立刻就知道：“哦，要查的是 `scale_add`，查完填回 `0x404020`！”

### 5.3 第 1 次调用 vs 第 2 次调用全链路图解

把上面的每一步画成两张对照图，差异一眼就能看穿。

**第 1 次调用 `scale_add(3, 5)`**（触发延迟解析并回填 `.got.plt`）：

```mermaid
flowchart TD
    M1["main() 40116c：call scale_add@plt"] --> PLT1["scale_add@plt 401060：jmp *0x404020"]
    PLT1 -->|"读取 .got.plt[0x404020]，初值为 0x401040"| STUB["初次解析桩 401040：push $0x1 并跳往 401020"]
    STUB --> PLT0["PLT 公共入口 401020：压入 link_map，调用 _dl_runtime_resolve"]
    PLT0 --> LD["用户态 ld.so：查 .rela.plt[1] 找到 scale_add 真实地址 0x7ffff7fb70f9"]
    LD -->|"1. 把 0x7ffff7fb70f9 写回 .got.plt[0x404020]"| GOTW[".got.plt[0x404020] 内容更新为 0x7ffff7fb70f9"]
    LD -->|"2. 顺势跳转执行目标函数"| REAL["libcalc.so：scale_add(3, 5) 返回 36"]

    style M1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style PLT1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style STUB fill:#fef3c7,stroke:#d97706,color:#78350f
    style PLT0 fill:#fef3c7,stroke:#d97706,color:#78350f
    style LD fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style GOTW fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style REAL fill:#dcfce7,stroke:#16a34a,color:#14532d
```

**第 2 次调用 `scale_add(4, 2)`**（直接经由已回填的 `.got.plt` 直达目标函数）：

```mermaid
flowchart LR
    M2["main() 40117e：call scale_add@plt"] --> PLT2["scale_add@plt 401060：jmp *0x404020"]
    PLT2 -->|"读取 .got.plt[0x404020]，已是 0x7ffff7fb70f9"| REAL2["libcalc.so：scale_add(4, 2) 返回 43"]

    style M2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style PLT2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style REAL2 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

把两次调用放在同一张表里核对：

| 对比维度                           | 第 1 次调用 `scale_add(3, 5)`      | 第 2 次调用 `scale_add(4, 2)`                  |
| ---------------------------------- | ------------------------------------ | ------------------------------------------------ |
| `main` 里的调用目标              | `0x401060 <scale_add@plt>`         | `0x401060 <scale_add@plt>`（指令不变）         |
| PLT 跳板里的指令                   | `jmp *0x404020`                    | `jmp *0x404020`（指令不变）                    |
| 调用前 `.got.plt[0x404020]` 的值 | `0x0000000000401040`（初次解析桩） | `0x00007ffff7fb70f9`（`scale_add` 真实地址） |
| 是否进入 `ld.so` 查找符号        | 是（执行 `_dl_runtime_resolve`）   | 否（完全跳过解析桩和 `ld.so`）                 |
| 是否改写 `.got.plt` 内存         | 是（写入真实地址）                   | 否（只读不写）                                   |

整个过程中，**`main` 和 PLT 的机器码从未改变过一个字节**，唯一发生变化的就是 `.got.plt[0x404020]` 里存放的那 8 个字节函数指针。

---

## 六、用 GDB 亲眼抓拍 `.got.plt` 内存变身

眼见为实。下面用交互式 GDB 停在 `main()` 第 1 次调用 `scale_add()` 前后，亲眼看 `0x404020` 里的 8 字节指针是如何被动态链接器现场改写的。

### 6.1 交互式 GDB 逐步观察

第一步，先确认当前编译产物中 `scale_add` 的 `.got.plt` 槽位地址（不同编译器版本或构建参数可能让地址略有偏移，务必以实测为准）：

```bash
readelf -rW app_lazy | grep scale_add
```

本机输出：

```text
0000000000404020  0000000300000007 R_X86_64_JUMP_SLOT     0000000000000000 scale_add + 0
```

确认槽位地址为 `0x404020`。接着启动交互式 GDB：

```bash
gdb -q ./app_lazy
```

在 `(gdb)` 提示符下依次输入以下命令：

```text
(gdb) break main
(gdb) run
```

程序停在第 8 行 `int r1 = scale_add(3, 5);` **执行之前**：

```text
Breakpoint 1, main () at main.c:8
8	    int r1 = scale_add(3, 5);
```

现在查看第 1 次调用之前，`0x404020` 内存里存着什么值：

```text
(gdb) x/1gx 0x404020
0x404020 <scale_add@got.plt>:	0x0000000000401040
```

如果你还不熟悉 `x/1gx` 这条内存查看命令，把它拆成四段记下来，后续调试会天天用到：

| 片段  | 含义                    | 说明                                                                   |
| ----- | ----------------------- | ---------------------------------------------------------------------- |
| `x` | examine（查看内存）     | GDB 查看指定虚拟地址内存内容的命令                                     |
| `1` | 数量为 1                | 只打印 1 个数据单元                                                    |
| `g` | giant word（8 字节）    | 64 位指针恰好占 8 字节（64 位）                                        |
| `x` | hexadecimal（十六进制） | 以十六进制格式显示（等价于 C 里 `printf("%p", *(void **)0x404020)`） |

顺手反汇编一下 `0x401040` 处的 3 条指令，确认它正是我们刚才在 `objdump` 里看到的 `scale_add` 初次解析桩：

```text
(gdb) x/3i 0x401040
   0x401040:	endbr64
   0x401044:	push   $0x1
   0x401049:	bnd jmp 0x401020
```

完全吻合！现在敲 `next` 让程序跨过第 1 次 `scale_add(3, 5)` 调用，停在第 12 行 `int r2 = scale_add(4, 2);` 之前：

```text
(gdb) next
12	    int r2 = scale_add(4, 2);
```

再次查看同一个地址 `0x404020`，并用 `info symbol` 反查这个新地址属于谁：

```text
(gdb) x/1gx 0x404020
0x404020 <scale_add@got.plt>:	0x00007ffff7fb70f9

(gdb) info symbol *(void **)0x404020
scale_add in section .text of /home/debug-learning-lab/labs/02-elf-and-linking/03-shared-lib-and-pic/libcalc.so
```

最后输入 `continue` 让程序跑完，再输入 `quit` 退出 GDB：

```text
(gdb) continue
first  call: scale_add(3, 5) = 36
second call: scale_add(4, 2) = 43
[Inferior 1 (process ...) exited normally]
(gdb) quit
```

> **提示**：GDB 默认在调试时关闭了 ASLR（`disable-randomization on`），因此每次在 GDB 里运行时，`libcalc.so` 的加载基址都会稳定在 `0x7ffff7fb6000` 附近，加上函数偏移 `0x10f9` 正好得到 `0x7ffff7fb70f9`。

### 6.2 一键批处理复核命令

熟悉交互式步骤之后，你也可以直接用一条命令自动提取地址并一次性复核全过程：

```bash
GOT_ADDR="0x$(readelf -rW app_lazy | awk '/scale_add/{print $1}')"
gdb -q -batch \
  -ex "break main" \
  -ex "run" \
  -ex "x/1gx $GOT_ADDR" \
  -ex "next" \
  -ex "x/1gx $GOT_ADDR" \
  -ex "info symbol *(void**)$GOT_ADDR" \
  -ex "continue" \
  ./app_lazy
```

---

## 七、安全演化：延迟绑定（`-z lazy`）vs 立即绑定与 Full RELRO（`-z relro -z now`）

理解了延迟绑定，顺理成章就能看懂现代 Linux 发行版默认开启的一项重要二进制安全加固机制：**RELRO（Relocation Read-Only）**。

### 7.1 为什么延迟绑定会留下安全隐患？

回头看第 6 节的 GDB 结果：为了在运行时动态回填 `.got.plt`，`app_lazy` 的 `.got.plt` 所在内存页在整个程序运行期间都必须保持 **可读写（`RW-`）**。

如果程序存在缓冲区溢出或任意地址写漏洞，攻击者就可以直接覆盖 `.got.plt[0x404020]`，把原本指向 `scale_add` 或 `printf` 的函数指针篡改指向恶意函数（例如 `system`）——这就是经典的 **GOT 劫持（GOT Overwrite）** 攻击。

解决思路非常干脆：**既然怕运行期被人改写 GOT，那就干脆放弃延迟绑定！**

1. 在进入 `main()` 之前，让 `ld.so` 一次性把所有 GOT 和 `.got.plt` 槽位全部解析填好（`-z now`）；
2. 紧接着把包含 GOT 的整块重定位区域标记为 **只读（`mprotect(..., PROT_READ)`）**（`-z relro`）。此后任何试图篡改 GOT 指针的写操作都会直接触发段错误（`SIGSEGV`）崩溃拦截。

### 7.2 精确区分 `-z lazy`、`-z relro`、`-z now` 与 Full RELRO

很多资料会把 `-Wl,-z,now` 直接等同于 Full RELRO，这其实依赖发行版是否默认开启了 `-z relro`。在工程和跨平台构建中，务必分清每个链接选项的独立职责，并显式组合使用：

| 链接器选项（经 `-Wl,` 传递） | 职责                                                                                                                                                   |
| ------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `-z lazy`                    | 允许外部函数调用使用延迟绑定（`.got.plt` 运行期保持可写）                                                                                            |
| `-z relro`                   | 生成 `PT_GNU_RELRO` 段，指示 `ld.so` 在启动重定位结束后把该段设为只读（单独开启即为 **Partial RELRO**，只保护 `.got` 不保护 `.got.plt`） |
| `-z now`                     | 在动态段写入 `BIND_NOW` / `NOW` 标记，要求 `ld.so` 在进入 `main()` 之前完成全部函数槽位解析                                                    |
| `-z relro -z now`            | **Full RELRO**：先立即绑定全部符号，再把合并后的完整 GOT 全部锁成只读                                                                            |

### 7.3 用 `readelf` 和 GDB 实测对比 `app_lazy` 与 `app_now`

先对比两者的动态段标志（`readelf -d`）：

```bash
readelf -d app_lazy | grep -E "FLAGS|PLTGOT"
readelf -d app_now  | grep -E "FLAGS|PLTGOT"
```

真实输出：

```text
# app_lazy (-Wl,-z,lazy)
 0x0000000000000003 (PLTGOT)             0x404000

# app_now (-Wl,-z,relro,-z,now)
 0x0000000000000003 (PLTGOT)             0x403fc8
 0x000000000000001e (FLAGS)              BIND_NOW
 0x000000006ffffffb (FLAGS_1)            Flags: NOW
```

再看一个极其震撼的布局对比 —— 用 `readelf -lW` 和 `readelf -SW` 分别检查 `GNU_RELRO` 保护范围和 GOT 节地址：

```bash
readelf -lW app_lazy | grep GNU_RELRO
readelf -SW app_lazy | grep -E "\.got|\.data"

readelf -lW app_now  | grep GNU_RELRO
readelf -SW app_now  | grep -E "\.got|\.data"
```

真实输出：

```text
# app_lazy（Partial RELRO）
  GNU_RELRO      0x002df0 0x0000000000403df0 ... 0x000210 0x000210 R   # 保护范围：0x403df0 ~ 0x404000
  [23] .got      PROGBITS 0000000000403ff0 ... 000010                  # 0x403ff0 ~ 0x404000（受保护）
  [24] .got.plt  PROGBITS 0000000000404000 ... 000028                  # 0x404000 ~ 0x404028（在保护区之外！保持可写）

# app_now（Full RELRO）
  GNU_RELRO      0x002da8 0x0000000000403da8 ... 0x000258 0x000258 R   # 保护范围：0x403da8 ~ 0x404000
  [23] .got      PROGBITS 0000000000403fc8 ... 000038                  # 0x403fc8 ~ 0x404000（.got.plt 已合并进来，全部受保护！）
  [24] .data     PROGBITS 0000000000404000 ... 000010
```

```mermaid
flowchart TD
    subgraph LAZY["app_lazy（-z lazy，Partial RELRO）"]
        L_RO["GNU_RELRO 只读保护区：0x403df0 ~ 0x404000（含 .got）"]
        L_RW["可写数据区：0x404000 起含 .got.plt（0x404020 保持 RW- 可写）"]
        L_RO --- L_RW
    end

    subgraph NOW["app_now（-z relro -z now，Full RELRO）"]
        N_RO["GNU_RELRO 只读保护区：0x403da8 ~ 0x404000（合并后的完整 .got，含 0x403fe8）"]
        N_RW["可写数据区：0x404000 起仅剩 .data（普通全局变量）"]
        N_RO --- N_RW
    end

    style L_RO fill:#dcfce7,stroke:#16a34a,color:#14532d
    style L_RW fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style N_RO fill:#dcfce7,stroke:#16a34a,color:#14532d
    style N_RW fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

最后用 GDB 验证 `app_now` 刚停在 `main()` 入口、**尚未调用过一次 `scale_add()`** 时的槽位状态：

```bash
GOT_ADDR_NOW="0x$(readelf -rW app_now | awk '/scale_add/{print $1}')"
gdb -q -batch \
  -ex "break main" \
  -ex "run" \
  -ex "x/1gx $GOT_ADDR_NOW" \
  -ex "info symbol *(void**)$GOT_ADDR_NOW" \
  ./app_now
```

真实输出：

```text
Breakpoint 1, main () at main.c:8
8	    int r1 = scale_add(3, 5);
0x403fe8 <scale_add@got.plt>:	0x00007ffff7fb70f9
scale_add in section .text of /home/debug-learning-lab/labs/02-elf-and-linking/03-shared-lib-and-pic/libcalc.so
```

无需执行 `next`，在踏入 `main()` 之前，`ld.so` 就已经把 `scale_add` 的真实地址 `0x7ffff7fb70f9` 填进了 `0x403fe8`，并将它所在内存页锁定为只读。

---

## 八、全篇知识串联、分层次掌握指南与动手练习

### 8.1 动态链接全链路总图

把从代码编译到运行期跳转的所有环节收拢到一张总图里，方便日后复习速查：

```mermaid
flowchart TD
    A["1. 编译动态库：gcc -fPIC -c calc.c + gcc -shared -o libcalc.so"] --> B["2. 寻址分工：static 内部变量直连 RIP 相对偏移；默认全局变量经由 .got 间接访问"]
    B --> C["3. 链接主程序：ld 分配各模块独立的 .got/.got.plt，生成 .rela.dyn/.rela.plt 与 PT_INTERP"]
    C --> D["4. 启动加载：内核 execve() 映射程序并启动用户态 ld.so，再由 ld.so 加载 libcalc.so"]
    D --> E["5. 数据重定位：ld.so 按 .rela.dyn 把 g_scale 真实地址填入 libcalc.so 的 .got"]
    D --> F["6. 函数绑定策略：-z lazy 首次经 PLT 解析回填 .got.plt；-z relro -z now 启动前全解析并锁只读"]

    style A fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style B fill:#dcfce7,stroke:#16a34a,color:#14532d
    style C fill:#fef3c7,stroke:#d97706,color:#78350f
    style D fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style E fill:#fef3c7,stroke:#d97706,color:#78350f
    style F fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

### 8.2 分层次掌握指南

动态链接涉及的底层细节非常多，第一次系统学习不必试图记住所有汇编细节，建议按下面三个层次分配精力：

| 掌握层次             | 具体知识点                                                                                                                                                                                                                                                                                            |
| -------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **必须掌握**   | `.a` 与 `.so` 的区别；`-fPIC`、`-shared`、`-L`、`-l` 的作用；动态库代码页共享而数据页独立的页表原理；位置无关代码（PIC）基本思想；GOT 与 PLT 各自的分工；静态链接器 `ld` 与用户态动态链接器 `ld.so` 的区别；延迟绑定与立即绑定；用 `readelf`、`objdump`、`ldd` 排查动态链接问题 |
| **建议理解**   | 符号抢占为何让默认全局变量必须走 GOT（而 `static` 变量不需要）；`R_X86_64_GLOB_DAT` 与 `R_X86_64_JUMP_SLOT` 的区别；用 GDB `x/1gx` 观察 `.got.plt` 指针变化；Partial RELRO 与 Full RELRO 的区别；PIE（位置无关可执行文件）与 PIC 的关联                                                     |
| **暂时不深挖** | `_dl_runtime_resolve` 的汇编源码实现；glibc 动态链接器内部数据结构；Intel CET / `.plt.sec` 硬件安全细节；Copy Relocation 的复杂边界；不同架构（如 ARM / AArch64）具体的 PLT 指令编码（架构指令会变，但 PIC / GOT / 动态重定位核心模型完全一致）                                                   |

### 8.3 高频命令速查

| 排查目的                                                   | 命令                                                  |
| ---------------------------------------------------------- | ----------------------------------------------------- |
| 查看程序依赖的动态库与实际加载路径                         | `ldd ./app_lazy`                                    |
| 查看 `PT_INTERP` 动态链接器路径与 `GNU_RELRO` 保护范围 | `readelf -lW ./app_lazy`                            |
| 查看 `.rela.dyn` 与 `.rela.plt` 动态重定位施工单       | `readelf -rW libcalc.so` / `readelf -rW app_lazy` |
| 查看 `NEEDED`、`RUNPATH`、`BIND_NOW` 等动态段标记    | `readelf -d ./app_now`                              |
| 查看 `.plt` / `.plt.sec` 跳板与函数反汇编              | `objdump -d -j .plt -j .plt.sec ./app_lazy`         |
| 在 GDB 里查看某 GOT 槽位存的 64 位指针并反查符号           | `x/1gx <addr>` + `info symbol *(void**)<addr>`    |

### 8.4 动手练习

1. **亲手实证符号抢占（Symbol Interposition）**：在 `/tmp/preempt.c` 中写入 `int g_scale = 100;` 并在 `main()` 里调用 `scale_add(3, 5)`，用 `gcc -no-pie -I. /tmp/preempt.c -L. -lcalc -Wl,-rpath,"$PWD" -o /tmp/preempt && /tmp/preempt` 运行。看看输出是否从 `36` 变成了 `306`？（验证完记得删除 `/tmp/preempt*`。）
2. **用环境变量强制立即绑定**：不重新编译 `app_lazy`，直接在启动 GDB 前加上环境变量 `LD_BIND_NOW=1`（或在 GDB 内执行 `set environment LD_BIND_NOW 1` 再 `run`），观察停在 `main()` 第一行之前，`0x404020` 里是否就已经被 `ld.so` 提前写好了真实地址。
3. **亲眼看看 `-fno-plt` 生成的机器码**：执行 `gcc -O0 -fno-plt -c main.c -o /tmp/main_noplt.o && objdump -dr /tmp/main_noplt.o`，对比它和默认编译生成的 `main.o` 在调用 `scale_add` 时的指令与重定位类型差异。
4. **提前感受下一节的经典故障**：临时删掉 `Makefile` 里 `app_lazy` 规则中的 `-Wl,-rpath,'$$ORIGIN'`，重新执行 `make clean && make && ./app_lazy`，观察经典报错 `error while loading shared libraries: libcalc.so: cannot open shared object file`（试完后把 Makefile 改回原样）。

---

## 下一步

我们在 `Makefile` 里暂时借用了 `-Wl,-rpath,'$$ORIGIN'` 才让 `./app_lazy` 顺利找到当前目录的 `libcalc.so`。如果不写这个参数，系统到底按什么顺序去哪找动态库？`LD_LIBRARY_PATH`、`RPATH`、`RUNPATH`、`/etc/ld.so.cache` 谁的优先级更高？发布动态库时 `.so` / `.so.1` / `.so.1.2.3` 三层软链接与 `soname` 又该怎么设计？

下一节 **实验 04 · 动态加载器搜索路径、RPATH / RUNPATH 与 soname 版本管理** 将逐一拆解。

返回模块首页：[02 - ELF、符号与动态链接排障](../README.md)
