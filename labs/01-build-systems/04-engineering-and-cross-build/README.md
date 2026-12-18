# 实验 04：内置函数、多级目录、多模式隔离与交叉编译

> 🎯 **目标**：将单配置 Makefile 升级为支持多级源码子目录自动扫描（`wildcard`、`filter-out`、`$(@D)`）、四层标准变量拆分（`CPPFLAGS` / `CFLAGS` / `LDFLAGS` / `LDLIBS`）、Debug/Release/ASan 隔离输出与 `CROSS_COMPILE=` 交叉编译的完整单工程模板。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 30 分钟
>
> 📖 **前置要求**：[实验 03：构建目录分离、并行安全与自动头文件依赖](../03-out-of-tree-and-auto-deps/)

---

## 一、从实验 03 留下的四项短板出发

实验 03 已经解决了源码/产物分离与自动头文件依赖，但随着单个工程继续成长，很快会撞上四个新限制：

1. **每次新增 `.c` 文件都要手动去改 `SRCS` 列表**；
2. **源码按功能建了二级子目录（例如 `src/util/`）后，只建顶层 `build/` 目录会编译失败**；
3. **所有编译和链接选项全塞在 `CFLAGS` 里**，接入数学库 `-lm` 或开启 ASan、切换 Debug/Release 时既容易出错，还会互相覆盖同一个 `build/` 目录；
4. **缺少规范的交叉编译接口**，想同时保留本机 `x86_64` 与目标板 `aarch64` 的编译产物很不方便。

来看本实验的工程结构——注意 `src/` 下专门建了二级目录 `src/util/`，并且里面故意放了一个未完成的草稿文件 `experimental.c`：

```text
04-engineering-and-cross-build/
├── Makefile
├── include/
│   └── lab_utils.h          # 声明 str_to_upper()、fnv1a_checksum()、calc_rms()
└── src/
    ├── main.c               # 程序入口，展示架构、模式、assert、校验和与 RMS 结果
    └── util/
        ├── strutil.c        # 字符串转大写实现
        ├── checksum.c       # FNV-1a 校验和与调用 sqrt() 的均方根计算（需要链接 -lm）
        └── experimental.c   # 含 #error 的未完成草稿，用于演示 filter-out 精确剔除
```

### 先整体浏览本节的完整 [Makefile](Makefile)

```makefile
# 1. 工具链与交叉编译前缀（未传入时默认为空，即调用本机 gcc）
CROSS_COMPILE ?=
CC            := $(CROSS_COMPILE)gcc

# 2. 构建模式与按“架构-模式”隔离的输出根目录
BUILD    ?= debug
ARCH_TAG := $(if $(CROSS_COMPILE),$(patsubst %-,%,$(CROSS_COMPILE)),host)
OUT_DIR  := build/$(ARCH_TAG)-$(BUILD)

# 3. 四层标准构建变量：预处理 / 编译 / 链接选项 / 链接库
CPPFLAGS := -Iinclude -MMD -MP
CFLAGS   := -Wall -Wextra
LDFLAGS  :=
LDLIBS   := -lm

ifeq ($(BUILD),debug)
  CFLAGS   += -g -O0
else ifeq ($(BUILD),release)
  CPPFLAGS += -DNDEBUG
  CFLAGS   += -O2
else ifeq ($(BUILD),asan)
  CFLAGS   += -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS  += -fsanitize=address,undefined
else
  $(error Unsupported BUILD='$(BUILD)'. Expected: debug, release, or asan)
endif

# 4. 自动扫描多级源码目录，并剔除草稿文件 experimental.c
RAW_SRCS := $(wildcard src/*.c src/util/*.c)
SRCS     := $(filter-out src/util/experimental.c,$(RAW_SRCS))
OBJS     := $(patsubst src/%.c,$(OUT_DIR)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)
TARGET   := $(OUT_DIR)/app

# 5. 输出控制：默认简洁格式，make V=1 展开完整命令行
ifeq ($(V),1)
  Q :=
else
  Q := @
endif

# 6. 默认目标
all: $(TARGET)

# 7. 链接规则：$(LDLIBS) 必须排在 $(OBJS) 之后
$(TARGET): $(OBJS)
	@mkdir -p $(@D)
	@echo "LD  $@"
	$(Q)$(CC) $(LDFLAGS) $(OBJS) $(LDLIBS) -o $@

# 8. 模式规则：用 $(@D) 自动创建多级父目录（例如 build/host-debug/util）
$(OUT_DIR)/%.o: src/%.c
	@mkdir -p $(@D)
	@echo "CC  $@"
	$(Q)$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

-include $(DEPS)

clean:
	@echo "RM  build/"
	$(Q)rm -rf build

help:
	@echo "Usage:"
	@echo "  make                                   # host debug build (-g -O0)"
	@echo "  make BUILD=release                     # optimized build (-O2 -DNDEBUG)"
	@echo "  make BUILD=asan                        # AddressSanitizer + UBSan build"
	@echo "  make CROSS_COMPILE=aarch64-linux-gnu-  # ARM64 cross-compile"
	@echo "  make V=1                               # print full commands"
	@echo "  make clean                             # remove all build/ outputs"

.PHONY: all clean help
```

