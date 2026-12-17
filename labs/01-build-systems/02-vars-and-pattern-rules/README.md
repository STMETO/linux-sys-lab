# 实验 02：变量、自动变量、模式规则与输出控制

> 🎯 **目标**：消除第一版 Makefile 中的硬编码与重复规则，彻底掌握变量展开与四种赋值符号（`:=` / `=` / `?=` / `+=`）、常用 `CFLAGS` 调试与警告参数、`@` 与 `V=1` 输出控制、自动变量（`$@` / `$<` / `$^` / `$*`）以及模式规则 `%.o: %.c` 的匹配推导过程。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 25 分钟
>
> 📖 **前置要求**：[实验 01：从手工编译到第一份 Makefile](../01-make-mental-model/)

---

## 一、从实验 01 的两个痛点出发

本实验继续使用与实验 01 完全相同的 C 语言源码（`main.c`、`math_ops.c/.h`、`format.c/.h`），方便直接对比两版 `Makefile` 的演化。

回顾实验 01 的那份 `Makefile`，当时留下的两个明显痛点是：

1. **编译器与参数硬编码**：`gcc` 重复写了 4 次，如果想统一加上调试参数 `-g -O0` 和警告参数 `-Wall -Wextra`，或者把编译器换成 `clang`，必须逐行修改每一处命令。
2. **编译规则高度重复**：3 个 `.c` 文件写了 3 段结构一模一样的 `gcc -c xxx.c -o xxx.o`；如果项目有 80 个 `.c` 文件，手写 80 段规则根本无法维护。

先整体看一眼本实验升级后的 [Makefile](Makefile)：

```makefile
# 1. 编译器与编译参数
CC     := gcc
CFLAGS := -g -O0 -Wall -Wextra

# 2. 最终目标与目标文件列表
TARGET := calc
OBJS   := main.o math_ops.o format.o

# 3. 输出控制：默认安静输出，执行 make V=1 时打印完整命令
ifeq ($(V),1)
  Q :=
else
  Q := @
endif

# 4. 默认构建目标
all: $(TARGET)

# 5. 链接规则
$(TARGET): $(OBJS)
	@echo "LD  $@"
	$(Q)$(CC) $(CFLAGS) -o $@ $^

# 6. 模式规则：将任意 xxx.c 编译为同名 xxx.o
%.o: %.c
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

# 7. 清理规则与伪目标声明
clean:
	@echo "RM  $(TARGET) $(OBJS)"
	$(Q)rm -f $(TARGET) $(OBJS)

.PHONY: all clean
```

整份文件可以拆为七个清晰的积木块：

| 模块        | 对应代码                                                               | 解决什么问题                                                   |
| ----------- | ---------------------------------------------------------------------- | -------------------------------------------------------------- |
| ① 编译配置 | `CC`、`CFLAGS`                                                     | 集中管理编译器与编译选项，改一处全局生效                       |
| ② 文件清单 | `TARGET`、`OBJS`                                                   | 集中列出最终程序名与所有 `.o` 目标文件                       |
| ③ 输出控制 | `ifeq ($(V),1)`、`Q`                                               | 默认像 Linux 内核编译一样简洁输出，`make V=1` 展开完整命令   |
| ④ 默认目标 | `all: $(TARGET)`                                                     | 指定默认构建入口                                               |
| ⑤ 链接规则 | `$(TARGET): $(OBJS)` | 使用自动变量 `$@` 和 `$^` 链接所有 `.o` |                                                                |
| ⑥ 模式规则 | `%.o: %.c`                                                           | 用 **一条** 通用规则替代原来所有的 `.c → .o` 重复规则 |
| ⑦ 清理规则 | `clean`、`.PHONY`                                                  | 引用变量一键清理产物                                           |

下面按顺序把每一处新出现的语法逐行拆开。

---

## 二、变量定义、展开与编译参数详解

### 2.1 Makefile 变量本质上是字符串替换

在 Makefile 中定义变量后，通过 `$(变量名)` 来引用它。可以把这一过程直接理解为文本替换：

