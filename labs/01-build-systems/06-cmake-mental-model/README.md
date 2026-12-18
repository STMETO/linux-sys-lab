# 实验 06：为什么需要 CMake —— 元构建模型与第一个 CMake 工程

> 🎯 **目标**：建立 CMake“元构建系统（构建文件生成器）”的核心心智模型，掌握源码外构建（`cmake -S . -B build` → `cmake --build build`）、最小现代 `CMakeLists.txt` 的逐行含义、`CMakeCache.txt` 缓存机制、`-G Ninja` 后端切换，以及免 `bear` 直接生成 `compile_commands.json`。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 25 分钟
>
> 📖 **前置要求**：[实验 05：静态库、多模块工程与链接顺序排障](../05-multi-dir-and-link-order/)

---

## 一、CMake 到底是什么？先把角色分清

在实验 05 结尾，我们看到了纯手写 Makefile 在大型项目里的三个瓶颈：多库之间的头文件路径与链接顺序全靠人肉维护、外部第三方库查找与导出安装繁琐、跨平台与多构建后端切换成本高。

CMake 就是为了解决这些问题而生的，但在写第一行 `CMakeLists.txt` 之前，必须先打破一个最常见的误解：

> **CMake 不是编译器（它不替代 `gcc`/`clang`），也不是直接调度编译的构建工具（它不替代 `make`/`ninja`）。**
>
> **CMake 是一个“构建文件生成器（Meta-Build System）”** —— 你用高层、跨平台的语言写一份 `CMakeLists.txt`，CMake 读取它之后，自动为你生成底层真正干活的 `Makefile` 或 `build.ninja`！

把整条链路里的各个角色摆在一张表里，和实验 01 的 `make` 链路对照着看就一目了然：

| 角色                           | 职责                                                                                                               | 类比           |
| ------------------------------ | ------------------------------------------------------------------------------------------------------------------ | -------------- |
| `CMakeLists.txt`             | 你手写的高层工程蓝图（声明有哪些库、可执行程序与依赖关系）                                                         | 建筑设计图纸   |
| `cmake`                      | **配置与生成阶段**：探测编译器与环境，把 `CMakeLists.txt` 翻译成具体平台的 `Makefile` 或 `build.ninja` | 施工方案生成师 |
| `Makefile` / `build.ninja` | 由 CMake **自动生成** 在 `build/` 里的底层构建脚本（无需手动编辑）                                         | 具体施工任务单 |
| `make` / `ninja`           | **构建阶段**：读取自动生成的任务单，按依赖和时间戳并行调度编译器                                             | 现场施工调度员 |
| `gcc` / `clang` / `ld`   | 实际执行预处理、编译、汇编和链接                                                                                   | 真正干活的工人 |

整个流程清晰地分为 **配置生成（Configure + Generate）** 与 **实际构建（Build）** 两大阶段：

```mermaid
flowchart TD
    SRC["CMakeLists.txt + 源码 (.c / .h)"] -->|"阶段 1: cmake -S . -B build"| CFG["CMake 配置与生成"]
    CFG --> CACHE["build/CMakeCache.txt (保存探测结果与选项)"]
    CFG -->|"默认生成器 Unix Makefiles"| MK["build/Makefile"]
    CFG -->|"指定 -G Ninja"| NJ["build/build.ninja"]

    MK -->|"阶段 2: cmake --build build"| RUN1["调用 make -> 调度 gcc / ld"]
    NJ -->|"阶段 2: cmake --build build-ninja"| RUN2["调用 ninja -> 并行调度 gcc / ld"]

    RUN1 --> BIN["生成可执行程序 calc"]
    RUN2 --> BIN

    style CFG fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style CACHE fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style MK fill:#fef3c7,stroke:#d97706,color:#78350f
    style NJ fill:#fef3c7,stroke:#d97706,color:#78350f
    style BIN fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 什么是“源码外构建（Out-of-Source Build）”？

CMake 在配置阶段会生成 `CMakeCache.txt`、`CMakeFiles/`、`Makefile` 等大量中间文件。如果直接站在源码根目录运行老式命令 `cmake .`，这些文件会和你的 `.c`、`.h` 彻底搅成一团，事后极难清理。

现代 CMake（3.13+）推荐始终使用 **`-S`（Source 目录）** 和 **`-B`（Build 目录）** 显式隔离：

```bash
cmake -S . -B build       # 读取当前目录(.)的 CMakeLists.txt，把所有生成物放进 build/
cmake --build build       # 统一构建命令：自动识别 build/ 里是 Makefile 还是 build.ninja
```

只要坚持源码外构建，想彻底重来时只需一条 `rm -rf build`，源码目录永远一尘不染。

---

## 二、先整体认识第一份现代 `CMakeLists.txt`

本实验复用最熟悉的计算器小工程，目录结构非常干净：

```text
06-cmake-mental-model/
├── CMakeLists.txt       # CMake 工程描述文件（文件名大小写严格固定！）
├── include/
│   └── calc.h           # 声明 add_int()、mul_int()、print_result()
└── src/
    ├── main.c           # 主入口
    ├── math_ops.c       # 加法、乘法实现
    └── format.c         # 统一格式打印实现