整份 Makefile 的模块分工如下：

| 模块            | 对应变量/规则                                                                 | 新增的核心能力                                                           |
| --------------- | ----------------------------------------------------------------------------- | ------------------------------------------------------------------------ |
| ① 工具链配置   | `CROSS_COMPILE`、`CC`                                                     | 嵌入式标准的交叉编译前缀切换                                             |
| ② 隔离输出目录 | `BUILD`、`ARCH_TAG`、`OUT_DIR`                                          | 用 `$(if ...)` 与 `$(patsubst ...)` 自动拼接 `build/<arch>-<mode>` |
| ③ 四层构建变量 | `CPPFLAGS`/`CFLAGS`/`LDFLAGS`/`LDLIBS` + `else ifeq` + `$(error)` | 预处理/编译/链接/库各司其职，多模式切换与非法参数拦截                    |
| ④ 多级源码扫描 | `$(wildcard ...)`、`$(filter-out ...)`                                    | 自动收集多级目录下的 `.c` 文件并剔除指定文件                           |
| ⑤ 多级目录创建 | `@mkdir -p $(@D)`                                                           | 按每个目标文件的实际路径自动创建任意深度的父目录                         |
| ⑥ 帮助入口     | `help` 伪目标                                                               | 团队协作惯例：`make help` 一眼看清所有构建选项                         |

下面把每一个新语法逐一展开讲透。

---

## 二、自动扫描与多级目录：`wildcard`、`filter-out` 与 `$(@D)`

### 2.1 `$(wildcard ...)`：让 Make 自动去磁盘上找源文件

```makefile
RAW_SRCS := $(wildcard src/*.c src/util/*.c)
```

在 Makefile 中，直接在变量赋值里写 `SRCS := src/*.c` **不会** 自动展开成文件名列表，它存下来的只是字面字符串 `"src/*.c"`。必须调用内置函数 **`$(wildcard 通配模式...)`**，Make 才会去磁盘上匹配真实存在的文件。

在本实验目录中，`$(wildcard src/*.c src/util/*.c)` 展开后的具体结果是：

```text
src/main.c src/util/checksum.c src/util/experimental.c src/util/strutil.c
```

**注意 `wildcard` 的两个常见细节**：

1. **`wildcard` 不会自动递归子目录**：如果只写 `$(wildcard src/*.c)`，它只能找到 `src/main.c`，完全看不到 `src/util/` 里面的文件，因此必须把各层目录模式都列出来（`src/*.c src/util/*.c`）。
2. **`wildcard` 属于目录扫描**：以后往 `src/util/` 里放进一个新的 `crc32.c`，不需要改 Makefile 就会自动参与编译；但相反，如果目录里混进了测试草稿文件（如本例中的 `experimental.c`），也会被一并扫进来——这就需要紧接着用 `filter-out` 把它剔除。

---

### 2.2 `$(filter-out ...)`：从文件列表中精确剔除项

