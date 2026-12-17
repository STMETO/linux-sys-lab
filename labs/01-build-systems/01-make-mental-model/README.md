# 实验 01：从手工编译到第一份 Makefile —— 彻底搞懂 Make 的工作原理

> 🎯 **目标**：理解多文件 C 工程为什么要把“编译”和“链接”拆开，掌握 Makefile 最核心的规则语法、时间戳（`mtime`）增量判断机制、两阶段执行模型与 `.PHONY` 伪目标，独立看懂并写出第一份完整 Makefile。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 20 分钟
>
> 📖 **前置要求**：无

---

## 一、为什么需要 Makefile？

先看本实验目录下的 C 语言小工程，一共包含 3 个 `.c` 源文件和 2 个 `.h` 头文件：

```text
01-make-mental-model/
├── Makefile
├── main.c        # 程序入口，调用计算与格式化打印函数
├── math_ops.h    # 声明 add_int()、mul_int()
├── math_ops.c    # 实现整数加法和乘法
├── format.h      # 声明 print_result()
└── format.c      # 实现统一的格式化打印
```

各源文件对头文件的 `#include` 引用关系如下：

```mermaid
flowchart TD
    M["main.c"] -->|"包含"| MH["math_ops.h"]
    M -->|"包含"| FH["format.h"]
    MO["math_ops.c"] -->|"包含"| MH
    FO["format.c"] -->|"包含"| FH

    style M fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style MO fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style FO fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style MH fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style FH fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

### 1.1 最原始的编译方式：一条命令全编

如果不写 Makefile，可以直接把所有 `.c` 文件一次性交给 `gcc`：

```bash
gcc main.c math_ops.c format.c -o calc
```

这条命令能正常生成可执行程序 `calc`，但在实际工程中很快会遇到四个问题：

- 每次编译都要手敲一长串文件名和编译选项，容易漏写或敲错；
- **哪怕只改了 `math_ops.c` 里的一行代码，其他所有没动过的 `.c` 文件也必须跟着全部重新编译一遍**；
- 当工程扩大到几十、上百个源文件时，每次全量编译会越来越慢；
- 无法安全地把多个编译任务分发给多核 CPU 并行执行。

要解决“改一个文件却重编全部”的问题，第一步就是把构建过程拆成 **编译** 和 **链接** 两步。

---

### 1.2 把“编译”和“链接”拆开

给 `gcc` 加上 `-c` 参数，意思是 **只编译和汇编成目标文件（`.o`），暂时不链接**：

```bash
# 第一步：分别将每个 .c 源文件独立编译为 .o 目标文件
gcc -c main.c -o main.o
gcc -c math_ops.c -o math_ops.o
gcc -c format.c -o format.o

# 第二步：把所有 .o 目标文件链接成最终的可执行程序 calc
gcc main.o math_ops.o format.o -o calc
```

整个拆分流程如下图所示：

```mermaid
flowchart TD
    A["main.c"] -->|"gcc -c"| D["main.o"]
    B["math_ops.c"] -->|"gcc -c"| E["math_ops.o"]
    C["format.c"] -->|"gcc -c"| F["format.o"]

    D --> G["链接 Link"]
    E --> G
    F --> G

    G --> H["calc 可执行程序"]

    style A fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style B fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style D fill:#fef3c7,stroke:#d97706,color:#78350f
    style E fill:#fef3c7,stroke:#d97706,color:#78350f
    style F fill:#fef3c7,stroke:#d97706,color:#78350f
    style H fill:#dcfce7,stroke:#16a34a,color:#14532d