```makefile
DIR    := build
TARGET := calc
OUTPUT := $(DIR)/$(TARGET)
```

当 `make` 读到 `$(OUTPUT)` 时，展开后的字符串就是：

```text
build/calc
```

如果源文件列表很长，一行写不下，可以在行尾加反斜杠 `\` 表示续行（注意 `\` 后面紧跟换行，不要多敲空格）：

```makefile
OBJS := main.o \
        math_ops.o \
        format.o
```

`make` 解析时会把它合并成同一行：`main.o math_ops.o format.o`。

---

### 2.2 四种赋值符号（`:=`、`=`、`?=`、`+=`）有什么区别？

阅读别人的 Makefile 时，经常会同时看到四种赋值符号：

| 赋值符号 | 名称         | 求值时机与行为                                                           |
| -------- | ------------ | ------------------------------------------------------------------------ |
| `:=`   | 立即展开赋值 | 定义这一行时，**当场** 把右侧表达式算出来存死                      |
| `=`    | 递归展开赋值 | 定义时只记下右侧的公式文本，等到后面 **真正使用该变量时** 才去求值 |
| `?=`   | 条件赋值     | 只有当该变量 **此前从未定义过** 时才赋值；若已有值则保持原值不变   |
| `+=`   | 追加赋值     | 在原变量内容末尾追加一个空格和新字符串                                   |

光看概念容易晕，直接看本实验附带的验证文件 [Makefile.vars](Makefile.vars)：

```makefile
A := 100

IMMEDIATE := $(A)   # 定义瞬间 A 是 100，立刻存下 "100"
RECURSIVE = $(A)    # 只记下公式 "$(A)"，暂不求值

A := 200            # 随后把 A 改成了 200

MODE ?= debug

FLAGS := -Wall
FLAGS += -Wextra

all:
	@echo "IMMEDIATE (:=) => $(IMMEDIATE)"
	@echo "RECURSIVE (=)  => $(RECURSIVE)"
	@echo "MODE (?=)      => $(MODE)"
	@echo "FLAGS (+=)     => $(FLAGS)"
```

两者的求值时机差异如下：

```mermaid
flowchart LR
    subgraph IMM[":= 立即展开"]
        I1["第 2 行: A := 100"] --> I2["第 5 行: IMMEDIATE := $(A)"]
        I2 -->|"定义当场求值"| I3["结果固定为 100"]
    end

    subgraph REC["= 递归延迟展开"]
        R1["第 8 行: RECURSIVE = $(A)"] -->|"仅保存表达式 $(A)"| R2["第 11 行: A 被改为 200"]
        R2 --> R3["第 21 行 echo 使用 $(RECURSIVE)"]
        R3 -->|"使用瞬间求值"| R4["结果变成 200"]
    end

    style I3 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style R4 fill:#fef3c7,stroke:#d97706,color:#78350f