```makefile
SRCS := $(filter-out src/util/experimental.c,$(RAW_SRCS))
```

`filter-out` 的语法与它的反义函数 `filter` 对照着记忆非常清楚：

| 内置函数       | 语法                                 | 作用                                            |
| -------------- | ------------------------------------ | ----------------------------------------------- |
| `filter-out` | `$(filter-out 剔除模式...,原列表)` | **剔除** 所有匹配模式的单词，保留其余单词 |
| `filter`     | `$(filter 保留模式...,原列表)`     | **仅保留** 匹配模式的单词，剔除其余单词   |

我们刻意在 [src/util/experimental.c](src/util/experimental.c) 里写了一行 `#error` 预处理器指令：只要它没有被 `filter-out` 过滤掉，编译就会立刻报错。经过 `filter-out` 过滤后，`SRCS` 展开为干净的三个文件：

```text
src/main.c src/util/checksum.c src/util/strutil.c
```

再经过实验 03 已经学过的 `patsubst` 与后缀替换（以默认 `OUT_DIR = build/host-debug` 为例），整条路径推导流水线如下：

```mermaid
flowchart TD
    W["wildcard src/*.c src/util/*.c"] --> RAW["RAW_SRCS: main.c, checksum.c, experimental.c, strutil.c"]
    RAW -->|"filter-out 剔除 experimental.c"| SRC["SRCS: src/main.c, src/util/checksum.c, src/util/strutil.c"]
    SRC -->|"patsubst src/%.c -> build/host-debug/%.o"| OBJ["OBJS: build/host-debug/main.o, build/host-debug/util/checksum.o, build/host-debug/util/strutil.o"]
    OBJ -->|":.o=.d"| DEP["DEPS: 对应的 3 个 .d 依赖文件"]

    style RAW fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style SRC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style OBJ fill:#fef3c7,stroke:#d97706,color:#78350f
    style DEP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

注意 `patsubst` 中 `%` 的一个强大特性：**`%` 可以匹配包含斜杠 `/` 的子路径！**
对于 `src/util/checksum.c`，模式 `src/%.c` 捕获到的词干 `%` 就是 `util/checksum`，代入 `$(OUT_DIR)/%.o` 后自然得到 `build/host-debug/util/checksum.o`，完整保留了源码的子目录层次。

---

### 2.3 为什么实验 03 的 `| $(BUILD)` 不够用了？—— 认识 `$(@D)`

现在看 `OBJS` 里的第二个文件：`build/host-debug/util/checksum.o`。

如果还沿用实验 03 的做法——只写一条创建顶层目录的规则 `mkdir -p build/host-debug`——当 `gcc -c src/util/checksum.c -o build/host-debug/util/checksum.o` 执行时，`build/host-debug/util/` 这个二级目录并不存在，GCC 会立刻报错 `No such file or directory`！

为了不手工为每一个子目录单独写 `mkdir` 规则，Make 提供了自动变量的 **目录提取变体 `$(@D)`** 和 **文件名提取变体 `$(@F)`**：

| 自动变量                                                                                | 含义                                  | 当 `$@ = build/host-debug/main.o` | 当 `$@ = build/host-debug/util/checksum.o` |                                      |
| --------------------------------------------------------------------------------------- | ------------------------------------- | ---------------------------------------------------------------------------------- | ------------------------------------ |
| `$@`                                                                                  | 完整目标路径                          | `build/host-debug/main.o`                                                        | `build/host-debug/util/checksum.o` |
| `$(@D)` | 目标的 **目录部分**（Directory，等价于 `$(dir $@)` 去掉末尾 `/`） | `build/host-debug`                  | `build/host-debug/util`                                                          |                                      |
| `$(@F)`                                                                               | 目标的 **纯文件名部分**（File） | `main.o`                                                                         | `checksum.o`                       |

因此，把模式规则写成：

```makefile
$(OUT_DIR)/%.o: src/%.c
	@mkdir -p $(@D)
	@echo "CC  $@"
	$(Q)$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
