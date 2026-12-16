# 实验 01：Makefile 核心基础 —— 规则、增量构建与变量展开时机

> 🎯 **目标**：看懂并写出规范的多文件 Makefile，理解时间戳增量判断、自动变量、模式规则、`.PHONY` 伪目标，以及 `=` 与 `:=` 两种赋值方式的本质区别。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 15 分钟
>
> 📖 **前置要求**：无

---

## 1. 先把多文件项目跑起来

本实验包含三个模块：
- [math_ops.h](math_ops.h) / [math_ops.c](math_ops.c)：提供 `add_int()` 和 `mul_int()`；
- [format.h](format.h) / [format.c](format.c)：提供统一输出格式 `print_result()`；
- [main.c](main.c)：调用上述两个模块并打印结果。

在 **开发容器（Host）** 中进入实验目录并执行 `make`：

```bash
cd labs/01-build-systems/01-makefile-basics
make
./calc
```

实际输出：

```text
cc -g -O0 -Wall -Wextra -c main.c -o main.o
cc -g -O0 -Wall -Wextra -c math_ops.c -o math_ops.o
cc -g -O0 -Wall -Wextra -c format.c -o format.o
cc -g -O0 -Wall -Wextra -o calc main.o math_ops.o format.o
[CALC] 6 + 7 = 13
[CALC] 6 * 7 = 42
```

> 细心观察第一列：Makefile 里明明写了 `CC ?= gcc`，为什么实际执行的是 `cc`？
> 因为 GNU Make 内置了隐含变量 `CC = cc`，`?=` 只在变量 **尚未定义** 时才生效，所以保留了内置的 `cc`（Ubuntu 上 `/usr/bin/cc` 软链接到 `gcc`）。如果显式传 `make CC=clang`，则会立刻切换成 `clang`。

---

## 2. 拆解一份标准多文件 Makefile

打开 [Makefile](Makefile)，核心只有四段：

```makefile
CC     ?= gcc
CFLAGS := -g -O0 -Wall -Wextra

TARGET := calc
OBJS   := main.o math_ops.o format.o

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJS)

.PHONY: all clean
```

### ① 规则骨架与依赖树

每条规则都遵循固定格式（命令行前 **必须是 Tab 键**，不能用空格代替）：

```text
目标 (target): 依赖 (prerequisites)
<TAB>要执行的命令 (recipe)
```

Make 从第一条规则 `all` 出发，自动构建出一棵依赖树，再自底向上执行：

```text
         all
          │
          ▼
        calc  ◄─── 链接：gcc -o calc main.o math_ops.o format.o
      /  │  \
     ▼   ▼   ▼
main.o math_ops.o format.o  ◄─── 模式规则 %.o: %.c 各自独立编译
  │       │          │
  ▼       ▼          ▼
main.c math_ops.c format.c
```

### ② 三个最常用的自动变量

| 变量 | 含义 | 在本例中的展开值 |
|---|---|---|
| `$@` | 当前规则的 **目标名** | `calc` 或 `main.o` |
| `$<` | 当前规则的 **第一个依赖** | `main.c`、`math_ops.c` 等 |
| `$^` | 当前规则的 **全部依赖（去重）** | `main.o math_ops.o format.o` |

借助自动变量与模式规则 `%.o: %.c`，以后新增 20 个 `.c` 文件也不需要重复写 20 条编译规则，只需把名字加入 `OBJS` 即可。

---

## 3. 观察增量构建与 `.PHONY` 陷阱

### ① 增量构建：只重编改动过的文件

连续执行两次 `make`，第二次会提示 `Nothing to be done for 'all'`。现在只刷新 `math_ops.c` 的修改时间，再运行 `make`：

```bash
touch math_ops.c
make
```

实际输出：

```text
cc -g -O0 -Wall -Wextra -c math_ops.c -o math_ops.o
cc -g -O0 -Wall -Wextra -o calc main.o math_ops.o format.o
```

Make 比较每个目标与依赖文件的修改时间戳（`mtime`）：
- `main.o`、`format.o` 比各自 `.c` 新 → 直接跳过；
- `math_ops.c` 比 `math_ops.o` 新 → 仅重新编译 `math_ops.o`；
- `math_ops.o` 更新后比 `calc` 新 → 重新链接 `calc`。

### ② 为什么必须写 `.PHONY: all clean`？

