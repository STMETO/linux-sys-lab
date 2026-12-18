# 实验 03：构建目录分离、并行安全与自动头文件依赖

> 🎯 **目标**：将源码与构建产物彻底分离到 `src/`、`include/` 与 `build/` 目录，掌握 `patsubst` 路径替换、后缀替换、`|` 仅顺序依赖（Order-Only）与 `make -j` 并行机制；亲手复现头文件改动未重编引发的结构体内存错位，并彻底吃透 `-MMD -MP` 与 `-include` 自动头文件依赖闭环。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 30 分钟
>
> 📖 **前置要求**：[实验 02：变量、自动变量、模式规则与输出控制](../02-vars-and-pattern-rules/)

---

## 一、从实验 02 留下的两个缺陷说起

在实验 02 结尾，我们发现只靠 `%.o: %.c` 和同级目录构建存在两个严重问题：

1. **目录混乱**：所有的 `.o` 中间文件和最终可执行文件都散落在源码目录里，文件一多既难浏览，写 `.gitignore` 也很麻烦。
2. **头文件改动静默失灵**：换成通用模式规则 `%.o: %.c` 后，`make` 不再知道每个 `.c` 包含了哪些 `.h`，修改头文件后执行 `make` 居然提示 `Nothing to be done`。

正规的 Linux C 工程会把头文件、源文件与构建产物严格分目录存放。看本实验的工程结构：

```text
03-out-of-tree-and-auto-deps/
├── Makefile            # 完整规范版（目录分离 + 并行安全 + 自动头文件依赖）
├── Makefile.broken     # 过渡对比版（仅做目录分离，未开启自动头文件依赖，用于复现故障）
├── include/
│   ├── packet.h        # 定义 struct Packet，被 main.c、writer.c、reader.c 包含
│   └── logger.h        # 声明 log_stage()，仅被 main.c 和 logger.c 包含
└── src/
    ├── main.c          # 包含 packet.h 与 logger.h
    ├── writer.c        # 仅包含 packet.h：向结构体写入 id=1001, payload=4242
    ├── reader.c        # 仅包含 packet.h：打印 sizeof(Packet) 与读取到的字段值
    └── logger.c        # 仅包含 logger.h：打印当前执行阶段
```

四个 `.c` 源文件与两个 `.h` 头文件的包含关系刻意设计得“有所交集、又不全相同”，用来检验依赖追踪是否足够精准：

```mermaid
flowchart TD
    M["src/main.c"] -->|"包含"| PH["include/packet.h"]
    M -->|"包含"| LH["include/logger.h"]
    W["src/writer.c"] -->|"包含"| PH
    R["src/reader.c"] -->|"包含"| PH
    L["src/logger.c"] -->|"包含"| LH

    style M fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style W fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style R fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style L fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style PH fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style LH fill:#fef3c7,stroke:#d97706,color:#78350f
```

### 先整体认识本节的完整 [Makefile](Makefile)

```makefile
# 1. 编译器与编译参数
CC       := gcc
CFLAGS   := -g -O0 -Wall -Wextra -Iinclude
DEPFLAGS := -MMD -MP

# 2. 目录与文件列表推导
BUILD    := build
TARGET   := $(BUILD)/app
SRCS     := src/main.c src/writer.c src/reader.c src/logger.c
OBJS     := $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)

# 3. 输出控制（实验 02 已学）
ifeq ($(V),1)
  Q :=
else
  Q := @
endif

# 4. 默认目标
all: $(TARGET)

# 5. 链接规则
$(TARGET): $(OBJS) | $(BUILD)
	@echo "LD  $@"
	$(Q)$(CC) $(CFLAGS) -o $@ $(OBJS)

# 6. 模式规则：将 src/xxx.c 编译为 build/xxx.o，同时生成 build/xxx.d
$(BUILD)/%.o: src/%.c | $(BUILD)
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

# 7. 创建构建目录
$(BUILD):
	$(Q)mkdir -p $@

# 8. 加载 GCC 自动生成的头文件依赖文件
-include $(DEPS)

# 9. 清理规则
clean:
	@echo "RM  $(BUILD)"
	$(Q)rm -rf $(BUILD)

.PHONY: all clean
```

执行 `make` 后，源码区保持原封不动，所有生成文件全部整齐地落入 `build/` 目录：

```text
build/
├── app          # 最终链接出的可执行程序
├── main.o       # 目标文件
├── main.d       # GCC 自动生成的头文件依赖规则
├── writer.o
├── writer.d
├── reader.o
├── reader.d
├── logger.o
└── logger.d
```

除了实验 01、02 已经熟悉的 `.c`、`.h`、`.o` 和可执行文件外，这里新多出了一种 **`.d` 文件（Dependency File）**：它是由 GCC 在编译 `.c` 的同时顺手写出的一份纯文本文件，专门记录该 `.o` 依赖了哪些 `.h` 头文件。

下面按模块把本节所有新出现的语法逐一拆开讲透。

---

## 二、`-Iinclude` 与文件路径批量推导（`patsubst` 与后缀替换）