```

这里出现了四种常见文件，先把它们的职责分清：

| 文件类型        | 示例           | 内容与作用                                           | 由谁产生        |
| --------------- | -------------- | ---------------------------------------------------- | --------------- |
| 源文件 `.c`   | `math_ops.c` | 函数与逻辑的具体实现                                 | 程序员编写      |
| 头文件 `.h`   | `math_ops.h` | 函数声明、结构体与宏定义（供多个 `.c` 共享接口）   | 程序员编写      |
| 目标文件 `.o` | `math_ops.o` | 单个 `.c` 编译出的机器码片段（尚未合并成完整程序） | `gcc -c` 生成 |
| 可执行程序      | `calc`       | 所有 `.o` 与系统库链接后的最终程序，可直接运行     | 链接器生成      |

拆开之后的好处立刻就显现出来了——假设现在你 **只修改了 `math_ops.c`**，`main.o` 和 `format.o` 完全可以直接复用，只需要执行两条命令：

```bash
gcc -c math_ops.c -o math_ops.o
gcc main.o math_ops.o format.o -o calc
```

这种“只重新编译受影响的部分，其余产物直接复用”的方式，就叫 **增量构建（Incremental Build）**。

但新的问题随之而来：当工程里有 200 个源文件和 150 个头文件时，每次改完代码，**靠人脑根本记不住该重编哪几个 `.o`、先后顺序是什么**。我们需要一个自动化的构建调度工具来替我们做这件事——这就是 `make`。

---

### 1.3 `make`、`Makefile`、`gcc`、`ld`、`Shell` 的分工

初学者很容易以为“是 `make` 编译了代码”，其实它们各司其职：

| 角色         | 作用                                                                    |
| ------------ | ----------------------------------------------------------------------- |
| `Makefile` | 你编写的纯文本规则文件，记录“谁依赖谁、怎么生成”                      |
| `make`     | 构建调度程序：读取 `Makefile`，对比文件修改时间，决定需要执行哪些命令 |
| `Shell`    | 接收 `make` 派发的命令行并实际启动外部程序（如 `gcc`、`rm`）      |
| `gcc`      | 编译器驱动：负责预处理、编译、汇编，并在链接阶段自动调用链接器 `ld`   |
| `ld`       | 真正的链接器：把多个 `.o` 目标文件和库合并成最终可执行文件            |

```mermaid
flowchart TD
    U["用户执行 make"] --> M["make 调度程序"]
    MF["Makefile 规则"] --> M
    FS["磁盘文件及其修改时间"] --> M

    M --> Q{"哪些目标过期或不存在?"}
    Q -->|"某个 .o 需要更新"| C1["Shell 执行 gcc -c"]
    Q -->|"calc 需要重新链接"| C2["Shell 执行 gcc 链接 (内部调 ld)"]
    Q -->|"全部已是最新"| DONE["直接结束"]

    C1 --> O["生成或更新 .o 文件"]
    O --> C2
    C2 --> BIN["生成可执行程序 calc"]

    style M fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style Q fill:#fef3c7,stroke:#d97706,color:#78350f
    style BIN fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

## 二、Makefile 最核心的一条语法

整本 Makefile 语法体系，都是建立在下面这三行结构之上的：

```makefile
目标: 依赖1 依赖2 依赖3
	执行命令
```

用官方英文术语对照：

```makefile
target: prerequisites
	recipe
```

拿本实验中的一条真实规则举例：

```makefile
math_ops.o: math_ops.c math_ops.h
	gcc -c math_ops.c -o math_ops.o
```

| 组成部分              | 对应内容                            | 含义                                                |
| --------------------- | ----------------------------------- | --------------------------------------------------- |
| 目标（Target）        | `math_ops.o`                      | 这条规则想要生成什么文件（也可以是一个动作名称）    |
| 依赖（Prerequisites） | `math_ops.c math_ops.h`           | 生成该目标之前，需要先准备好哪些文件                |
| 命令（Recipe）        | `gcc -c math_ops.c -o math_ops.o` | 当目标不存在或比任一依赖旧时，交给 Shell 执行的命令 |

把它读成一句完整的话就是：

> 为了得到 `math_ops.o`，需要先有 `math_ops.c` 和 `math_ops.h`；如果 `math_ops.o` 还不存在，或者 `math_ops.c`、`math_ops.h` 里有任何一个比 `math_ops.o` 更新，就执行 `gcc -c math_ops.c -o math_ops.o`。

另外记住两条最基础的书写语法：

1. **`#` 号开头表示注释**：从 `#` 到行尾的内容会被 `make` 忽略。
2. **命令行前面必须是一个真实的 `Tab` 键缩进**：不能用 4 个或 8 个空格代替，否则 `make` 会立刻报错终止：
   ```text
   Makefile:6: *** missing separator.  Stop.
   ```

---