```

打开 [CMakeLists.txt](CMakeLists.txt)，全文有效语句只有 6 条：

```cmake
# 1. 声明本工程所需的最低 CMake 版本（同时决定 CMake 内部策略行为）
cmake_minimum_required(VERSION 3.16)

# 2. 定义工程名称、版本号与语言（指定 LANGUAGES C 可跳过 C++ 编译器探测）
project(calc_demo VERSION 1.0.0 LANGUAGES C)

# 3. 声明一个名为 calc 的可执行程序目标及其源文件列表
add_executable(calc
    src/main.c
    src/math_ops.c
    src/format.c
)

# 4. 声明该目标需要 C11 语言标准
target_compile_features(calc PRIVATE c_std_11)

# 5. 为 calc 目标添加头文件搜索目录（等价于 gcc 的 -Iinclude）
target_include_directories(calc PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# 6. 为 calc 目标添加调试与警告编译选项
target_compile_options(calc PRIVATE
    -g
    -O0
    -Wall
    -Wextra
)
```

先通过总览表看清这 6 条命令的分工：

| 序号 | CMake 命令                     | 作用                                       | 对应 Makefile 中的哪块工作                               |
| ---- | ------------------------------ | ------------------------------------------ | -------------------------------------------------------- |
| ①   | `cmake_minimum_required`     | 限定最低版本并锁定 CMake 行为策略          | 无对应（CMake 特有）                                     |
| ②   | `project`                    | 命名工程、设置版本号并探测 C 编译器        | 手动配置 `CC`                                          |
| ③   | `add_executable`             | 声明可执行程序目标 `calc` 与 `.c` 源码 | `TARGET`、`SRCS`、`OBJS`、模式规则与链接规则全包了 |
| ④   | `target_compile_features`    | 可移植地要求 C11 语法标准                  | 手动加 `-std=c11`                                      |
| ⑤   | `target_include_directories` | 给 `calc` 附加头文件搜索路径             | `CPPFLAGS += -Iinclude`                                |
| ⑥   | `target_compile_options`     | 给 `calc` 附加编译器选项                 | `CFLAGS += -g -O0 -Wall -Wextra`                       |

---

## 三、逐行拆解 `CMakeLists.txt` 的 6 条核心语句

### 3.1 `cmake_minimum_required(VERSION 3.16)`

这条语句必须放在顶层 `CMakeLists.txt` 的第一行，它同时做两件事：

1. **版本门禁**：如果读者的机器上只装了过旧的 CMake（比如 3.10），配置阶段立刻报错提示升级，而不是跑到一半报莫名其妙的语法错；
2. **锁定策略（Policies）**：CMake 演进过程中修正过不少历史行为，写 `VERSION 3.16` 等于告诉新版 CMake（例如本容器里的 `3.22.1`）：“请按 3.16+ 的现代行为规则来解析我的工程”。

---

### 3.2 `project(calc_demo VERSION 1.0.0 LANGUAGES C)`

这条语句定义了工程身份，执行时 CMake 会自动完成三件事：

1. 自动设置几个内置变量供后续使用，例如 `PROJECT_NAME` 变成 `calc_demo`，`PROJECT_VERSION` 变成 `1.0.0`（实验 08 会用它自动生成 `config.h` 里的版本号宏！）；
2. **探测并验证编译器**：根据 `LANGUAGES C`，去系统里找可用的 C 编译器（默认找到 `/usr/bin/cc`，即 GNU GCC 11.4.0），编译一个微型测试程序确认编译器工作正常；
3. **为什么要显式写 `LANGUAGES C`？** 如果省略 `LANGUAGES`，CMake 默认同时探测 `C` 和 `CXX`（C++）两套编译器。纯 C 工程写上 `LANGUAGES C`，既能加快配置速度，也能在没有安装 `g++` 的精简机器上正常通过。

---

### 3.3 `add_executable(calc src/main.c src/math_ops.c src/format.c)`

这一行在 CMake 里创建了一个名为 **`calc`** 的 **目标（Target）**。

注意 CMake 的语法特点：命令名不区分大小写（业界统一用小写），参数之间用 **空格或换行** 分隔（不需要逗号，也不需要像 Makefile 那样在行尾写 `\` 续行！）。

对比我们在实验 01 ~ 04 里为了编译这 3 个 `.c` 文件手写的 Makefile：

- 不需要手写 `OBJS := $(patsubst ...)`；
- 不需要手写 `mkdir -p $(@D)`；
- 不需要手写 `$(BUILD)/%.o: src/%.c` 模式规则；
- **甚至连实验 03 费劲配好的 `-MMD -MP` 和 `-include $(DEPS)` 都不用手写！**

后文用 `--verbose` 展开实际命令时你会亲眼看到，CMake 已经替你自动在底层 `Makefile` 里注入了完整的 `-MD -MT ... -MF ...d` 头文件依赖追踪！

---

### 3.4 `target_compile_features(calc PRIVATE c_std_11)`

声明 `calc` 这个目标至少需要 C11 标准支持。CMake 会根据当前实际使用的编译器（GCC、Clang 还是 MSVC）自动翻译成对应的命令行参数（例如对 GCC/Clang 在需要时自动补上 `-std=gnu11`），比手写死编译器专属参数更具可移植性。

---

### 3.5 `target_include_directories(calc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)`

这里出现了两个 CMake 核心语法细节：

1. **变量引用语法：`${变量名}`（花括号！）**

   - Makefile 引用变量用圆括号 `$(VAR)`；
   - **CMake 引用变量用花括号 `${VAR}`**。
   - `${CMAKE_CURRENT_SOURCE_DIR}` 是 CMake 的内置变量，展开为 **当前正在解析的这份 `CMakeLists.txt` 所在的绝对目录路径**（在本容器中展开为 `/home/debug-learning-lab/labs/01-build-systems/06-cmake-mental-model`），拼接 `/include` 后就传给编译器 `-I.../include`。

   | 常用内置路径变量                | 含义                                                                   |
   | ------------------------------- | ---------------------------------------------------------------------- |
   | `${CMAKE_SOURCE_DIR}`         | 最顶层 `CMakeLists.txt` 所在的源码根目录                             |
   | `${CMAKE_BINARY_DIR}`         | 最顶层对应的构建输出根目录（即 `-B build` 指定的目录）               |
   | `${CMAKE_CURRENT_SOURCE_DIR}` | **当前** `CMakeLists.txt` 所在目录（多目录工程强烈推荐用它！） |
   | `${CMAKE_CURRENT_BINARY_DIR}` | **当前** `CMakeLists.txt` 对应的构建输出子目录                 |
2. **`PRIVATE` 关键字的作用**：
   现代 CMake 的所有 `target_*` 命令都必须指定作用域关键字（`PRIVATE` / `PUBLIC` / `INTERFACE`）。对于 `calc` 这样一个最终的可执行程序，没有其他目标会去“链接”它，因此它的头文件、编译选项全部写 **`PRIVATE`**（表示“仅供 `calc` 自己编译时使用”）。下一节实验 07 拆分多个库时，我们会彻底拆解 `PUBLIC`、`PRIVATE`、`INTERFACE` 三者的传播规则。

---

### 3.6 `target_compile_options(calc PRIVATE -g -O0 -Wall -Wextra)`

将调试符号 `-g`、关闭优化 `-O0` 与警告选项 `-Wall -Wextra` 精准绑定在 `calc` 目标上。

> **为什么现代 CMake 强调 `target_*` 系列命令，而不推荐老教程里的 `include_directories()` / `add_compile_options()`？**
> 因为不带 `target_` 前缀的旧命令是 **全局生效** 的——一旦你在顶层写了 `add_compile_options(-Werror)`，连带后面引入的第三方开源库也会被迫开启 `-Werror` 而编译炸掉；而 `target_*` 把每个配置精确隔离在单个目标上，互不污染。

---

## 四、读懂 `build/CMakeCache.txt` 与 `-D` 缓存机制

第一次运行完 `cmake -S . -B build` 后，`build/` 目录里除了生成 `Makefile`，还会出现一个极其重要的文件：**`build/CMakeCache.txt`**。

### 4.1 缓存文件里到底存了什么？

`CMakeCache.txt` 记录了配置阶段耗时探测到的结果（例如编译器路径、工具链特性、当前生成器）以及你通过 `-D` 传入的配置项，每条记录的格式固定为 **`变量名:类型=值`**：

```text
CMAKE_BUILD_TYPE:STRING=
CMAKE_C_COMPILER:FILEPATH=/usr/bin/cc
CMAKE_EXPORT_COMPILE_COMMANDS:BOOL=
CMAKE_GENERATOR:INTERNAL=Unix Makefiles
```

以后当你修改了 `CMakeLists.txt` 重新运行 `cmake -S . -B build` 时，CMake 直接复用 `CMakeCache.txt` 里的探测结果（不再重复探测编译器），因此二次配置只需不到 0.2 秒。

### 4.2 命令行 `-D` 传参以及新手最容易撞上的两个缓存坑

在命令行通过 `-D变量名=值` 可以向 CMake 传入缓存变量，例如：

```bash
cmake -S . -B build-clang -G Ninja -DCMAKE_C_COMPILER=clang
```

关于 `CMakeCache.txt`，务必记住两条铁律：

1. **`-D` 传入的值会被持久化记进 `CMakeCache.txt`**：下次你在同一个 `build/` 目录里再跑 `cmake -S . -B build` 时，即使不写 `-D...`，上次传过的缓存值依然生效。
2. **同一个 `build/` 目录不能中途换生成器 `-G` 或换编译器**：一旦 `build/CMakeCache.txt` 里写死了 `CMAKE_GENERATOR:INTERNAL=Unix Makefiles`，你再对同一个 `build/` 执行 `cmake -S . -B build -G Ninja`，CMake 会直接报错拒绝！
   - **正确做法**：不同生成器或不同编译器，各用各的构建目录（如 `-B build`、`-B build-ninja`、`-B build-clang`），或者先 `rm -rf build` 再重新配置。

---

## 五、切换更快的构建后端：`-G Ninja` 与原生 `compile_commands.json`

### 5.1 `Unix Makefiles` vs `Ninja`

在 Linux 下，CMake 默认的生成器是 `Unix Makefiles`（生成 `build/Makefile`）。只要加上 **`-G Ninja`**，完全不需要改 `CMakeLists.txt` 里的任何一个字母，CMake 就会把同一份工程生成为 **`build-ninja/build.ninja`**！

| 对比项               | 默认 `Unix Makefiles`                       | `-G Ninja`                               |
| -------------------- | --------------------------------------------- | ------------------------------------------ |
| 在构建目录生成的脚本 | `Makefile`                                  | `build.ninja`                            |
| 默认并发行为         | 默认单核（需手动加 `--parallel` 或 `-j`） | **默认自动按 CPU 核心数全核并行**    |
| 构建进度输出         | `[ 25%] Building C object ...`              | 极简动态行 `[1/4] Building C object ...` |
| 大型工程增量空跑耗时 | 秒级（需递归解析大量 Makefile）               | 毫秒级（专为机器生成与极速增量设计）       |

而且无论底层用了哪种生成器，构建命令永远统一为 **`cmake --build <构建目录>`**，完全不需要记 `make` 还是 `ninja` 的差异参数（查完整编译器命令也统一用 `cmake --build <目录> --verbose` 或 `-v`）。

### 5.2 免 `bear` 原生生成 `compile_commands.json`

前面写 Makefile 时，为了给 VS Code 的 `clangd` 提供准确的 `-Iinclude` 跳转信息，我们需要借助 `bear -- make` 去拦截编译命令。

在 CMake 里，只需配置时加一个内置开关 **`-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`**，CMake 就会在配置完成的那一瞬间自动在构建目录里吐出标准的 `compile_commands.json`——**连编译都还没跑，`clangd` 就已经能识别全部头文件路径和宏定义了！**

---

## 六、在容器里动手验证 6 个场景

打开 **开发容器（Host）** 终端，进入本实验目录：

```bash
cd labs/01-build-systems/06-cmake-mental-model
```

### 场景 1：使用默认生成器（`Unix Makefiles`）配置、构建并运行

```bash
cmake -S . -B build
ls -1 build/
cmake --build build
./build/calc
```

实测输出：

```text
-- The C compiler identification is GNU 11.4.0
-- Detecting C compiler ABI info
-- Detecting C compiler ABI info - done
-- Check for working C compiler: /usr/bin/cc - skipped
-- Detecting C compile features
-- Detecting C compile features - done
-- Configuring done
-- Generating done
-- Build files have been written to: .../06-cmake-mental-model/build
```

`ls -1 build/` 看到 CMake 自动生成了 `Makefile` 与 `CMakeCache.txt`：

```text
CMakeCache.txt
CMakeFiles
Makefile
cmake_install.cmake
```

`cmake --build build` 与运行输出：

```text
[ 25%] Building C object CMakeFiles/calc.dir/src/main.c.o
[ 50%] Building C object CMakeFiles/calc.dir/src/math_ops.c.o
[ 75%] Building C object CMakeFiles/calc.dir/src/format.c.o
[100%] Linking C executable calc
[100%] Built target calc
[CALC] 6 + 7 = 13
[CALC] 6 * 7 = 42
```

### 场景 2：验证 CMake 内置的自动头文件依赖

我们在 `CMakeLists.txt` 里一行 `-MMD -MP` 都没写，现在刷新 `include/calc.h` 再构建：

```bash
touch include/calc.h
cmake --build build
```

实测输出：

```text
Consolidate compiler generated dependencies of target calc
[ 25%] Building C object CMakeFiles/calc.dir/src/main.c.o
[ 50%] Building C object CMakeFiles/calc.dir/src/math_ops.c.o
[ 75%] Building C object CMakeFiles/calc.dir/src/format.c.o
[100%] Linking C executable calc
[100%] Built target calc
```

所有包含 `calc.h` 的三个源文件全部自动重编了！

### 场景 3：用 `--verbose` 透视 CMake 在底层生成的真实 `gcc` 命令

```bash
cmake --build build --clean-first --verbose
```

在输出中可以看到 CMake 悄悄替你写好的底层编译命令（等价于实验 03 手写的一整套 `-MMD -MP` 机制）：

```text
/usr/bin/cc -I.../06-cmake-mental-model/include -g -O0 -Wall -Wextra \
    -MD -MT CMakeFiles/calc.dir/src/main.c.o \
    -MF CMakeFiles/calc.dir/src/main.c.o.d \
    -o CMakeFiles/calc.dir/src/main.c.o \
    -c .../06-cmake-mental-model/src/main.c
```

### 场景 4：检视 `build/CMakeCache.txt`

```bash
grep -E "^(CMAKE_GENERATOR|CMAKE_C_COMPILER|CMAKE_BUILD_TYPE|CMAKE_EXPORT_COMPILE_COMMANDS):" build/CMakeCache.txt
```

实测输出：

```text
CMAKE_BUILD_TYPE:STRING=
CMAKE_C_COMPILER:FILEPATH=/usr/bin/cc
CMAKE_EXPORT_COMPILE_COMMANDS:BOOL=
CMAKE_GENERATOR:INTERNAL=Unix Makefiles
```

### 场景 5：一键切换 `-G Ninja` 并导出 `compile_commands.json`

```bash
cmake -S . -B build-ninja -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
ls -1 build-ninja/
cmake --build build-ninja
./build-ninja/calc
head -n 10 build-ninja/compile_commands.json
```

实测输出：

```text
CMakeCache.txt
CMakeFiles
build.ninja
cmake_install.cmake
compile_commands.json
[1/4] Building C object CMakeFiles/calc.dir/src/math_ops.c.o
[2/4] Building C object CMakeFiles/calc.dir/src/main.c.o
[3/4] Building C object CMakeFiles/calc.dir/src/format.c.o
[4/4] Linking C executable calc
[CALC] 6 + 7 = 13
[CALC] 6 * 7 = 42
```

### 场景 6：在独立目录用 `-DCMAKE_C_COMPILER=clang` 切换编译器并清理

```bash
cmake -S . -B build-clang -G Ninja -DCMAKE_C_COMPILER=clang
cmake --build build-clang -v
rm -rf build build-ninja build-clang
```

可以看到 CMake 识别出 `Clang 14.0.0` 并自动调用 `/usr/bin/clang` 完成全部编译与链接；最后删除三个 `build*` 目录即可把现场清得干干净净。

---

## 七、当前这版单目标 CMake 的边界

把本节已经拿到的能力和尚未展开的多模块问题列出来：

| 工程能力                                                                                     | 当前状态                                                                        |
| -------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------- |
| 源码外隔离构建（`-S . -B build`）与一键清理                                                | ✅ 已支持                                                                       |
| 自动头文件依赖追踪与目录创建（免手写 `-MMD`、`mkdir`）                                   | ✅ 已支持                                                                       |
| 零改配置无缝切换 `Unix Makefiles` 与 `Ninja` 后端                                        | ✅ 已支持                                                                       |
| 原生导出 `compile_commands.json` 供 `clangd` 跳转                                        | ✅ 已支持                                                                       |
| **多目录工程拆分成多个独立静态库 Target（如 `libs/core`、`libs/codec`、`app`）** | ❌ **尚未展开**                                                           |
| **通过 `PUBLIC / PRIVATE / INTERFACE` 让头文件与静态库依赖顺序自动传播**             | ❌ **尚未展开**（目前只用到了 `PRIVATE`）                               |
| **Debug / Release / ASan 构建类型切换与条件编译配置**                                  | ❌ **尚未展开**（目前 `-g -O0` 仍写死在 `target_compile_options` 中） |

下一节（实验 07：`07-cmake-targets-and-visibility`），我们就直接把实验 05 那个 **`libs/core` + `libs/codec` + `app` 三模块工程** 迁进现代 CMake，拆透 `add_subdirectory`、`add_library` 与 `PUBLIC / PRIVATE / INTERFACE` 的依赖传播机制，亲眼见证 CMake 如何自动帮你搞定头文件路径和静态库链接顺序。

---

## 八、本节速查与练习

### 常用命令与语法速查

| 命令 / 语法                                     | 作用                                                         |
| ----------------------------------------------- | ------------------------------------------------------------ |
| `cmake -S . -B build`                         | 配置并生成默认构建系统（源码目录 `.`，输出目录 `build`） |
| `cmake -S . -B build-ninja -G Ninja`          | 指定使用 Ninja 作为底层构建后端                              |
| `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`          | 配置时自动生成 `compile_commands.json`                     |
| `-DCMAKE_C_COMPILER=clang`                    | 指定 C 编译器（需在全新构建目录使用）                        |
| `cmake --build build`                         | 跨后端统一构建命令（自动调用 `make` 或 `ninja`）         |
| `cmake --build build --verbose`（或 `-v`）  | 打印底层执行的完整编译器命令                                 |
| `cmake --build build --clean-first`           | 先清理目标再重新构建                                         |
| `cmake --build build --parallel`（或 `-j`） | 并行构建（对 `Unix Makefiles` 尤其有用；Ninja 默认已并行） |
| `${CMAKE_CURRENT_SOURCE_DIR}`                 | 当前 `CMakeLists.txt` 所在的绝对目录路径                   |

### 动手试试看

1. 故意触发一次生成器冲突报错：先运行 `cmake -S . -B build`（默认 Makefiles），再对同一个目录运行 `cmake -S . -B build -G Ninja`，阅读 CMake 报出的明确错误提示，再用 `rm -rf build` 恢复。
2. 执行 `cmake -S . -B build -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON` 后，用 `ln -sf build/compile_commands.json compile_commands.json` 在实验根目录建一条软链接，在 VS Code 中打开 `src/main.c` 对 `add_int` 按 `F12` 验证 `clangd` 跳转（测完记得 `rm -rf build compile_commands.json`）。
3. 翻看自动生成的 `build/CMakeFiles/calc.dir/flags.make`（使用默认 Makefiles 生成器时），看看你在 `CMakeLists.txt` 里写的 `target_include_directories` 和 `target_compile_options` 是怎样被翻译成底层 Makefile 变量的。

### 常见报错排查

| 报错信息                                                                                                 | 原因                                                                   | 解决方法                                                       |
| -------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------- | -------------------------------------------------------------- |
| `CMake Error: Error: generator : Ninja / Does not match the generator used previously: Unix Makefiles` | 在已存在 `CMakeCache.txt` 的旧目录里切换了 `-G` 生成器             | 删除旧目录 `rm -rf build` 或换一个新目录 `-B build-ninja`  |
| `CMake Error: The source directory ... does not appear to contain CMakeLists.txt`                      | `-S` 路径指错了，或文件名拼写大小写不对（必须是 `CMakeLists.txt`） | 核对当前目录和文件名大小写（`CM` 和 `L` 大写）             |
| `target_include_directories called with invalid arguments`                                             | 漏写了 `PRIVATE` / `PUBLIC` / `INTERFACE` 作用域关键字           | 在目标名与路径之间补上作用域关键字（可执行程序填 `PRIVATE`） |

---

## 下一步

继续进入实验 07（Target 思维、多目录工程与 `PUBLIC / PRIVATE / INTERFACE` 传播规则），把实验 05 的三模块静态库工程迁移到现代 CMake。