```

执行时：

- 编译 `build/host-debug/main.o` 前，自动执行 `mkdir -p build/host-debug`；
- 编译 `build/host-debug/util/checksum.o` 前，自动执行 `mkdir -p build/host-debug/util`；
- 以后即使新增 5 层深的目录 `src/a/b/c/d/foo.c`，`mkdir -p $(@D)` 也会一次性把各级父目录建齐；并且由于命令前没有把目录写成普通依赖，绝不会像实验 03 讨论的那样因目录 `mtime` 刷新而误触发重编。

---

## 三、四层标准构建变量：`CPPFLAGS` / `CFLAGS` / `LDFLAGS` / `LDLIBS`

在前三节里，我们把 `-Iinclude`、`-MMD -MP`、`-g -O0` 全部揉在 `CFLAGS` 里，链接时又把 `$(CFLAGS)` 传给了链接命令。工程稍微规范一点后，GNU Make 和绝大多数 Linux 开源项目都会把构建参数明确拆为四层：

| 变量名       | 全称与归属阶段                                           | 应该放什么                                                                                                              | 本实验中的取值                                        |
| ------------ | -------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------- |
| `CPPFLAGS` | **C PreProcessor Flags**（预处理阶段）             | 头文件路径 `-I`、宏定义 `-D`、依赖生成 `-MMD -MP`（注意：**不是** C++ 参数，C++ 编译参数叫 `CXXFLAGS`！） | `-Iinclude -MMD -MP`（Release 时追加 `-DNDEBUG`） |
| `CFLAGS`   | **C Compiler Flags**（C 编译阶段）                 | 警告 `-Wall -Wextra`、优化 `-O0/-O2`、调试 `-g`、Sanitizer 编译插桩                                               | `-Wall -Wextra` + 模式参数                          |
| `LDFLAGS`  | **Linker Flags**（链接器选项，放 `.o` 之前）     | 库搜索路径 `-L/path`、链接器控制选项 `-Wl,...`、Sanitizer 运行时链接开关                                            | ASan 时为 `-fsanitize=address,undefined`            |
| `LDLIBS`   | **Linker Libraries**（要链接的库，放 `.o` 之后） | 具体库名 `-lm`、`-lpthread`、`-lrt`                                                                               | `-lm`                                               |

四层变量在“编译”与“链接”两个阶段各走各的通道，泾渭分明：

```mermaid
flowchart LR
    subgraph COMP["编译阶段: .c -> .o"]
        P1["CPPFLAGS (-I / -D / -MMD -MP)"] --> CCMD["gcc $(CPPFLAGS) $(CFLAGS) -c src.c -o obj.o"]
        P2["CFLAGS (-Wall / -g / -O)"] --> CCMD
    end

    subgraph LINK["链接阶段: .o -> app"]
        P3["LDFLAGS (-L / -fsanitize)"] --> LCMD["gcc $(LDFLAGS) $(OBJS) $(LDLIBS) -o app"]
        OBJS["$(OBJS) 目标文件列表"] --> LCMD
        P4["LDLIBS (-lm / -lpthread)"] --> LCMD
    end

    CCMD --> OBJS

    style P1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style P2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style P3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style P4 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 为什么要把 `LDLIBS`（`-lm`）单独拆出来，并且一定要放在 `$(OBJS)` 后面？

在 [src/util/checksum.c](src/util/checksum.c) 里，我们调用了 `<math.h>` 的 `sqrt()` 函数。在 Linux 的 glibc 体系里，数学库 `libm` 独立于默认链接的 `libc`，所以链接时必须传入 `-lm`。

看下面两种链接顺序的差别：

- **正确顺序**（`$(OBJS)` 在前，`$(LDLIBS)` 在后）：

  ```bash
  gcc build/host-debug/util/checksum.o ... -lm -o build/host-debug/app
  ```

  链接器先读到 `checksum.o`，记下“需要未定义符号 `sqrt`”；接着扫描到 `-lm`（`libm`），立刻找到 `sqrt` 并完成解析。