### 2.1 `make` 怎么知道要不要重新编译？（`mtime` 时间戳机制）

`make` **不会** 去逐行对比你的 C 代码内容有没有变化，它只看文件系统里记录的 **最后修改时间（Modification Time，简称 `mtime`）**。

仍然以 `math_ops.o: math_ops.c math_ops.h` 为例，只有三种情况：

**情况一：目标不存在（首次编译或刚 `clean` 过）**

| 文件           | 最后修改时间 |
| -------------- | ------------ |
| `math_ops.c` | `10:00`    |
| `math_ops.h` | `10:01`    |
| `math_ops.o` | 不存在       |

结论：必须执行 `gcc -c` 生成 `math_ops.o`。

**情况二：目标比所有依赖都新**

| 文件           | 最后修改时间 |
| -------------- | ------------ |
| `math_ops.c` | `10:00`    |
| `math_ops.h` | `10:01`    |
| `math_ops.o` | `10:05`    |

结论：`math_ops.o` 是在源文件修改之后才编译出来的，跳过不编。

**情况三：任意一个依赖比目标新**

| 文件           | 最后修改时间        |
| -------------- | ------------------- |
| `math_ops.c` | `10:00`           |
| `math_ops.h` | **`10:08`** |
| `math_ops.o` | `10:05`           |

结论：头文件在 `10:08` 被改过，比 `10:05` 的 `math_ops.o` 新，说明旧的 `.o` 已经过期，必须重新执行 `gcc -c`。

完整判断流程如下：

```mermaid
flowchart TD
    A["检查目标 math_ops.o"] --> B["先递归检查它的依赖是否需要更新"]
    B --> C{"math_ops.o 文件是否存在?"}
    C -->|"否"| F["执行命令: gcc -c math_ops.c -o math_ops.o"]
    C -->|"是"| D{"是否有任一依赖的 mtime 比 math_ops.o 更新?"}
    D -->|"是"| F
    D -->|"否"| E["跳过该规则，直接复用现有 math_ops.o"]
    F --> G["生成具有最新时间戳的 math_ops.o"]

    style F fill:#fef3c7,stroke:#d97706,color:#78350f
    style E fill:#dcfce7,stroke:#16a34a,color:#14532d
```

这也解释了一个现象：即使你一行代码都没改，只要执行 `touch math_ops.c`（把 `math_ops.c` 的时间戳刷新为当前时刻），再运行 `make`，`math_ops.o` 和 `calc` 就会被重新构建。

---

## 三、逐段拆解本实验的完整 Makefile

打开本实验目录下的 [Makefile](Makefile)：

```makefile
# 默认目标：直接运行 make 时从第一条规则开始构建
all: calc

# 链接阶段：把三个 .o 目标文件合并成可执行程序 calc
calc: main.o math_ops.o format.o
	gcc main.o math_ops.o format.o -o calc

# 编译阶段：分别将每个 .c 编译为对应的 .o（-c 表示只编译汇编，暂不链接）
main.o: main.c math_ops.h format.h
	gcc -c main.c -o main.o

math_ops.o: math_ops.c math_ops.h
	gcc -c math_ops.c -o math_ops.o

format.o: format.c format.h
	gcc -c format.c -o format.o

# 清理所有构建产物
clean:
	rm -f calc main.o math_ops.o format.o

# 声明伪目标：all 和 clean 是任务名称，不对应磁盘上的同名文件
.PHONY: all clean
```

整份文件共由四个模块组成：

| 模块            | 对应代码                                      | 作用                                                        |
| --------------- | --------------------------------------------- | ----------------------------------------------------------- |
| ① 默认入口     | `all: calc`                                 | 告诉 `make` 不带参数时默认要完成什么任务                  |
| ② 链接规则     | `calc: main.o math_ops.o format.o`          | 把三个 `.o` 链接为最终程序 `calc`                       |
| ③ 编译规则     | `main.o:` / `math_ops.o:` / `format.o:` | 分别描述每个 `.o` 依赖哪些 `.c` 和 `.h`，以及如何编译 |
| ④ 清理与伪目标 | `clean:` 与 `.PHONY: all clean`           | 一键删除产物，并防止与同名文件冲突                          |

下面逐个把里面的关键机制讲清楚。