```

在常规工程中，**绝大多数变量推荐优先使用 `:=`**：从上往下读，变量的值在定义那一刻就是确定的，不会因为后面某行代码改了同名变量而发生意外变化。

---

### 2.3 `CC` 变量与命令行覆盖（以及一个 GNU Make 内置小陷阱）

```makefile
CC := gcc
```

虽然这里用了 `:=`，但 GNU Make 规定了一套明确的变量优先级：**命令行传入的变量 > Makefile 普通赋值 > 环境变量 / Make 内置默认值**。

这意味着你不需要改 Makefile，随时可以在命令行临时切换编译器：

```bash
# 临时切换为 clang 编译（切换编译器前先 clean，避免新旧编译器编出的 .o 混用）
make clean
make CC=clang
```

同样地，后续做 ARM64 用户态程序交叉编译时，也可以通过覆盖 `CC` 切换交叉编译器：

```bash
make clean
make CC=aarch64-linux-gnu-gcc
```

> **补充一个常见小疑问：为什么有些教程写 `CC ?= gcc`，实际运行却打印 `cc` 而不是 `gcc`？**
> 因为 GNU Make 启动时自带一张内置隐含变量表，其中预先定义了 `CC = cc`（在 Linux 系统中 `/usr/bin/cc` 通常是 `gcc` 的软链接）。由于 `CC` 在内置表里“已经有值了”，`?=` 认为它已定义，就不会再赋成 `gcc`。因此对于 `CC`、`AR`、`CFLAGS` 这类变量，直接写 `CC := gcc` 更直观，且依然支持命令行 `make CC=clang` 覆盖。

---

### 2.4 `CFLAGS` 编译参数逐项拆解

```makefile
CFLAGS := -g -O0 -Wall -Wextra
```

这四个选项并不是给 `make` 用的，而是通过命令传给 `gcc` 的，每一个都和后续的调试模块直接相关：

| 参数        | 作用                                                                    |
| ----------- | ----------------------------------------------------------------------- |
| `-g`      | 在生成的 `.o` 和可执行文件中写入 **调试符号（DWARF 信息）**     |
| `-O0`     | 关闭编译器优化，使机器指令严格贴合源码顺序                              |
| `-Wall`   | 开启一组核心常见警告（如未使用变量、未检查返回值、格式串不匹配）        |
| `-Wextra` | 在 `-Wall` 基础上开启更多补充警告（如无符号与有符号比较、空函数体等） |

重点理解前两个参数为什么要配对使用：

1. **`-g` 的作用**：记录“哪段机器指令对应哪个 `.c` 文件的第几行、局部变量存在哪个栈偏移或寄存器里”。不加 `-g` 编译出的程序虽然能正常运行，但放进 `gdb` 里无法按源码行号下断点，也看不到变量名。
2. **为什么要配 `-O0`？** GCC 常见优化等级如下：

   | 优化等级          | 典型行为                                                                   |
   | ----------------- | -------------------------------------------------------------------------- |
   | `-O0`           | 不做优化，每一行 C 代码都老老实实生成对应指令，最适合源码级单步调试        |
   | `-Og`           | 在尽量不破坏调试体验的前提下做轻量优化                                     |
   | `-O2`           | 生产发布常用优化：会重排指令、把短函数直接内联展开、把中间变量直接优化消失 |
   | `-O3` / `-Os` | 更激进的循环向量化优化 / 侧重减小程序体积的优化                            |

   如果在 `-O2` 下用 GDB 单步调试，经常会看到光标在源码行之间“上下乱跳”，或者 `print x` 提示 `<optimized out>`。因此在学习与日常开发调试阶段，固定使用 `-g -O0`。
3. **预习一个马上会用到的参数 `-I目录`**：
   本实验中 `.h` 和 `.c` 放在同一目录下，写 `#include "math_ops.h"` 时 GCC 默认就能在当前目录找到它；下一节把头文件独立移入 `include/` 目录后，就需要在编译参数里加上 `-Iinclude`，告诉 GCC 去 `include/` 目录搜索头文件。

---

## 三、输出控制：`@` 符号与 `V=1` 详细模式

```makefile
ifeq ($(V),1)
  Q :=
else
  Q := @
endif
```

要看懂这五行的妙处，先认识命令行最前面的 `@` 符号。

### 3.1 命令前的 `@` 是干什么的？

默认情况下，`make` 每执行一条命令前，会 **先把这条命令原样打印到终端**，然后再交给 Shell 运行。例如：

```makefile
hello:
	echo "Build finished"
```

执行 `make hello` 会打印 **两行**：

```text
echo "Build finished"
Build finished
```

第一行是 `make` 的命令回显，第二行才是 `echo` 真正输出的内容。如果在命令最前面加上 `@`：

```makefile
hello:
	@echo "Build finished"
```

终端就只打印 **一行**：

```text
Build finished
```

**`@` 只禁止回显命令本身，绝不会吞掉命令运行产生的正常输出、编译警告或报错信息。** 也就是说，`@gcc -Wall ...` 编译时一旦代码有警告或语法错误，GCC 报出的提示依然会一字不落地显示在屏幕上。

---

### 3.2 `ifeq` 与 `$(Q)` 是如何配合实现 `V=1` 开关的？