### 2.1 `-Iinclude`：告诉 GCC 去哪里找头文件

在 `src/writer.c` 的第 1 行写的是：

```c
#include "packet.h"
```

用双引号包含头文件时，GCC 默认先在 **当前 `.c` 文件所在的 `src/` 目录** 查找，找不到再去系统目录（如 `/usr/include`）查找。而我们的 `packet.h` 放在了 `include/packet.h`，如果不加额外参数直接编译 `gcc -c src/writer.c`，GCC 会立刻报错：

```text
src/writer.c:1:10: fatal error: packet.h: No such file or directory
```

在 `CFLAGS` 中加入 `-Iinclude`（大写字母 `I` 意为 Include Search Path），就是把项目根目录下的 `include/` 加入头文件搜索路径。如果工程有多个头文件目录，可以连续写多个 `-I`：

```makefile
CFLAGS := -g -O0 -Wall -Wextra -Iinclude -Icommon/include
```

---

### 2.2 `OBJS := $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS))` 逐字拆解

这是很多人第一次阅读工程级 Makefile 时最容易看懵的一行。我们先直接看它展开后的最终结果：

```makefile
OBJS := build/main.o build/writer.o build/reader.o build/logger.o
```

它的作用只有一件事：**根据 `SRCS` 里的源文件列表，自动把路径前缀 `src/` 换成 `build/`，把后缀 `.c` 换成 `.o`**。

`patsubst`（Pattern Substitution，模式字符串替换）是 GNU Make 内置的字符串处理函数，调用语法固定为三个以英文逗号分隔的参数：

```makefile
$(patsubst 匹配模式,替换模式,待处理的以空格分隔的字符串列表)
```

对照我们写的 `$(patsubst src/%.c,build/%.o,$(SRCS))`（其中 `$(BUILD)` 先展开为 `build`）：

| 参数位置    | 内容          | 作用                                                                             |
| ----------- | ------------- | -------------------------------------------------------------------------------- |
| 第 1 个参数 | `src/%.c`   | 匹配以 `src/` 开头、以 `.c` 结尾的单词，并把中间可变的文件名捕获为词干 `%` |
| 第 2 个参数 | `build/%.o` | 把刚才捕获到的词干 `%` 填入新模板，拼出目标路径                                |
| 第 3 个参数 | `$(SRCS)`   | 输入列表：`src/main.c src/writer.c src/reader.c src/logger.c`                  |

列表中四个单词逐一经过 `patsubst` 时的转换细节如下：

| 输入单词         | `src/%.c` 捕获到的 `%` | 代入 `build/%.o` 的输出 |
| ---------------- | -------------------------- | ------------------------- |
| `src/main.c`   | `main`                   | `build/main.o`          |
| `src/writer.c` | `writer`                 | `build/writer.o`        |
| `src/reader.c` | `reader`                 | `build/reader.o`        |
| `src/logger.c` | `logger`                 | `build/logger.o`        |

如果用几行 Python 代码来类比，它干的事情完全等价于：

```python
SRCS = ["src/main.c", "src/writer.c", "src/reader.c", "src/logger.c"]
OBJS = [s.replace("src/", "build/").replace(".c", ".o") for s in SRCS]
```

> **切记一个关键事实**：`patsubst` **纯粹只是在内存里做字符串替换**。执行完这一行赋值时，磁盘上既没有创建 `build/` 目录，也没有开始编译任何一个 `.o` 文件。

---

### 2.3 `patsubst` 和后面的模式规则 `$(BUILD)/%.o: src/%.c` 有什么区别？

细心的读者会发现：第 10 行写了一次 `$(patsubst src/%.c,$(BUILD)/%.o,$(SRCS))`，第 27 行又写了一次 `$(BUILD)/%.o: src/%.c`，两边都有 `%`，它们是不是重复了？

完全不重复，两者是一前一后配合的上下游关系：

| 代码位置                    | 身份         | 负责回答什么问题                                                                                                     |
| --------------------------- | ------------ | -------------------------------------------------------------------------------------------------------------------- |
| `OBJS := $(patsubst ...)` | 字符串函数   | **“链接 `build/app` 一共需要哪几个 `.o` 文件？”**（列出需求清单）                                        |
| `$(BUILD)/%.o: src/%.c`   | 模式构建规则 | **“当 `make` 想要生成某个具体的 `build/xxx.o` 时，该拿哪个 `.c`、用什么命令去编它？”**（提供制作方法） |