---

### 3.1 默认目标 `all: calc`（只有依赖、没有命令的规则）

```makefile
all: calc
```

你会发现这条规则下面 **没有任何缩进的命令行**。在 Makefile 中这是完全合法的，它只表达依赖关系：

> 想要完成 `all`，必须先确保 `calc` 已经是最新的。

当你在终端只输入 `make` 而不指定目标名时，GNU Make 会自动把文件中 **第一条普通目标** 当作默认目标（Default Goal）。因为 `all` 排在第一条，所以：

- 输入 `make` 等价于输入 `make all`；
- `all` 依赖 `calc`，于是 `make` 顺着依赖链去构建 `calc`；
- 你也可以在命令行显式指定任意中间目标，例如 `make format.o`，此时 `make` 只会编译出 `format.o` 就停下，不会去编其他文件，也不会链接 `calc`。

---

### 3.2 为什么 `calc` 写在最前面，执行时却是先编译 `.o` 再链接 `calc`？

写习惯了 C 语言的人初看 Makefile 常会疑惑：C 代码是从上往下顺序执行的，Makefile 把链接规则 `calc:` 写在第 5 行，把编译规则 `main.o:` 写在第 9 行，难道不会还没生成 `.o` 就先去链接吗？

不会。因为 **Makefile 是声明式语言，`make` 的运行分为两个截然不同的阶段**：

1. **第一阶段：通读全文，建立依赖关系图**
   - `make` 从头到尾把整份 `Makefile` 全部读完，在内存里把所有目标和依赖连成一张有向无环图（DAG）。在这个阶段，**任何编译命令都还没有执行**。
2. **第二阶段：从目标出发递归检查，自底向上执行**
   - `make` 从 `all` 出发，发现它需要 `calc`；
   - 检查 `calc`，发现它需要先准备好 `main.o`、`math_ops.o`、`format.o`；
   - 于是先跳去检查并执行三个 `.o` 的编译规则，等三个 `.o` 全部就绪后，最后才回过头执行 `calc` 的链接命令。

整张依赖图如下（箭头方向表示“依赖于”，实际执行顺序是从最底层往最顶层推进）：

```mermaid
flowchart TD
    ALL["all (默认伪目标)"] --> CALC["calc (可执行程序)"]

    CALC --> O1["main.o"]
    CALC --> O2["math_ops.o"]
    CALC --> O3["format.o"]

    O1 --> C1["main.c"]
    O1 --> H1["math_ops.h"]
    O1 --> H2["format.h"]

    O2 --> C2["math_ops.c"]
    O2 --> H1

    O3 --> C3["format.c"]
    O3 --> H2

    style ALL fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style CALC fill:#dcfce7,stroke:#16a34a,color:#14532d
    style O1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style O2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style O3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style H1 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style H2 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

---

### 3.3 `clean` 与 `.PHONY` 伪目标

```makefile
clean:
	rm -f calc main.o math_ops.o format.o