`ifeq (参数1,参数2)` 是 Makefile 的字符串相等判断，逻辑等价于 C 语言里的 `if (strcmp(V, "1") == 0)`。

把它代入我们的编译规则命令来看具体展开结果：

```makefile
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) -c $< -o $@
```

**情况 A：直接输入 `make`（未传 `V`）**

- `$(V)` 为空，不等于 `1`，走 `else` 分支 → **`Q := @`**；
- 假定当前正在编译 `main.o`，两行命令展开后变成：
  ```makefile
  	@echo "CC  main.o"
  	@gcc -g -O0 -Wall -Wextra -c main.c -o main.o
  ```
- 第二行开头有了 `@`，冗长的 `gcc ...` 命令被隐藏，终端只干净地打印：
  ```text
  CC  main.o
  ```

  当工程有上百个文件时，这种清爽格式能让你一眼抓出夹在中间的黄色编译警告。这正是 Linux 内核 Kbuild 构建系统的标准交互风格。

**情况 B：输入 `make V=1`（需要排查具体编译参数时）**

- `$(V)` 为 `1`，走 `ifeq` 真分支 → **`Q :=`**（空字符串）；
- 同样两行命令展开后变成：
  ```makefile
  	@echo "CC  main.o"
  	gcc -g -O0 -Wall -Wextra -c main.c -o main.o
  ```
- 第二行前面没有 `@`，终端会把简短提示和完整的 `gcc` 命令行一并打印出来：
  ```text
  CC  main.o
  gcc -g -O0 -Wall -Wextra -c main.c -o main.o
  ```

---

## 四、自动变量与链接规则逐字展开

来看第 5 部分的链接规则：

```makefile
$(TARGET): $(OBJS)
	@echo "LD  $@"
	$(Q)$(CC) $(CFLAGS) -o $@ $^
```

先把我们自己定义的普通变量 `$(TARGET)`、`$(OBJS)`、`$(CC)`、`$(CFLAGS)`、`$(Q)`（按默认 `Q=@`）代入进去：

```makefile
calc: main.o math_ops.o format.o
	@echo "LD  $@"
	@gcc -g -O0 -Wall -Wextra -o $@ $^
```

这里剩下的 `$@` 和 `$^` 叫做 **自动变量（Automatic Variables）** —— 它们不需要你手动赋值，`make` 在执行每一条规则时，会根据 **当前这条规则的目标和依赖** 自动填入对应的值：

| 自动变量 | 含义                                                     | 在上面这条 `calc:` 规则中的值       |
| -------- | -------------------------------------------------------- | ------------------------------------- |
| `$@`   | 当前规则的 **目标文件名**                          | `calc`                              |
| `$<`   | 当前规则的 **第一个依赖文件名**                    | `main.o`                            |
| `$^`   | 当前规则的 **所有依赖列表（自动去重）**            | `main.o math_ops.o format.o`        |
| `$+`   | 所有依赖列表（不去重，用于需要重复写静态库的极少数场景） | `main.o math_ops.o format.o`        |
| `$?`   | 所有 **比当前目标更新** 的依赖列表                 | 本次发生过重编的 `.o`               |
| `$*`   | 模式规则中 `%` 所匹配到的 **词干（stem）**       | 仅在 `%` 模式规则中有效（见下一节） |

把 `$@` 和 `$^` 继续代入，就得到了最终交给 Shell 执行的真实命令：

```bash
echo "LD  calc"
gcc -g -O0 -Wall -Wextra -o calc main.o math_ops.o format.o
```

### 初学者最容易混淆的三个符号对比

下面这三个写法都带 `$` 或 `@`，放在一张表里彻底分清：

| 写法                                             | 身份                                          | 例子与含义                                 |
| ------------------------------------------------ | --------------------------------------------- | ------------------------------------------ |
| `$(CC)`                                        | 引用普通命名变量（多字符变量名必须加括号）    | 展开为你定义的 `gcc`                     |
| `$@` | 自动变量（单字符名 `@` 前面加 `$`） | 展开为当前规则冒号左边的目标名（如 `calc`） |                                            |
| `@echo`                                        | 命令行首修饰符（前面 **没有** `$`）   | 告诉 `make` 不要在终端回显这一行命令本身 |