```mermaid
flowchart TD
    S["SRCS 源文件列表"] -->|"patsubst 字符串替换"| O["算出需求清单 OBJS: build/main.o ..."]
    O --> NEED["链接 build/app 时，make 发现缺 build/writer.o"]
    NEED --> RULE["查找模式规则: build/%.o : src/%.c"]
    RULE --> STEM["匹配 % = writer，反推出依赖 src/writer.c"]
    STEM --> GCC["执行 gcc -c src/writer.c -o build/writer.o"]

    style O fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style RULE fill:#fef3c7,stroke:#d97706,color:#78350f
    style GCC fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

### 2.4 `DEPS := $(OBJS:.o=.d)` 后缀替换语法

```makefile
DEPS := $(OBJS:.o=.d)
```

这是 Makefile 提供的简写版 **变量后缀替换（Substitution Reference）**，语法格式为：

```makefile
$(变量名:旧后缀=新后缀)
```

它会把变量中每一个单词末尾的 `.o` 替换成 `.d`（路径前缀原样保留），完全等价于写 `$(patsubst %.o,%.d,$(OBJS))`。

展开后的结果就是：

```makefile
DEPS := build/main.d build/writer.d build/reader.d build/logger.d
```

至此，`SRCS`、`OBJS`、`DEPS` 形成了一条自动联动的流水线——以后新增一个 `src/parser.c`，只需要把它加进 `SRCS` 一处，`build/parser.o` 和 `build/parser.d` 都会自动推导出来：

```mermaid
flowchart TD
    A["SRCS: src/main.c src/writer.c src/reader.c src/logger.c"] -->|"patsubst 换目录与后缀"| B["OBJS: build/main.o build/writer.o build/reader.o build/logger.o"]
    B -->|":.o=.d 换后缀"| C["DEPS: build/main.d build/writer.d build/reader.d build/logger.d"]

    style A fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style B fill:#fef3c7,stroke:#d97706,color:#78350f
    style C fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

## 三、构建目录创建、`|` 仅顺序依赖与 `make -j` 并行安全

看 Makefile 中与 `$(BUILD)` 目录相关的三处代码：

```makefile
$(TARGET): $(OBJS) | $(BUILD)

$(BUILD)/%.o: src/%.c | $(BUILD)

$(BUILD):
	$(Q)mkdir -p $@
```

### 3.1 为什么要专门写一条创建 `build` 目录的规则？

在干净的工程目录下，`build/` 文件夹一开始是不存在的。如果此时直接执行：

```bash
gcc -c src/main.c -o build/main.o
```

GCC **不会** 自动帮你创建不存在的输出目录，而是直接报错退出：

```text
Assembler messages:
Fatal error: can't create build/main.o: No such file or directory
```

因此在编译任何一个 `build/xxx.o` 之前，必须先确保 `mkdir -p build` 已经执行过。在 Linux 中，目录同样是文件系统中的一个节点，因此可以直接把目录名 `build` 当作 Makefile 的一个目标。

---

### 3.2 为什么不在依赖里直接写 `$(BUILD)`，而要在前面加一根竖线 `|`？

你很可能会问：既然要先建目录，直接把 `build` 写成普通依赖不就行了吗？比如这样：

```makefile
# 问题写法：把 build 目录当成普通依赖
build/%.o: src/%.c build
	gcc -c $< -o $@
```

这样写确实能保证 `build/` 先创建，但它埋下了一个隐蔽的时间戳陷阱——**在 Linux 文件系统中，目录也有最后修改时间（`mtime`），而且每当目录里新建、删除或重命名任何文件时，目录自身的 `mtime` 都会刷新为最新时刻！**

按时间线推演一下首次编译刚刚结束时的时间戳：

| 文件或目录                | 生成时刻（`mtime`）  | 说明                                                                                             |
| ------------------------- | ---------------------- | ------------------------------------------------------------------------------------------------ |
| `build/main.o`          | `10:00:01`           | 第 1 个编完                                                                                      |
| `build/writer.o`        | `10:00:02`           | 第 2 个编完                                                                                      |
| `build/reader.o`        | `10:00:03`           | 第 3 个编完                                                                                      |
| `build/app`             | `10:00:04`           | 最后链接写入 `build/app`，**顺带把 `build/` 目录的 `mtime` 刷新到了 `10:00:04`！** |
| **`build/` 目录** | **`10:00:04`** | **比前面所有的 `.o` 文件都新！**                                                         |

如果 `build` 是普通依赖，当你紧接着第二次敲 `make` 时，`make` 检查 `build/main.o`（`10:00:01`），发现它的依赖 `build/`（`10:00:04`）比它还新，就会误判所有 `.o` 全部过期，明明一行代码都没改却又把整个工程重编了一遍！

而我们对 `build/` 目录的真实诉求其实非常单纯：

- **`build/` 不存在时**：必须先创建它，再编译 `.o`；
- **`build/` 已经存在时**：完全不在乎这个目录的 `mtime` 什么时候变过，绝不要因为目录时间戳变化而触发 `.o` 重编。

这正是竖线 **`|`** 的作用。

---

### 3.3 `|` 仅顺序依赖（Order-Only Prerequisites）详解

在依赖列表中放一根竖线 `|`（注意这是 Makefile 语法，和 Shell 管道符无关），就把依赖分成了左右两半：

```makefile
目标: 普通依赖 (Normal) | 仅顺序依赖 (Order-Only)
```

两类依赖的行为对比一目了然：