.PHONY: all clean
```

- `rm -f` 中的 `-f`（force）表示“即使要删的文件不存在也不要报错”，这样在干净目录下连续执行两次 `make clean` 依然能平滑成功。
- 为什么 `clean` 不写在第一条，也不会在执行 `make` 时自动触发？因为 `all` 的依赖链里根本没有引用 `clean`，所以只有显式输入 `make clean` 时，`make` 才会以 `clean` 为起点去执行它。

**为什么还要专门写一行 `.PHONY: all clean`？**

`make` 默认假设 **每一个目标名都对应磁盘上的一个同名文件**。先看没有 `.PHONY` 时会发生什么：

- 假设有人不小心在当前目录下创建了一个名字就叫 `clean` 的普通文件（例如 `touch clean`）；
- 当你执行 `make clean` 时，`make` 去看规则 `clean:`——它后面没有任何依赖，而磁盘上偏偏已经存在一个名为 `clean` 的文件！
- `make` 会立刻判定“目标文件已存在且无过期依赖”，直接打印：
  ```text
  make: 'clean' is up to date.
  ```

  `rm -f ...` 一行都不会执行。

加上 `.PHONY: all clean`（Phony 意为“假的、伪造的”），就是明确告诉 `make`：**这两个名字只是动作标签，不是文件名，不要去硬盘上检查同名文件的时间戳，每次点名时直接执行规则即可。**

| 目标名                                     | 目标类型             | 是否在磁盘上生成同名文件          |
| ------------------------------------------ | -------------------- | --------------------------------- |
| `calc`                                   | 文件目标             | 是（生成可执行程序 `calc`）     |
| `main.o` / `math_ops.o` / `format.o` | 文件目标             | 是（生成对应的 `.o` 目标文件）  |
| `all`                                    | 伪目标（`.PHONY`） | 否（仅作为默认入口指向 `calc`） |
| `clean`                                  | 伪目标（`.PHONY`） | 否（仅执行 `rm -f` 清理动作）   |

注意：虽然 `all` 是伪目标、每次敲 `make` 都会被检查，但它的依赖 `calc` 依然是普通文件目标，仍然严格遵守时间戳增量规则——因此 `.PHONY: all` **不会** 导致代码每次都被重新编译。

---

## 四、在容器里动手验证 6 种场景

打开 **开发容器（Host）** 终端，进入本实验目录逐一验证：

```bash
cd labs/01-build-systems/01-make-mental-model
```

### 场景 1：首次执行 `make` 并运行程序

```bash
make
./calc
```

实测输出：

```text
gcc -c main.c -o main.o
gcc -c math_ops.c -o math_ops.o
gcc -c format.c -o format.o
gcc main.o math_ops.o format.o -o calc
[CALC] 6 + 7 = 13
[CALC] 6 * 7 = 42
```

四个文件都不存在，于是三个 `.c` 依次编译为 `.o`，最后链接出 `calc`。

### 场景 2：不做任何修改，紧接着再执行一次 `make`

```bash
make
```

实测输出：

```text
make: Nothing to be done for 'all'.
```

所有目标文件都比它们的依赖新，`make` 零编译直接返回。

### 场景 3：只改动 `math_ops.c` 一个源文件

用 `touch` 更新 `math_ops.c` 的修改时间，模拟编辑过该文件：

```bash
touch math_ops.c
make
```

实测输出：

```text
gcc -c math_ops.c -o math_ops.o
gcc main.o math_ops.o format.o -o calc
```

`main.o` 和 `format.o` 被直接复用，只重编了 `math_ops.o` 并重新链接了 `calc`。

### 场景 4：改动被多个文件共用的头文件 `math_ops.h`

回看前面的引用关系图：`main.c` 和 `math_ops.c` 都包含了 `math_ops.h`，而 `format.c` 没有包含它。现在更新 `math_ops.h`：

```bash
touch math_ops.h
make
```

实测输出：

```text
gcc -c main.c -o main.o
gcc -c math_ops.c -o math_ops.o
gcc main.o math_ops.o format.o -o calc
```

`make` 精确找出了受 `math_ops.h` 影响的 `main.o` 和 `math_ops.o` 重新编译，完全无关的 `format.o` 依然跳过。

### 场景 5：用 `make --trace` 让 `make` 说出重编原因

排查复杂工程“为什么某个文件被重编了”时，加上 `--trace` 参数可以直接看到 `make` 的决策理由：

```bash
touch format.c
make --trace
```

实测输出：

```text
Makefile:16: update target 'format.o' due to: format.c
gcc -c format.c -o format.o
Makefile:6: update target 'calc' due to: format.o
gcc main.o math_ops.o format.o -o calc
```

输出明确指出了行号与因果链：因为 `format.c` 更新了，触发第 16 行规则重编 `format.o`；接着因为 `format.o` 更新了，触发第 6 行规则重新链接 `calc`。

### 场景 6：用 `make -nB` 预览全量构建命令（干跑模式）

- `-n`（`--just-print` / dry-run）：只打印将要执行的命令，**不真正运行**；
- `-B`（`--always-make`）：假定所有目标都过期，强制完整走一遍。

两个参数合起来，是阅读陌生 Makefile 时最安全的“透视镜”：

```bash
make -nB
```

实测输出：

```text
gcc -c main.c -o main.o
gcc -c math_ops.c -o math_ops.o
gcc -c format.c -o format.o
gcc main.o math_ops.o format.o -o calc
```

最后清理本实验生成的产物：

```bash
make clean
```

---

## 五、当前这版 Makefile 解决了什么、还差什么？

把目前的能力与不足摆在一起看：

| 能力项                                      | 当前状态                                                        |
| ------------------------------------------- | --------------------------------------------------------------- |
| 多文件拆分编译与链接                        | ✅ 已支持                                                       |
| 基于时间戳的增量编译                        | ✅ 已支持                                                       |
| 显式头文件变动触发重编                      | ✅ 已支持                                                       |
| 一键安全清理（`.PHONY`）                  | ✅ 已支持                                                       |
| 统一修改编译器或编译选项（如 `-g -Wall`） | ❌ 尚未解决（`gcc` 硬编码了 4 处，改一次要改 4 行）           |
| 新增源文件时免写重复编译规则                | ❌ 尚未解决（3 个 `.c` 就手写了 3 段几乎雷同的 `gcc -c`）   |
| 源码与 `.o` 构建产物分目录存放            | ❌ 尚未解决（所有 `.o` 都散落在源码同级目录）                 |
| 自动分析 `#include` 头文件依赖            | ❌ 尚未解决（目前靠人肉把 `.h` 手抄在每条规则后面，极易漏写） |