---

## 五、模式规则 `%.o: %.c` —— 一条规则统管所有源文件编译

来看整份 Makefile 最核心的减负利器：

```makefile
%.o: %.c
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) -c $< -o $@
```

### 5.1 它是怎么从实验 01 提炼出来的？

对比实验 01 里手写的三条编译规则：

```makefile
main.o: main.c
	gcc -c main.c -o main.o

math_ops.o: math_ops.c
	gcc -c math_ops.c -o math_ops.o

format.o: format.c
	gcc -c format.c -o format.o
```

把这三条规则叠在一起看，除了文件名前缀（`main` / `math_ops` / `format`）在变，其余结构 100% 相同。

Makefile 用百分号 **`%`** 来充当这个“可变前缀”的通配符（官方称为 **词干 stem**）：

- 冒号左边的 `%.o` 表示：匹配任何以 `.o` 结尾的目标；
- 冒号右边的 `%.c` 表示：把左边 `%` 匹配到的那段词干原封不动填到右边，拼出对应的 `.c` 依赖文件。

### 5.2 一步步看清 `make` 的匹配推导全过程

当 `make` 准备链接 `calc` 时，发现依赖列表 `OBJS` 里需要 `main.o`、`math_ops.o`、`format.o`，但 Makefile 里并没有专门写 `math_ops.o:` 这条显式规则。于是 `make` 去查找模式规则，整个推导链条如下：

```mermaid
flowchart TD
    A["链接 calc 需要依赖 math_ops.o"] --> B["查找能生成 *.o 的规则，命中 %.o: %.c"]
    B --> C["提取词干 stem: % = math_ops"]
    C --> D["代入右侧 %.c 推导出依赖: math_ops.c"]
    D --> E{"磁盘上存在 math_ops.c 吗?"}
    E -->|"存在，且需重编"| F["绑定自动变量: $@ = math_ops.o, $< = math_ops.c, $* = math_ops"]
    F --> G["执行: gcc -g -O0 -Wall -Wextra -c math_ops.c -o math_ops.o"]

    style B fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C fill:#fef3c7,stroke:#d97706,color:#78350f
    style G fill:#dcfce7,stroke:#16a34a,color:#14532d
```

三个目标文件在通过这条模式规则时，各自的自动变量取值与最终展开命令完全对照如下：

| 当前构建目标   | `%` 词干（`$*`） | 第一个依赖（`$<`） | 当前目标（`$@`） | 展开后的实际编译命令 |                                                          |
| -------------- | ------------------------------------------- | ------------------ | -------------------- | -------------------------------------------------------- |
| `main.o`     | `main`                                    | `main.c`         | `main.o`           | `gcc -g -O0 -Wall -Wextra -c main.c -o main.o`         |
| `math_ops.o` | `math_ops`                                | `math_ops.c`     | `math_ops.o`       | `gcc -g -O0 -Wall -Wextra -c math_ops.c -o math_ops.o` |
| `format.o`   | `format`                                  | `format.c`       | `format.o`         | `gcc -g -O0 -Wall -Wextra -c format.c -o format.o`     |

> **为什么模式规则里用 `$<`（第一个依赖）而不是 `$^`（全部依赖）？**
> 因为 `gcc -c` 一次只能编译那一个 `.c` 源文件。如果以后某条 `.o` 规则除了依赖 `math_ops.c` 还额外附带了头文件依赖 `math_ops.h`（即 `math_ops.o: math_ops.c math_ops.h`），用 `$^` 会把 `math_ops.h` 也塞进 `gcc -c` 命令行里导致报错，而 `$<` 永远只取排在第一位的 `math_ops.c`。

---

## 六、在容器里动手验证 5 种场景

进入本实验目录：

```bash
cd labs/01-build-systems/02-vars-and-pattern-rules
```

### 场景 1：默认简洁模式构建并运行

```bash
make
./calc
```