| 行为特征                                       | 竖线左边的 **普通依赖**（如 `src/main.c`） | 竖线右边的 **仅顺序依赖**（如 `build`） |
| ---------------------------------------------- | -------------------------------------------------- | ----------------------------------------------- |
| 目标执行前必须先就绪                           | ✅ 是                                              | ✅ 是                                           |
| 不存在时自动触发对应规则生成                   | ✅ 是（触发 `mkdir -p build`）                   | ✅ 是                                           |
| **时间戳比目标更新时，是否触发目标重建** | **✅ 是（核心增量逻辑）**                    | **❌ 否（忽略时间戳变化！）**             |
| 是否出现在自动变量 `$^` 中                   | ✅ 是                                              | ❌ 否（避免把目录名塞进 `gcc` 参数里！）      |
| 是否出现在自动变量 `$\|` 中                   | ❌ 否                                              | ✅ 是                                           |

注意表格倒数第二行的附带好处：因为 `|` 右边的 `build` 不会进入 `$^`，哪怕你在链接规则里写 `$(CC) -o $@ $^`，目录名 `build` 也绝不会被误传给 `gcc`！

```mermaid
flowchart TD
    SRC["src/main.c"] -->|"普通依赖 (实线): 检查时间戳变化"| OBJ["build/main.o"]
    DIR["build 目录"] -.->|"仅顺序依赖 (虚线): 仅确保目录先存在"| OBJ
    OBJ --> APP["build/app"]

    style SRC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style DIR fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style OBJ fill:#fef3c7,stroke:#d97706,color:#78350f
    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

### 3.4 为什么这份写法能安全支持 `make -j4` 多核并行编译？

现代 CPU 都有多颗核心，工程大时常用 `make -j4` 或 `make -j$(nproc)` 同时开启多个并行编译任务。

很多初学者写目录创建时会写成下面这种 **存在并行竞态的错误写法**：

```makefile
# 错误并行写法：以为写在左边就会先执行完
all: build build/app
```

在单核串行 `make` 下，它碰巧能跑通；但一旦执行 `make -j4`，`make` 看到 `build` 和 `build/app` 是平级的两个分支，会 **同时并发启动** `mkdir -p build` 和 `gcc -c src/main.c -o build/main.o`——只要某一个 `gcc` 进程抢在 `mkdir` 完成前几毫秒尝试写文件，构建就会随机崩溃报错。**依赖列表里的书写先后顺序，绝不能代替显式的上下游依赖关系。**

而在我们的 Makefile 中，每个 `$(BUILD)/%.o` 都显式声明了 `| $(BUILD)`，`make -j4` 的实际并发调度严格遵循以下时序：

```mermaid
flowchart TD
    J["执行 make -j4"] --> MK["第 1 步: 先完成 mkdir -p build"]

    MK --> C1["并发任务 1: 编译 main.c"]
    MK --> C2["并发任务 2: 编译 writer.c"]
    MK --> C3["并发任务 3: 编译 reader.c"]
    MK --> C4["并发任务 4: 编译 logger.c"]

    C1 --> LD["第 3 步: 等 4 个 .o 全部完成后，执行链接 build/app"]
    C2 --> LD
    C3 --> LD
    C4 --> LD

    style MK fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style C1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C3 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C4 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style LD fill:#dcfce7,stroke:#16a34a,color:#14532d