看清前两个痛点——**硬编码编译器参数** 与 **大量重复的 `.c → .o` 编译规则**——下一节我们就引入 **变量、自动变量与模式规则**，把这份啰嗦的 Makefile 提炼得干净利落。

---

## 六、本节速查与练习

### 语法与命令速查

| 语法 / 命令                                 | 说明                                              |
| ------------------------------------------- | ------------------------------------------------- |
| `target: prerequisites` + `<TAB>recipe` | Makefile 基本规则结构（命令行必须以 Tab 缩进）    |
| `# 注释内容`                              | 单行注释                                          |
| `.PHONY: all clean`                       | 声明不对应磁盘真实文件的伪目标                    |
| `make` / `make all`                     | 从默认目标出发增量构建                            |
| `make format.o`                           | 仅构建指定的单个中间目标                          |
| `make clean`                              | 执行清理规则                                      |
| `make --trace`                            | 打印每个目标被触发更新的具体依赖原因              |
| `make -n` / `make -nB`                  | 只打印命令不执行 / 假定全部过期并预览完整构建命令 |

### 动手试试看

1. 先执行 `make clean`，然后运行 `make math_ops.o`，用 `ls -l` 看看目录里生成了哪些文件、`calc` 有没有被生成。
2. 把 [Makefile](Makefile) 最后一行 `.PHONY: all clean` 临时注释掉，执行 `make` 生成产物后，运行 `touch clean && make clean`，亲眼验证一次伪目标缺失导致的失效现象；验证完毕后执行 `rm -f clean` 并恢复 `.PHONY: all clean` 和 `make clean`。
3. 尝试给 [math_ops.h](math_ops.h) 和 [math_ops.c](math_ops.c) 新增一个减法函数 `int sub_int(int a, int b)`，并在 [main.c](main.c) 中调用它，运行 `make --trace` 观察哪些文件被重编了（完成后可用 `git checkout -- .` 恢复原文件）。

### 常见报错排查

| 报错信息                                                                  | 原因                                                        | 解决方法                                          |
| ------------------------------------------------------------------------- | ----------------------------------------------------------- | ------------------------------------------------- |
| `Makefile:6: *** missing separator.  Stop.`                             | 第 6 行命令前面用了空格而不是 Tab 键                        | 把命令行缩进替换为真实的 Tab 键                   |
| `make: *** No rule to make target 'math_op.c', needed by 'math_ops.o'.` | 依赖文件名拼写错误，且磁盘上没有该文件                      | 核对规则右侧依赖文件名与实际文件名是否一致        |
| `make: 'clean' is up to date.`                                          | 目录中存在名为 `clean` 的文件，且未声明 `.PHONY: clean` | 删除多余的 `clean` 文件并补上 `.PHONY: clean` |

---

## 下一步

继续进入 [实验 02：变量、自动变量、模式规则与输出控制](../02-vars-and-pattern-rules/)，消除这份 Makefile 里的所有硬编码与重复规则。