- **错误顺序**（如果把 `-lm` 错放进 `LDFLAGS`，跑到了 `$(OBJS)` 前面）：

  ```bash
  gcc -lm build/host-debug/util/checksum.o ... -o build/host-debug/app
  ```

  链接器从左到右扫描时，先碰到 `-lm` 时还没有任何 `.o` 需要数学函数，于是直接跳过；后面读到 `checksum.o` 需要 `sqrt` 时已经不再回头扫描 `-lm`，直接报错 `undefined reference to 'sqrt'`！

这就是为什么 GNU 规范严格区分 `LDFLAGS`（放前面）和 `LDLIBS`（放后面）。下一节实验 05 在讲多静态库依赖时，我们还会深入剖析链接器的这一单趟扫描机制。

---

## 四、多模式隔离构建（`BUILD=debug|release|asan`）与 `$(error ...)` 防呆

```makefile
BUILD ?= debug
...
ifeq ($(BUILD),debug)
  CFLAGS   += -g -O0
else ifeq ($(BUILD),release)
  CPPFLAGS += -DNDEBUG
  CFLAGS   += -O2
else ifeq ($(BUILD),asan)
  CFLAGS   += -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS  += -fsanitize=address,undefined
else
  $(error Unsupported BUILD='$(BUILD)'. Expected: debug, release, or asan)
endif
```

### 4.1 三种构建模式分别干了什么？

| 模式                    | 开启的关键参数                                                                                                   | 典型行为与实测产物大小                                                                                                                                                                                                                                              |
| ----------------------- | ---------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `BUILD=debug`（默认） | `CFLAGS += -g -O0`                                                                                             | 保留完整 DWARF 调试信息、关闭优化、`assert()` 有效；实测 `20K`                                                                                                                                                                                                  |
| `BUILD=release`       | `CPPFLAGS += -DNDEBUGCFLAGS += -O2`                                                                            | 开启二级性能优化；预处理器定义宏 `NDEBUG`，使 `<assert.h>` 中的所有 `assert(...)` 被直接移除（不占运行期开销）；实测 `16K`                                                                                                                                  |
| `BUILD=asan`          | `CFLAGS += -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointerLDFLAGS += -fsanitize=address,undefined` | 编译阶段插入越界/释放后使用（ASan）和未定义行为（UBSan）检测代码，`-fno-omit-frame-pointer` 保留栈帧指针以便打印完整报错调用栈；**链接阶段同样必须加 `-fsanitize=...`** 来链入运行时检测库，否则会报 `undefined reference to __asan_init`；实测 `36K` |

### 4.2 `else ifeq` 与 `$(error ...)` 防呆校验

- `else ifeq (a,b)` 用来串起多路分支（等价于 C 语言的 `else if`）。
- **`$(error 提示文本)`** 是 Make 内置的诊断函数：一旦 Make 解析到它，会立刻打印文件名、行号与自定义提示，并以非零退出码终止构建。

假设有人手误把 `release` 拼成了 `relese`：

```bash
make BUILD=relese
```

Make 会立刻在解析阶段拦截，而不会用空参数悄悄编出一个“既不是 debug 也不是 release”的残次品：

```text
Makefile:25: *** Unsupported BUILD='relese'. Expected: debug, release, or asan.  Stop.
```

---

## 五、嵌入式标准交叉编译接口：`CROSS_COMPILE=` 与 `$(if ...)` 逐层拆解

来看这份 Makefile 最顶部极具工程复用价值的三行：

```makefile
CROSS_COMPILE ?=
CC            := $(CROSS_COMPILE)gcc

BUILD         ?= debug
ARCH_TAG      := $(if $(CROSS_COMPILE),$(patsubst %-,%,$(CROSS_COMPILE)),host)
OUT_DIR       := build/$(ARCH_TAG)-$(BUILD)
```

第 5 行嵌套了两个内置函数，我们由外向内一层层剥开看。

### 5.1 先看外层：`$(if 条件,条件为真时的值,条件为假时的值)`

Make 里的 `if` 函数和 C 语言的布尔判断不同，它的真假判定非常简单：

- **条件展开后为空字符串（或纯空白）** → 视为 **假**，返回第 3 个参数；
- **条件展开后包含任意非空字符** → 视为 **真**，返回第 2 个参数。