```

> **并行构建的一个实用禁忌**：不要敲 `make -j4 clean all`！因为 `clean` 和 `all` 之间没有依赖约束，`make -j4` 可能一边在编译新的 `.o`，另一边 `rm -rf build` 同时把刚编出来的目录删掉。需要彻底重编时，始终写成两条串行命令：
>
> ```bash
> make clean && make -j4
> ```

---

## 四、自动头文件依赖：从静默内存错位到 `-MMD -MP -include`

现在解决最核心的工程问题：头文件依赖追踪。

### 4.1 亲手复现一次“改了头文件没重编”引发的静默内存错位

在动手看 `-MMD -MP` 之前，先用本目录附带的 [Makefile.broken](Makefile.broken)（它只做了 `build_broken/` 目录分离，没有加自动头文件依赖）亲眼看看这个 Bug 有多隐蔽。

打开 [include/packet.h](include/packet.h)：

```c
struct Packet {
    int id;
    /* int version; */
    int payload;
};
```

在 **开发容器（Host）** 中先正常编译运行一次：

```bash
cd labs/01-build-systems/03-out-of-tree-and-auto-deps
make -f Makefile.broken
./build_broken/app
```

首次全量编译输出完全正常（两个 `int` 共占 8 字节，`id=1001, payload=4242`）：

```text
CC  build_broken/main.o
CC  build_broken/writer.o
CC  build_broken/reader.o
CC  build_broken/logger.o
LD  build_broken/app
[STAGE] initializing packet
[main]   sizeof(Packet)=8 | expected: id=1001, payload=4242
[reader] sizeof(Packet)=8 | id=1001, payload=4242
```

现在模拟一个极常见的日常开发动作：协议升级了，你在 `include/packet.h` 中取消 `/* int version; */` 的注释（给结构体中间新增了一个字段），并且顺手修改或保存了 `src/writer.c` 和 `src/main.c`，但 **没有碰 `src/reader.c`**：

```bash
sed -i 's|/\* int version; \*/|int version;|' include/packet.h
touch src/writer.c src/main.c
make -f Makefile.broken
./build_broken/app
```

盯紧终端输出：

```text
CC  build_broken/main.o
CC  build_broken/writer.o
LD  build_broken/app
[STAGE] initializing packet
[main]   sizeof(Packet)=12 | expected: id=1001, payload=4242
[reader] sizeof(Packet)=8 | id=1001, payload=0
```

**全程没有任何编译错误，也没有任何链接警告，但程序读出的数据已经彻底错乱了！**

原因就在于 `reader.o` 没有被重编，同一个进程里的两段代码对同一块内存持有了两套完全不同的“地图”（即 ABI 不一致）：

| 栈内存偏移      | `main.o` 与 `writer.o`（新版 12 字节视角）   | 未重编的旧 `reader.o`（旧版 8 字节视角）      |
| --------------- | ------------------------------------------------ | ----------------------------------------------- |
| `0 ~ 3` 字节  | `id`（写入 `1001`）                          | 当作 `id` 读取 → `1001`（碰巧对上）        |
| `4 ~ 7` 字节  | 新增的 `version`（被 `memset` 清零为 `0`） | **当作 `payload` 读取 → 读出 `0`！** |
| `8 ~ 11` 字节 | `payload`（写入 `4242`）                     | 旧代码根本不知道还有这 4 个字节                 |

在大型 C/C++ 项目里，这种因为漏编引发的内存错位甚至会直接踩坏函数返回地址，导致极难复现的随机崩溃。先把现场复原：

```bash
git checkout -- include/packet.h
make -f Makefile.broken clean
```

---

### 4.2 为什么手写头文件依赖在真实工程里行不通？

在实验 01 里我们曾手写过 `reader.o: reader.c packet.h`。但真实工程里头文件经常多层嵌套包含：

```mermaid
flowchart LR
    A["src/main.c"] --> B["include/packet.h"]
    B --> C["include/protocol_types.h"]
    C --> D["include/platform_config.h"]

    style A fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style D fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

一旦有人改了最底层的 `platform_config.h`，所有直接或间接包含它的几十个 `.c` 都必须重编。靠人肉去维护这张传递依赖网，100% 会漏。

**那整个系统里，谁最清楚编译 `src/main.c` 时到底打开过哪些头文件？**
答案是 **GCC 自己**。因为 GCC 的预处理器在编译 `src/main.c` 时，本来就要把每一层 `#include` 递归展开一遍！只要给 GCC 传两个参数，让它在生成 `main.o` 的同时把刚刚读过的所有头文件路径顺手记进 `main.d` 文件里，问题就迎刃而解了。

这正是规范版 [Makefile](Makefile) 里的自动依赖三件套：

```makefile
DEPFLAGS := -MMD -MP
...
$(BUILD)/%.o: src/%.c | $(BUILD)
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@
...
-include $(DEPS)
```

---

### 4.3 拆解第 1 件：`-MMD` 到底生成了什么？

在容器里用规范版 `Makefile` 编译一次，直接打开生成的 `.d` 文件看真相：

```bash
make
cat build/main.d
cat build/reader.d
cat build/logger.d
```

实测内容一字不差如下：

**`build/main.d`：**

```makefile
build/main.o: src/main.c include/logger.h include/packet.h
include/logger.h:
include/packet.h:
```

**`build/reader.d`：**

```makefile
build/reader.o: src/reader.c include/packet.h
include/packet.h:
```

**`build/logger.d`：**

```makefile
build/logger.o: src/logger.c include/logger.h
include/logger.h:
```

看到没有？**`.d` 文件里面写的，完完全全就是标准的 Makefile 依赖规则！**

- `main.c` 包含了两个头文件，`build/main.d` 第一行就自动写上了 `build/main.o: src/main.c include/logger.h include/packet.h`；
- `logger.c` 只包含了 `logger.h`，`build/logger.d` 就只关联 `include/logger.h`。

> **顺带区分 GCC 的 `-MD` 与 `-MMD`**：
>
> - `-MD`：会把 `/usr/include/stdio.h` 等几十个系统标准库头文件也全记进 `.d` 文件里；
> - `-MMD`（第二个 `M` 排除系统目录）：**只记录你自己工程里的用户头文件**，因为你不会去改系统的 `stdio.h`，用 `-MMD` 生成的 `.d` 文件既干净又让 `make` 解析更快。

---

### 4.4 拆解第 2 件：`-MP` 生成的空规则有什么用？

你可能注意到了，`build/logger.d` 的第 2 行还多了一句没有任何依赖和命令的空规则：

```makefile
include/logger.h:
```

这一行就是 `-MP`（Phony Target for Headers）生成的。为什么非加它不可？

设想这样一个日常重构场景：