实测输出：

```text
CC  main.o
CC  math_ops.o
CC  format.o
LD  calc
[CALC] 6 + 7 = 13
[CALC] 6 * 7 = 42
```

### 场景 2：开启 `V=1` 检查展开后的完整命令行

```bash
make clean
make V=1
```

实测输出：

```text
RM  calc main.o math_ops.o format.o
CC  main.o
gcc -g -O0 -Wall -Wextra -c main.c -o main.o
CC  math_ops.o
gcc -g -O0 -Wall -Wextra -c math_ops.c -o math_ops.o
CC  format.o
gcc -g -O0 -Wall -Wextra -c format.c -o format.o
LD  calc
gcc -g -O0 -Wall -Wextra -o calc main.o math_ops.o format.o
```

每一条自动变量是否按预期展开成真实文件名，在 `V=1` 下一目了然。

### 场景 3：不改文件，通过命令行一键切换为 `clang` 编译器

```bash
make clean
make CC=clang V=1
```

实测输出：

```text
CC  main.o
clang -g -O0 -Wall -Wextra -c main.c -o main.o
CC  math_ops.o
clang -g -O0 -Wall -Wextra -c math_ops.c -o math_ops.o
CC  format.o
clang -g -O0 -Wall -Wextra -c format.c -o format.o
LD  calc
clang -g -O0 -Wall -Wextra -o calc main.o math_ops.o format.o
```

只传了一个参数，4 条编译与链接命令全部统一切换成了 `clang`。

### 场景 4：实测验证四种赋值符号（`Makefile.vars`）

使用 `-f` 参数指定运行 `Makefile.vars`：

```bash
make -f Makefile.vars
make -f Makefile.vars MODE=release
```

实测输出：

```text
IMMEDIATE (:=) => 100
RECURSIVE (=)  => 200
MODE (?=)      => debug
FLAGS (+=)     => -Wall -Wextra
```

第二次传入 `MODE=release` 后，`MODE (?=)` 输出变为 `release`。

### 场景 5：关键实验 —— 修改头文件 `math_ops.h` 会发生什么？

在实验 01 中，我们验证过 `touch math_ops.h && make` 会触发 `main.o` 和 `math_ops.o` 重编。现在用本节这版 Makefile 试一次：

```bash
touch math_ops.h
make
```

实测输出：

```text
make: Nothing to be done for 'all'.
```

**竟然完全没有重新编译！** 清理完产物后，我们来看清这个问题背后的原因：

```bash
make clean
```

---

## 七、当前这版 Makefile 的边界与隐患（引出实验 03）

把目前这版 Makefile 的能力与暴露出的新问题盘点清楚：

| 能力项                                                          | 当前状态                                                         |
| --------------------------------------------------------------- | ---------------------------------------------------------------- |
| 集中管理编译器与 `CFLAGS` 参数                                | ✅ 已支持                                                        |
| 用一条模式规则统管所有 `.c → .o` 编译                        | ✅ 已支持                                                        |
| 默认简洁输出与 `make V=1` 详细输出切换                        | ✅ 已支持                                                        |
| **修改 `.h` 头文件后自动重编受影响的 `.o`**           | ❌ **退化丢失了！**                                        |
| **源码与构建产物分目录存放（如 `src/` 与 `build/`）** | ❌ **尚未支持**（`.o` 仍混在源码目录里）                 |
| **修改 `CFLAGS` 参数后自动触发重编**                    | ❌ **尚未支持**（切换参数需先 `make clean` 或加 `-B`） |

**为什么修改 `math_ops.h` 不再触发重编？**
因为在实验 01 里，我们把头文件人肉写进了规则：`main.o: main.c math_ops.h format.h`；而在实验 02 里，我们为了消除重复，换成了通用模式规则 `%.o: %.c`——此时 `make` 眼里只剩下“`main.o` 依赖 `main.c`”，它压根不知道 `main.c` 内部还 `#include` 了哪些头文件！