Make 默认把每个目标都当成 **磁盘上的同名文件**。假设有人不小心在目录里创建了一个名为 `clean` 的普通文件，如果 Makefile 里没写 `.PHONY: clean`，运行 `make clean` 时 Make 会看到“文件 `clean` 已存在且没有依赖”，直接输出 `make: 'clean' is up to date.` 而拒绝删除产物。

加上 `.PHONY: all clean` 就是告诉 Make：它们只是动作名称，不要去硬盘上检查同名文件。

---

## 4. 关键进阶：四种赋值运算符的展开时机陷阱

真实工程里经常因为混用 `=` 和 `:=` 踩坑。本实验提供了专门的演示文件 [Makefile.vars](Makefile.vars)：

```makefile
BASE := hello
RECURSIVE = $(BASE) world    # =  递归展开：只保存公式，使用瞬间才求值
IMMEDIATE := $(BASE) world   # := 立即展开：定义这一行时立刻求值
BASE := hi

MODE ?= debug                # ?= 条件赋值：未定义时才生效
FLAGS := -Wall
FLAGS += -Wextra             # += 追加赋值
```

运行它观察输出：

```bash
make -f Makefile.vars
make -f Makefile.vars MODE=release
```

实际输出：

```text
RECURSIVE (=)  => hi world
IMMEDIATE (:=) => hello world
MODE (?=)      => debug
FLAGS (+=)     => -Wall -Wextra
```

传入 `MODE=release` 后：

```text
RECURSIVE (=)  => hi world
IMMEDIATE (:=) => hello world
MODE (?=)      => release
FLAGS (+=)     => -Wall -Wextra
```

**工程习惯**：
- 普通变量优先用 **`:=`**（立即展开）：所见即所得，且不会在变量里包含 `$(shell ...)` 时被反复执行多次拖慢构建；
- 允许外部覆盖的开关（如 `BUILD ?= debug`）用 **`?=`**；
- 确实需要“延迟引用后面才定义的变量”时，再使用 **`=`**。

---

## 5. 📝 本节命令与语法小结

| 语法 / 命令 | 作用 |
|---|---|
| `make` / `make clean` | 执行默认目标 / 执行指定伪目标 |
| `make -f Makefile.vars` | 指定非默认名称的 Makefile 文件 |
| `make MODE=release` | 命令行覆盖 Makefile 里的变量 |
| `:=` / `=` / `?=` / `+=` | 立即展开 / 递归展开 / 未定义时赋值 / 追加 |
| `$@` / `$<` / `$^` | 目标名 / 第一个依赖 / 全部依赖（去重） |
| `%.o: %.c` | 通配模式规则，把同类 `.c` 编译成 `.o` |
| `.PHONY: all clean` | 声明伪目标，防止与同名文件冲突 |

---

## 6. 🧪 动手试试看

1. 运行 `make CC=clang clean all`，观察编译器是否切换成了 `clang`。
2. 临时注释掉 [Makefile](Makefile) 最后一行 `.PHONY: all clean`，然后执行 `touch clean && make clean`，观察现象；测试完执行 `rm -f clean` 并恢复 `.PHONY`。
3. 思考：现在改一下 [math_ops.h](math_ops.h)（比如 `touch math_ops.h`），再运行 `make`，会重新编译吗？为什么？（下一节将彻底解决这个问题。）

---

## 7. 🚧 常见错误

| 现象 | 原因 | 解决方法 |
|---|---|---|
| `Makefile:12: *** missing separator. Stop.` | 命令行缩进用了空格而非 Tab 键 | 将规则命令行的缩进改为真实 Tab（`\t`） |
| `make: 'clean' is up to date.` | 目录里存在名为 `clean` 的文件，且未声明 `.PHONY` | 在 Makefile 中添加 `.PHONY: clean` |
| `make CC=gcc` 改不掉变量 | Makefile 里用 `override` 或变量名拼写不一致 | 普通命令行参数可覆盖 `=`/`:=`/`?=`，核对变量名大小写 |

---

## 下一步

你在上面第 3 道思考题里应该已经发现：只写 `%.o: %.c` 时，修改 `.h` 头文件 **不会触发重编**。下一节进入 [实验 02：自动头文件依赖、目录分离与并行安全](../02-makefile-deps-layout/)，亲眼复现这个坑导致的内存错位，并用工程级写法根治它。