1. 你之前编译过工程，磁盘上的旧 `build/logger.d` 里记录着 `build/logger.o: src/logger.c include/logger.h`。
2. 现在你把 `include/logger.h` **重命名** 成了 `include/trace_log.h`，并且已经把 `src/logger.c` 里的 `#include "logger.h"` 改成了 `#include "trace_log.h"`（代码本身完全没问题）。
3. 你敲下 `make`——注意，在调用 `gcc` 重新生成新 `.d` 之前，`make` 第一阶段会先读取磁盘上残留的旧 `build/logger.d`！
4. **如果当初没加 `-MP`**：`make` 看到 `build/logger.o` 依赖 `include/logger.h`，去硬盘上一找发现 `include/logger.h` 已经被删了，又没有任何规则告诉它怎么生成 `include/logger.h`，`make` 甚至根本来不及启动 `gcc` 重编 `logger.c`，就当场报错卡死：
   ```text
   make: *** No rule to make target 'include/logger.h', needed by 'build/logger.o'.  Stop.
   ```
5. **加上 `-MP` 之后**：旧 `.d` 里自带了一行空规则 `include/logger.h:`。`make` 看到一个没有依赖也没有命令的目标时，会认为它已满足并继续往下走；随后因为 `src/logger.c` 被你改过，顺利触发 `gcc` 重编 `logger.c`，并用全新的 `build/logger.d`（指向 `trace_log.h`）覆盖掉旧文件，死锁自动解除！

（放心：如果你的 `.c` 代码里真的忘了改 `#include "logger.h"`，轮到 `gcc` 编译时照样会正常报出找不到头文件的编译错误。）

---

### 4.5 拆解第 3 件：`-include $(DEPS)` 如何把拼图合上？

有了 `.d` 文件，还得让 `make` 读进去才算数：

```makefile
-include $(DEPS)
```

展开后等价于：

```makefile
-include build/main.d build/writer.d build/reader.d build/logger.d
```

Makefile 的 `include` 就像 C 语言的 `#include`，会把这四个 `.d` 文件的内容原地拼接到当前 Makefile 中。Makefile 里的一个目标允许多次补充依赖（只要只有一处写编译命令即可）：

- 模式规则 `$(BUILD)/%.o: src/%.c | $(BUILD)` 负责提供 **通用编译命令**；
- `.d` 文件里的 `build/main.o: src/main.c include/logger.h include/packet.h` 负责为每个 `.o` **补充精确的头文件依赖清单**。

**为什么 `include` 最前面要加一个减号 `-`？**
因为当你刚克隆仓库或刚执行完 `make clean` 时，连 `build/` 目录都还不存在，四个 `.d` 文件自然也全都不存在！

- 如果写不带减号的 `include $(DEPS)`，`make` 一上来找不到 `.d` 文件就会直接报错退出；
- 写成 `-include $(DEPS)`，减号告诉 `make`：**文件存在就加载，不存在就静默忽略**。反正第一次构建时所有 `.o` 本来都不存在，必然会全部编译一遍，编译完这一遍后，所有的 `.d` 文件就全都生成好了，从第二次增量 `make` 开始正式接管头文件监控！

整套自动依赖的生命周期闭环如下：

```mermaid
flowchart TD
    START["执行 make"] --> READ["阶段一: 读取 Makefile"]
    READ --> CHK{"build/*.d 文件存在吗?"}

    CHK -->|"首次构建: 不存在"| IGNORE["-include 静默忽略，仅按 .c 规则判断"]
    CHK -->|"后续构建: 已存在"| LOAD["加载全部 .h 头文件依赖关系"]

    IGNORE --> DECIDE["阶段二: 对比 mtime 决定需要重编哪些 .o"]
    LOAD --> DECIDE

    DECIDE -->|"需要编译"| GCC["执行 gcc -MMD -MP -c"]
    GCC --> OUT_O["生成最新 .o 目标文件"]
    GCC --> OUT_D["同步生成或刷新最新 .d 依赖文件"]

    OUT_O --> LINK["按需链接 build/app"]
    OUT_D -.->|"供下一次 make 读取"| READ
    DECIDE -->|"全部未过期"| SKIP["跳过编译"]

    style LOAD fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style GCC fill:#fef3c7,stroke:#d97706,color:#78350f
    style OUT_D fill:#dcfce7,stroke:#16a34a,color:#14532d
```

把整份工程合并 `.d` 之后的完整依赖全景图画出来，实线是检查时间戳的普通依赖，虚线是只保顺序的目录依赖：