一旦你在头文件里改了宏常量或给 `struct` 结构体新增了一个字段，却没有触发所有包含它的 `.c` 文件重编，程序不会报任何编译错误，但运行时会发生严重的 **内存字段错位**。

下一节（实验 03），我们就一次性把最关键的两个工程能力补齐：

1. 把源码放进 `src/` 和 `include/`，把所有构建产物关进独立的 `build/` 目录（顺带把 `patsubst`、后缀替换、`build` 目录创建的 `|` 仅顺序依赖与 `make -j` 并行安全彻底讲透）；
2. 亲手复现一次改头文件不重编导致的内存错位，并用 GCC 的 **`-MMD -MP` + `-include`** 让编译器自动帮 `make` 追踪所有多层嵌套头文件依赖。

---

## 八、本节速查与练习

### 语法与命令速查

| 语法 / 命令                          | 含义                                                  |
| ------------------------------------ | ----------------------------------------------------- |
| `VAR := value` / `VAR = value`   | 立即展开赋值 / 递归延迟展开赋值                       |
| `VAR ?= default` / `VAR += more` | 变量未定义时赋默认值 / 在末尾追加内容                 |
| `$(VAR)`                           | 引用命名变量                                          |
| `$@` / `$<` / `$^` / `$*`    | 目标名 / 第一个依赖 / 全部去重依赖 / `%` 匹配的词干 |
| `%.o: %.c`                         | 模式规则：按相同词干 `%` 将 `.c` 编译为 `.o`    |
| `@命令`                            | 执行该行命令但不在终端回显命令文本                    |
| `ifeq ($(V),1) ... else ... endif` | 条件分支判断                                          |
| `\`（行尾）                        | 将长行拆分为多行书写                                  |
| `make V=1`                         | 开启详细输出，显示完整编译与链接命令                  |
| `make CC=clang`                    | 从命令行临时覆盖 Makefile 中的变量                    |
| `make -f 文件名`                   | 指定读取非默认名称的 Makefile                         |

### 动手试试看

1. 在 [Makefile](Makefile) 中新增一个源文件：自己新建 `sub_ops.h` 和 `sub_ops.c` 实现减法，看看这次你只需要修改 `Makefile` 里的 **哪一行** 就能把它编进 `calc`？（对比实验 01 需要增加整段规则的写法，测完清理恢复。）
2. 执行 `make` 生成 `calc` 后，试试直接用 `gdb ./calc` 启动调试器，输入 `break add_int` → `run` → `list`，验证 `CFLAGS` 里的 `-g -O0` 已经让 GDB 能够直接定位到 `math_ops.c` 的源码行和参数值。
3. 打开 [Makefile.vars](Makefile.vars)，如果把第 13 行 `MODE ?= debug` 改成 `MODE := debug`，再运行 `make -f Makefile.vars MODE=release`，命令行传入的 `MODE=release` 还会生效吗？动手验证一下，印证“命令行参数优先级高于 Makefile 普通赋值”这条规则。

### 常见报错排查

| 报错信息                                                  | 原因                                                                                                                                                                 | 解决方法                                                                                  |
| --------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| `gcc: fatal error: no input files`                      | 模式规则里误把 `$<` 写成了未定义的变量名（如 `$SRC` —— 单字符外没加括号会被当成 `$S` + `RC`！） | 多字符变量务必加括号 `$(SRC)`，模式规则源文件用 `$<` |                                                                                           |
| `Makefile:10: *** missing endif.  Stop.`                | `ifeq` 条件块结尾漏写了 `endif`                                                                                                                                  | 检查每个 `ifeq` 都有配对的 `endif`（注意 `ifeq`/`else`/`endif` 前面不要加 Tab） |
| 切换 `make CC=aarch64-linux-gnu-gcc` 时链接报架构不兼容 | 目录里残留了上一次用 x86 `gcc` 编出来的 `.o` 文件                                                                                                                | 切换编译器或编译参数前先执行 `make clean`                                               |

---

## 下一步

接下来进入实验 03（构建目录分离、并行安全与自动头文件依赖），完成从入门级 Makefile 到规范 C 工程级 Makefile 的关键跨越。