### 5.2 再看内层：`$(patsubst %-,%,$(CROSS_COMPILE))`

当你传入 ARM64 交叉编译前缀 `CROSS_COMPILE=aarch64-linux-gnu-` 时，末尾带了一个连字符 `-`（这样 `$(CROSS_COMPILE)gcc` 才能直接拼出 `aarch64-linux-gnu-gcc`）。

如果直接拿它拼输出目录名 `build/$(CROSS_COMPILE)-$(BUILD)`，会出现难看的双连字符 `build/aarch64-linux-gnu--debug`！

用 `$(patsubst %-,%,aarch64-linux-gnu-)` 匹配末尾的 `-` 并替换成去掉 `-` 后的词干 `%`，就能干干净净地得到 `aarch64-linux-gnu`！

### 5.3 两种调用场景下的完整展开对照

| 调用命令                                                | `CROSS_COMPILE`      | `CC` 展开结果           | `ARCH_TAG` 展开结果 | `OUT_DIR` 最终路径                |
| ------------------------------------------------------- | ---------------------- | ------------------------- | --------------------- | ----------------------------------- |
| `make`                                                | `""`（空）           | `gcc`                   | `host`              | `build/host-debug`                |
| `make BUILD=release`                                  | `""`（空）           | `gcc`                   | `host`              | `build/host-release`              |
| `make CROSS_COMPILE=aarch64-linux-gnu-`               | `aarch64-linux-gnu-` | `aarch64-linux-gnu-gcc` | `aarch64-linux-gnu` | `build/aarch64-linux-gnu-debug`   |
| `make CROSS_COMPILE=aarch64-linux-gnu- BUILD=release` | `aarch64-linux-gnu-` | `aarch64-linux-gnu-gcc` | `aarch64-linux-gnu` | `build/aarch64-linux-gnu-release` |

所有模式与架构的构建产物全部并存在 `build/` 下各自独立的“房间”里，互不干扰：

```mermaid
flowchart TD
    B["build/"] --> D1["host-debug/ (x86_64 -g -O0)"]
    B --> D2["host-release/ (x86_64 -O2 -DNDEBUG)"]
    B --> D3["host-asan/ (x86_64 ASan+UBSan)"]
    B --> D4["aarch64-linux-gnu-debug/ (ARM64 -g -O0)"]
    B --> D5["aarch64-linux-gnu-release/ (ARM64 -O2)"]

    D1 --> S1["app, main.o, util/checksum.o, util/strutil.o"]
    D4 --> S4["app (ARM64), main.o, util/checksum.o, util/strutil.o"]

    style B fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style D1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style D2 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style D3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style D4 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style D5 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

这种用 `CROSS_COMPILE=` 作为前缀的约定，与 Linux 内核、U-Boot、BusyBox 等嵌入式工程完全一致——学会之后，无论面对 ARM64、ARM32（`arm-linux-gnueabihf-`）还是 RISC-V（`riscv64-linux-gnu-`），用法完全相同。

---

## 六、在容器里动手验证 7 个场景

进入本实验目录：

```bash
cd labs/01-build-systems/04-engineering-and-cross-build
```

### 场景 1：先看一眼团队友好的 `make help`

```bash
make help
```

实测输出：

```text
Usage:
  make                                   # host debug build (-g -O0)
  make BUILD=release                     # optimized build (-O2 -DNDEBUG)
  make BUILD=asan                        # AddressSanitizer + UBSan build
  make CROSS_COMPILE=aarch64-linux-gnu-  # ARM64 cross-compile
  make V=1                               # print full commands
  make clean                             # remove all build/ outputs
```

### 场景 2：依次编译并运行 Debug、Release、ASan 三套本机版本

```bash
make && ./build/host-debug/app
make BUILD=release && ./build/host-release/app
make BUILD=asan && ./build/host-asan/app
```

实测运行输出对比：

```text
# build/host-debug/app
Arch     : x86_64
Mode     : debug/asan (assert enabled)
Upper    : LINUX-SYS-LAB-V2 (changed 12 chars)
Checksum : 0xa6bc3572
RMS      : 4.6368