```mermaid
flowchart TD
    ALL["all"] --> APP["build/app"]

    APP --> MO["build/main.o"]
    APP --> WO["build/writer.o"]
    APP --> RO["build/reader.o"]
    APP --> LO["build/logger.o"]

    MO --> MC["src/main.c"]
    MO --> PH["include/packet.h"]
    MO --> LH["include/logger.h"]

    WO --> WC["src/writer.c"]
    WO --> PH

    RO --> RC["src/reader.c"]
    RO --> PH

    LO --> LC["src/logger.c"]
    LO --> LH

    APP -.-> BD["build 目录"]
    MO -.-> BD
    WO -.-> BD
    RO -.-> BD
    LO -.-> BD

    style ALL fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
    style MO fill:#fef3c7,stroke:#d97706,color:#78350f
    style WO fill:#fef3c7,stroke:#d97706,color:#78350f
    style RO fill:#fef3c7,stroke:#d97706,color:#78350f
    style LO fill:#fef3c7,stroke:#d97706,color:#78350f
    style PH fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style LH fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style BD fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

---

## 五、在容器里动手验证 6 个关键场景

确保你位于本实验目录：

```bash
cd labs/01-build-systems/03-out-of-tree-and-auto-deps
```

### 场景 1：首次构建与二次空跑

```bash
make clean
make
./build/app
make
```

实测输出：

```text
RM  build
CC  build/main.o
CC  build/writer.o
CC  build/reader.o
CC  build/logger.o
LD  build/app
[STAGE] initializing packet
[main]   sizeof(Packet)=8 | expected: id=1001, payload=4242
[reader] sizeof(Packet)=8 | id=1001, payload=4242
make: Nothing to be done for 'all'.
```

### 场景 2：只修改 `include/logger.h`（验证局部精准重编）

对照上面的全景依赖图，只有 `main.c` 和 `logger.c` 包含了 `logger.h`：

```bash
touch include/logger.h
make
```

实测输出：

```text
CC  build/main.o
CC  build/logger.o
LD  build/app
```

`writer.o` 和 `reader.o` 纹丝不动，只重编了真正依赖 `logger.h` 的两个目标。

### 场景 3：只修改 `include/packet.h`（验证结构体头文件保护）

```bash
touch include/packet.h
make
```

实测输出：

```text
CC  build/main.o
CC  build/writer.o
CC  build/reader.o
LD  build/app
```

包含 `packet.h` 的三个模块（包括刚才在 `Makefile.broken` 里漏掉的 `reader.o`）全部自动重编，无关的 `logger.o` 自动跳过。

### 场景 4：刷新 `build/` 目录时间戳（验证 `|` 仅顺序依赖生效）

```bash
touch build
make
```

实测输出：

```text
make: Nothing to be done for 'all'.
```

尽管 `build/` 目录的时间戳比里面的 `.o` 还新，`make` 依然没有触发任何无效重编。

### 场景 5：多核并行构建并展开完整命令（`make -j4 V=1`）

```bash
make clean && make -j4 V=1
```

实测输出：

```text
RM  build
mkdir -p build
CC  build/main.o
CC  build/writer.o
gcc -g -O0 -Wall -Wextra -Iinclude -MMD -MP -c src/main.c -o build/main.o
CC  build/reader.o
gcc -g -O0 -Wall -Wextra -Iinclude -MMD -MP -c src/writer.c -o build/writer.o
CC  build/logger.o
gcc -g -O0 -Wall -Wextra -Iinclude -MMD -MP -c src/reader.c -o build/reader.o
gcc -g -O0 -Wall -Wextra -Iinclude -MMD -MP -c src/logger.c -o build/logger.o
LD  build/app
gcc -g -O0 -Wall -Wextra -Iinclude -o build/app build/main.o build/writer.o build/reader.o build/logger.o
```

可以看到：`mkdir -p build` 严格排在最前，四个 `gcc -c` 并发交错启动，链接 `build/app` 严格排在最后。

### 场景 6：用 `bear -- make` 让 `clangd` 识别 `-Iinclude` 代码跳转

由于本节头文件移到了独立的 `include/` 目录，如果直接用编辑器打开 `src/main.c`，`clangd` 默认不知道要去 `-Iinclude` 里找 `packet.h`。在实验目录下执行一次：

```bash
make clean && bear -- make
```

目录中会生成记录了 `-Iinclude` 编译参数的 `compile_commands.json`（已被 `.gitignore` 忽略），此时在 VS Code 中按住 `Ctrl` 点击 `#include "packet.h"` 或 `fill_packet` 即可直接跳转到定义处。实验结束后可清理：

```bash
rm -f compile_commands.json
make clean
```

---

## 六、当前这版 Makefile 还有哪些局限？

到这里，这份 40 行的 Makefile 已经足够胜任干净的单目录中小型 C 语言工程。我们把它的能力边界清点清楚：

| 工程能力                                                                   | 当前状态                                                                                 |
| -------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------- |
| 源码（`src/`、`include/`）与产物（`build/`）彻底分离                 | ✅ 已支持                                                                                |
| 自动追踪任意多层嵌套的 `.h` 头文件依赖（`-MMD -MP`）                   | ✅ 已支持                                                                                |
| 删除或重命名头文件后增量构建不卡死                                         | ✅ 已支持                                                                                |
| `make -j` 多核并行编译无目录创建竞态（`\| $(BUILD)`）                   | ✅ 已支持                                                                                |
| 一行 `rm -rf build` 干净清理所有中间文件                                 | ✅ 已支持                                                                                |
| **新增 `.c` 源文件时免改 Makefile**                                | ❌ **尚未支持**（目前仍需手动把文件名加进 `SRCS`）                               |
| **`src/` 下包含多级子目录（如 `src/net/socket.c`）时自动建目录** | ❌ **尚未支持**（目前只建了顶层 `build/`，没有建 `build/net/`）                |
| **Debug / Release / ASan 多构建模式并存与参数隔离**                  | ❌ **尚未支持**（修改 `CFLAGS` 不会自动重编，切换模式会互相覆盖同一 `build/`） |
| **规范的预处理/编译/链接变量分层与 `CROSS_COMPILE=` 交叉编译**     | ❌ **尚未支持**                                                                    |

看清最后这四项短板，下一节（实验 04）我们就引入 `wildcard` / `filter-out` 自动扫描、`$(@D)` 自动提取多级目标父目录、`CPPFLAGS`/`CFLAGS`/`LDFLAGS`/`LDLIBS` 四层变量拆分、多模式隔离目录 `build/<arch>-<mode>/` 以及嵌入式标准的 `CROSS_COMPILE=` 交叉编译接口。

---

## 七、本节速查与练习

### 语法与参数速查

| 语法 / 参数                               | 含义                                                           |
| ----------------------------------------- | -------------------------------------------------------------- |
| `-I目录`                                | 向 GCC 添加头文件搜索目录                                      |
| `$(patsubst 模式,替换,列表)`            | 按 `%` 词干批量替换字符串列表中的路径与后缀                  |
| `$(VAR:.o=.d)`                          | 将变量 `VAR` 中每个单词末尾的 `.o` 替换为 `.d`           |
| `target: normal_deps \| order_only_deps` | `\|` 右侧为仅顺序依赖：保证先存在，但忽略其时间戳更新         |
| `-MMD`                                  | 让 GCC 编译时顺带生成仅含用户头文件的 `.d` 依赖规则文件      |
| `-MP`                                   | 在 `.d` 中为每个头文件补充空目标规则，避免删改头文件名时报错 |
| `-include $(DEPS)`                      | 引入所有 `.d` 文件；前缀 `-` 表示文件尚不存在时不报错      |
| `make clean && make -j4`                | 安全清理后开启 4 任务并行构建                                  |
| `bear -- make`                          | 录制编译参数生成 `compile_commands.json` 供 `clangd` 跳转  |

### 动手试试看

1. 用规范版 [Makefile](Makefile) 重新做一遍 4.1 节的结构体加字段实验：先 `make`，然后取消 `include/packet.h` 里 `int version;` 的注释并只 `touch src/writer.c`，直接运行 `make && ./build/app`，确认 `reader.o` 这次会自动重编且两边 `sizeof(Packet)` 均为 `12`、`payload` 正确输出 `4242`（完成后 `git checkout -- include/packet.h && make clean`）。
2. 动手验证 `-MP` 的救场作用：先 `make` 生成 `.d` 文件，再把 `include/logger.h` 临时改名为 `include/log2.h`，同时把 `src/main.c` 和 `src/logger.c` 里的 `#include "logger.h"` 改成 `#include "log2.h"`，不执行 `clean` 直接运行 `make`，观察构建能否平滑通过并刷新 `build/logger.d` 的内容（测完恢复原文件名并 `git checkout -- . && make clean`）。
3. 把 `$(BUILD)/%.o: src/%.c | $(BUILD)` 里的竖线 `|` 临时删掉变成普通依赖，执行 `make` 后运行 `touch build && make --trace`，亲眼看看 `make` 打印出的误重编原因（测完恢复 `|`）。

### 常见报错排查

| 报错信息                                                              | 原因                                                                                                             | 解决方法                                                                |
| --------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------- |
| `fatal error: packet.h: No such file or directory`                  | `CFLAGS` 漏写了 `-Iinclude`，或写成了相对子目录的错误路径                                                    | 从项目根目录执行 `make` 时确认 `CFLAGS` 含 `-Iinclude`            |
| `Fatal error: can't create build/main.o: No such file or directory` | 编译规则漏写了 `\| $(BUILD)`，目录尚未创建就开始编译 | 在输出到 `$(BUILD)/` 的规则依赖末尾加上 `\| $(BUILD)` |                                                                         |
| `No rule to make target 'include/xxx.h', needed by 'build/yyy.o'`   | 头文件被删除或改名，且旧编译未开启 `-MP`                                                                       | 在 `DEPFLAGS` 中加上 `-MP`，或执行一次 `make clean` 清除旧 `.d` |
| `include build/main.d: No such file or directory`                   | 写成了不带减号的 `include $(DEPS)`                                                                             | 改为 `-include $(DEPS)`（或 `sinclude $(DEPS)`）                    |

---

## 下一步

继续进入 [实验 04：内置函数、多模式隔离与交叉编译](../04-engineering-and-cross-build/)，把这份单配置 Makefile 升级为支持多级目录扫描、Debug/Release/ASan 并存与 ARM64 交叉编译的单工程模板。