# build/host-release/app
Arch     : x86_64
Mode     : release (NDEBUG defined)
Upper    : LINUX-SYS-LAB-V2 (changed 12 chars)
Checksum : 0xa6bc3572
RMS      : 4.6368
```

可以看到三套构建都能干净通过（且 `experimental.c` 中的 `#error` 未被触发），`sqrt()` 经 `-lm` 链接后正确算出 `RMS : 4.6368`。

### 场景 3：对比三种构建模式的二进制体积

```bash
ls -lh build/host-debug/app build/host-release/app build/host-asan/app
```

实测输出：

```text
-rwxr-xr-x 1 root root 36K ... build/host-asan/app
-rwxr-xr-x 1 root root 20K ... build/host-debug/app
-rwxr-xr-x 1 root root 16K ... build/host-release/app
```

Release 最小（16K），Debug 多出调试符号信息（20K），ASan 因插入内存检测桩代码与元数据最大（36K）。

### 场景 4：触发 `$(error ...)` 防呆报错

```bash
make BUILD=relese
```

实测输出：

```text
Makefile:25: *** Unsupported BUILD='relese'. Expected: debug, release, or asan.  Stop.
```

### 场景 5：一键交叉编译 ARM64（Debug 与 Release + `V=1`）

```bash
make CROSS_COMPILE=aarch64-linux-gnu-
file build/aarch64-linux-gnu-debug/app
make CROSS_COMPILE=aarch64-linux-gnu- BUILD=release V=1
```

实测输出（节选）：

```text
CC  build/aarch64-linux-gnu-debug/main.o
CC  build/aarch64-linux-gnu-debug/util/checksum.o
CC  build/aarch64-linux-gnu-debug/util/strutil.o
LD  build/aarch64-linux-gnu-debug/app
build/aarch64-linux-gnu-debug/app: ELF 64-bit LSB pie executable, ARM aarch64, ...
```

在 `V=1` 下可以看到精确展开的交叉编译命令与四层参数落位：

```text
aarch64-linux-gnu-gcc -Iinclude -MMD -MP -DNDEBUG -Wall -Wextra -O2 -c src/util/checksum.c -o build/aarch64-linux-gnu-release/util/checksum.o
...
aarch64-linux-gnu-gcc  build/aarch64-linux-gnu-release/main.o build/aarch64-linux-gnu-release/util/checksum.o build/aarch64-linux-gnu-release/util/strutil.o -lm -o build/aarch64-linux-gnu-release/app
```

### 场景 6：检视 `build/` 下自动生成的隔离镜像目录树

```bash
find build -maxdepth 3 | sort
```

可以看到 `build/` 下并存了 5 套完全隔离的输出目录，且每个目录内部都通过 `@mkdir -p $(@D)` 自动镜像出了 `util/` 二级子目录。

### 场景 7：一键清理所有架构与模式产物

```bash
make clean
```

---

## 七、单工程模板的天花板

到这里，这套模板对于 **单个独立可执行程序** 已经相当完备。但把视角放大到真实团队项目，很快会遇到三类新问题：

| 场景需求                                                                                              | 当前模板状态                                                            |
| ----------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------- |
| 自动扫描多级源码目录、剔除指定文件并自动建镜像目录                                                    | ✅ 已支持                                                               |
| 预处理/编译/链接/库四层参数规范分离                                                                   | ✅ 已支持                                                               |
| Debug / Release / ASan 隔离并存与参数防呆                                                             | ✅ 已支持                                                               |
| `CROSS_COMPILE=` 交叉编译与 `make help`                                                           | ✅ 已支持                                                               |
| **把公共能力打包为独立的静态库 `.a` 供多个程序复用**                                          | ❌ **尚未支持**（目前 `util/*.c` 只能混编进这一个程序）         |
| **将大型项目拆分为多个独立子模块（如 `libs/core`、`libs/codec`、`app`）各自维护构建规则** | ❌ **尚未支持**（所有模块继续堆在顶层同一份 Makefile 会膨胀失控） |
| **处理“主程序 → 业务库 → 基础库”多层静态库之间的依赖与链接顺序**                            | ❌ **尚未支持**                                                   |

下一节 [实验 05：静态库、多模块工程与链接顺序排障](../05-multi-dir-and-link-order/)，就围绕这三个真实需求展开：学会用 `ar rcs` 封装静态库，对比 **非递归 Make（`include module.mk`）** 与 **递归 Make（`$(MAKE) -C`）** 两种多目录组织架构（并顺带对照 Linux 内核 Kbuild 的工作思路），最后亲手复现并吃透静态库链接顺序报错。

---

## 八、本节速查与练习

### 语法与函数速查

| 语法 / 函数                                           | 作用                                                                 |
| ----------------------------------------------------- | -------------------------------------------------------------------- |
| `$(wildcard src/*.c src/util/*.c)`                  | 扫描磁盘上匹配通配符的真实文件列表（不自动递归深层目录）             |
| `$(filter-out 模式,列表)` / `$(filter 模式,列表)` | 从列表中剔除匹配项 / 仅保留匹配项                                    |
| `$(if 条件,真值,假值)`                              | 条件非空返回真值，为空返回假值                                       |
| `$(error 提示文本)`                                 | 立即报错并终止 Make                                                  |
| `$(@D)` / `$(@F)`                                 | 提取当前目标的父目录路径 / 纯文件名                                  |
| `CPPFLAGS` / `CFLAGS` / `LDFLAGS` / `LDLIBS`  | 预处理选项 / C 编译选项 / 链接器选项 / 链接库（放 `$(OBJS)` 之后） |
| `CROSS_COMPILE=aarch64-linux-gnu-`                  | 嵌入式标准交叉编译前缀                                               |

### 动手试试看

1. 把 [Makefile](Makefile) 第 49 行的 `$(LDLIBS)` 临时挪到 `$(OBJS)` 前面（变成 `$(CC) $(LDFLAGS) $(LDLIBS) $(OBJS) -o $@`），执行 `make clean && make`，观察链接器报出的 `undefined reference to 'sqrt'` 错误（测完改回原位）。
2. 把 [Makefile](Makefile) 第 23 行的 `LDFLAGS += -fsanitize=address,undefined` 临时注释掉，运行 `make clean && make BUILD=asan`，看看只加编译参数不加链接参数时的真实报错（测完恢复）。
3. 把 [src/main.c](src/main.c) 中的 `assert(msg[0] != '\0');` 临时改为必定失败的 `assert(msg[0] == '\0');`，分别编译运行 `build/host-debug/app` 与 `build/host-release/app`，亲眼验证 `-DNDEBUG` 在 Release 模式下关闭了断言（测完用 `git checkout -- src/main.c && make clean` 还原）。

### 常见报错排查

| 报错信息                                             | 原因                                                                                                                         | 解决方法                                                         |
| ---------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------- |
| `undefined reference to 'sqrt'`                    | 未链接 `-lm`，或把 `-lm` 放到了 `$(OBJS)` 之前 | 将 `-lm` 放在 `LDLIBS` 中，并确保链接命令为 `$(OBJS) $(LDLIBS)` |                                                                  |
| `undefined reference to '__asan_init'`             | `BUILD=asan` 仅给 `CFLAGS` 加了 `-fsanitize=address`，漏了 `LDFLAGS`                                                 | 确保 `LDFLAGS` 同样包含 `-fsanitize=address,undefined`       |
| `aarch64-linux-gnu-gcc: No such file or directory` | `CROSS_COMPILE` 末尾漏了连字符 `-`（如写成了 `aarch64-linux-gnu`），或未安装对应工具链                                 | 检查前缀末尾带 `-`，即 `CROSS_COMPILE=aarch64-linux-gnu-`    |
| `#error "experimental.c should be excluded..."`    | `filter-out` 路径拼写与 `RAW_SRCS` 中实际路径不完全一致                                                                  | 核对 `filter-out` 中的路径格式与 `wildcard` 展开结果完全一致 |

---

## 下一步

继续进入实验 05（静态库、多模块工程与链接顺序排障），完成 Makefile 上篇的最后一公里。
