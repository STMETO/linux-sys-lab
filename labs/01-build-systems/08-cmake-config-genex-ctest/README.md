# 实验 08：构建模式、`configure_file`、生成器表达式与 `CTest`

> 🎯 **目标**：在实验 07 的四模块工程基础上，移除写死的 `-g -O0`，学会用 `CMAKE_BUILD_TYPE` 管理 Debug / Release 模式、用 `configure_file()` 将 CMake 版本号与开关自动生成为构建期 C 头文件 `syslab_config.h`、用生成器表达式 `$<...>` 按编译器/构建模式/开关动态展开编译和链接参数，并用 `CTest` 接入自动化单元测试与命令行集成测试。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 35 分钟
>
> 📖 **前置要求**：[实验 07：Target 思维、多目录工程与 PUBLIC / PRIVATE / INTERFACE](../07-cmake-targets-and-visibility/)

---

## 一、工程全貌与顶层入口：从写死参数到可配置工程

在实验 07 中，`libs/common/CMakeLists.txt` 把 `-g -O0` 写死在了编译选项里：无法切换到带优化的 `Release` 构建，没法在 C 代码里读到 CMake 的版本号或功能开关，也没有自动化测试。

本实验沿着实验 07 的目录骨架只新增了两处结构：**配置头文件模板 `cmake/syslab_config.h.in`** 与 **测试目录 `tests/`**：

```text
08-cmake-config-genex-ctest/
├── CMakeLists.txt                     # 顶层入口：默认构建模式、工程开关、接入 CTest
├── cmake/
│   └── syslab_config.h.in             # C 头文件模板（供 configure_file 生成 build/.../syslab_config.h）
├── libs/
│   ├── common/                        # 调用 configure_file + 生成器表达式管理全部公共选项
│   │   ├── CMakeLists.txt
│   │   └── include/common_defs.h
│   ├── core/                          # log.c 根据 syslab_config.h 中的 SYSLAB_ENABLE_LOG 开关日志
│   │   ├── CMakeLists.txt
│   │   ├── include/core.h
│   │   └── src/{core_internal.h, log.c, checksum.c}
│   ├── codec/                         # 增加 snprintf 溢出保护，便于单元测试覆盖边界条件
│   │   ├── CMakeLists.txt
│   │   ├── include/codec.h
│   │   └── src/codec.c
├── app/                               # 打印版本号、构建模式与开关状态，并编码一帧数据
│   ├── CMakeLists.txt
│   └── main.c
└── tests/                             # 新增：单元测试 test_codec 与 CTest 注册脚本
    ├── CMakeLists.txt
    └── test_codec.c
```

### 先看顶层入口 [CMakeLists.txt](CMakeLists.txt)

```cmake
cmake_minimum_required(VERSION 3.16)
project(config_genex_demo VERSION 1.2.0 LANGUAGES C)

# 单配置生成器（Make / Ninja）未传 -DCMAKE_BUILD_TYPE 时默认给 Debug，避免优化和调试信息都为空
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING
        "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

# 工程配置开关（存入 CMakeCache.txt，配置期可用 -D<名>=ON/OFF 覆盖）
option(SYSLAB_ENABLE_LOG  "Enable core_log() stdout output" ON)
option(SYSLAB_ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

# 引入官方 CTest 模块：自动声明 option(BUILD_TESTING ... ON) 并在开启时调用 enable_testing()
include(CTest)

add_subdirectory(libs/common)
add_subdirectory(libs/core)
add_subdirectory(libs/codec)
add_subdirectory(app)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
```

逐一拆解这里新出现的三个写法：

### 1.1 `CMAKE_BUILD_TYPE` 与单配置默认兜底

CMake 内置了四种标准构建模式，在 GCC 下对应的默认编译参数如下：

| `CMAKE_BUILD_TYPE` | GCC 默认附加参数    | 典型用途                                                                |
| -------------------- | ------------------- | ----------------------------------------------------------------------- |
| `Debug`            | `-g`              | 日常开发与 GDB 调试（保留完整符号、不做优化）                           |
| `Release`          | `-O3 -DNDEBUG`    | 正式发布（开启高强度优化，并定义 `NDEBUG` 关闭 `assert()`）         |
| `RelWithDebInfo`   | `-O2 -g -DNDEBUG` | 线上性能剖析（兼顾 `-O2` 性能与调试符号，适合配合 `perf` / 火焰图） |
| `MinSizeRel`       | `-Os -DNDEBUG`    | 嵌入式 Flash 空间吃紧时优先缩小体积                                     |

注意一个常见坑：使用 Linux 下的单配置生成器（`Unix Makefiles` 或 `Ninja`）时，**如果你执行 `cmake -S . -B build` 时漏写了 `-DCMAKE_BUILD_TYPE=...`，它的默认值其实是空字符串 `""`**——既没有 `-g` 也没有 `-O2`。

因此顶层习惯加上这三行兜底逻辑：

- **`NOT CMAKE_BUILD_TYPE`**：检查用户有没有手动指定构建模式；
- **`NOT CMAKE_CONFIGURATION_TYPES`**：判断当前不是多配置生成器（如 Visual Studio / Xcode，它们会预先设置 `CMAKE_CONFIGURATION_TYPES`，而不在配置期固定单个 `CMAKE_BUILD_TYPE`）；
- **`set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "<说明>" FORCE)`**：把 `"Debug"` 写入 `CMakeCache.txt`（类型标记为 `STRING`；因为 CMake 初始化时已经创建了空的缓存条目 `CMAKE_BUILD_TYPE=""`，需要加上 `FORCE` 才能覆写为空的初始值）。

### 1.2 两个 `option()` 功能开关

- `SYSLAB_ENABLE_LOG`（默认 `ON`）：控制 `core_log()` 是否向标准输出打印日志；
- `SYSLAB_ENABLE_ASAN`（默认 `OFF`）：控制是否给所有模块统一开启 AddressSanitizer + UndefinedBehaviorSanitizer（`-fsanitize=address,undefined`）。

### 1.3 `include(CTest)` 与 `if(BUILD_TESTING)`

- **`include(<模块名>)`**：加载 CMake 自带或工程内的 `.cmake` 脚本模块。
- **`include(CTest)`** 是官方内置模块，它会自动做两件事：
  1. 定义一个名为 `BUILD_TESTING`、默认值为 `ON` 的 `option()` 开关；
  2. 当 `BUILD_TESTING` 为 `ON` 时，自动调用 **`enable_testing()`**，在构建根目录生成 `CTestTestfile.cmake` 供 `ctest` 命令读取。
- 紧接着用 `if(BUILD_TESTING) add_subdirectory(tests) endif()` 包裹测试目录，以后如果只需要编译发布包而不想编译测试代码，配置时传 `-DBUILD_TESTING=OFF` 就能整块跳过。

---

## 二、第一步：`cmake/syslab_config.h.in` 与 `libs/common` —— 自动生成配置头文件与生成器表达式

CMake 按顺序进入第一个子目录 `libs/common`。它承担两项核心任务：

1. 把顶层的版本号、构建模式和 `option()` 开关生成为一份 C 语言头文件 `syslab_config.h`；
2. 用 **生成器表达式（Generator Expressions）** 取代实验 07 写死的 `-g -O0`。

### 2.1 `syslab_config.h.in` 与 `configure_file()`：如何把 CMake 变量传给 C 源码？

#### 为什么需要 `configure_file()`？

先想一个最普通的 C 语言需求：我们希望程序里能知道当前版本号、当前是 `Debug` 还是 `Release`，还能控制是否开启日志打印。

如果不用构建系统，你只能手工写一份 `syslab_config.h`：

```c
#define SYSLAB_VERSION    "1.2.0"
#define SYSLAB_BUILD_TYPE "Debug"
#define SYSLAB_ENABLE_LOG 1
```

然后在 `log.c` 里通过 `#include "syslab_config.h"` 和 `#if SYSLAB_ENABLE_LOG` 来决定是否编译 `printf`。

但现在我们希望 **不用改任何 C 源码**，只靠一条配置命令就能切换日志开关：

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DSYSLAB_ENABLE_LOG=OFF
```

问题立刻来了：**CMake 的变量（来自 `project()`、`option()`、`set()` 或命令行 `-D`）和 C 语言的 `#define` 宏属于两套完全独立的体系**——就算两边变量名一模一样（都叫 `SYSLAB_ENABLE_LOG`），C 编译器根本看不到 CMake 里的变量。

**`configure_file()` 就是连接两者的“自动填模板工具”**：在 **Configure 配置期**，它读取当前的 CMake 变量值，把模板文件（`.h.in`）里的占位符自动填满，生成一份普通的 C 头文件 `.h` 放在构建目录中，供后续的 GCC / Clang 编译期预处理使用。

整条数据流如下：

```mermaid
flowchart LR
    SRC1["project() 版本号 / option() 开关 / 命令行 -D"] --> VAR["当前 CMake 变量"]
    VAR --> CF["Configure 期执行 configure_file()"]
    TPL["cmake/syslab_config.h.in (手写模板)"] --> CF
    CF --> GEN["build/.../generated/syslab_config.h (生成的普通 C 头文件)"]
    GEN --> INC["target_include_directories 暴露 generated/"]
    INC --> CC["Build 期 GCC 预处理 #include 与 #if"]

    style SRC1 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style VAR fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style CF fill:#fef3c7,stroke:#d97706,color:#78350f
    style GEN fill:#dcfce7,stroke:#16a34a,color:#14532d
    style CC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

#### 第一步：看手写模板 [cmake/syslab_config.h.in](cmake/syslab_config.h.in)

文件名后缀 `.in` 是工程里的命名惯例（input 的缩写），表示“这是等待 CMake 填充的输入模板，不能直接给 GCC 编译”：

```c
#ifndef SYSLAB_CONFIG_H
#define SYSLAB_CONFIG_H

/* 本文件由 CMake 的 configure_file() 自动生成到 build/ 目录，请勿手工修改 */
#define SYSLAB_VERSION       "@PROJECT_VERSION@"
#define SYSLAB_VERSION_MAJOR @PROJECT_VERSION_MAJOR@
#define SYSLAB_VERSION_MINOR @PROJECT_VERSION_MINOR@
#define SYSLAB_VERSION_PATCH @PROJECT_VERSION_PATCH@
#define SYSLAB_BUILD_TYPE    "@CMAKE_BUILD_TYPE@"

/* 下方两行由 CMake 根据布尔选项自动展开为 1 或 0（配合 #if 使用） */
#cmakedefine01 SYSLAB_ENABLE_LOG
#cmakedefine01 SYSLAB_ENABLE_ASAN

#endif /* SYSLAB_CONFIG_H */
```

模板里只有两种由 CMake 解析的特殊语法（GCC 并不认识它们）：

1. **`@变量名@`（文本替换）**：把对应 CMake 变量的当前字符串值直接填进来。其中 `PROJECT_VERSION`（`1.2.0`）、`PROJECT_VERSION_MAJOR`（`1`）、`PROJECT_VERSION_MINOR`（`2`）、`PROJECT_VERSION_PATCH`（`0`）都是顶层 `project(config_genex_demo VERSION 1.2.0 ...)` 自动派生出来的内置变量。
2. **`#cmakedefine01 <变量名>`（布尔转 0/1）**：
   - 当 CMake 变量为真（如 `ON`），展开为 `#define SYSLAB_ENABLE_LOG 1`；
   - 当 CMake 变量为假（如 `OFF`），展开为 `#define SYSLAB_ENABLE_LOG 0`。
   - 注意：因为假值时宏依然会被定义为 `0`（属于“已定义”），C 代码里必须用 **`#if SYSLAB_ENABLE_LOG`** 而不是 `#ifdef SYSLAB_ENABLE_LOG`。相比旧式 `#cmakedefine`（假值时注释为 `/* #undef ... */`），`#cmakedefine01` 配合 `#if` 可以在宏名拼写错误时被编译器警告捕获，更稳妥。

#### 第二步：看 [libs/common/CMakeLists.txt](libs/common/CMakeLists.txt) 里的 `configure_file()` 调用

```cmake
# 根据模板生成配置头文件到构建目录（绝不污染源码目录）
configure_file(
    ${CMAKE_SOURCE_DIR}/cmake/syslab_config.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/syslab_config.h
    @ONLY
)
```

它的基本格式为 `configure_file(<输入模板路径> <输出文件路径> [替换选项])`，拆解三个参数：

| 参数 | 实际展开含义 | 作用 |
|---|---|---|
| `${CMAKE_SOURCE_DIR}/cmake/syslab_config.h.in` | 顶层源码根目录下的 `cmake/syslab_config.h.in` | 指定手写模板文件 |
| `${CMAKE_CURRENT_BINARY_DIR}/generated/syslab_config.h` | 当前子目录在 `build/` 下的镜像路径，例如 `build-debug/libs/common/generated/syslab_config.h` | 指定自动生成的目标头文件位置 |
| `@ONLY` | 仅替换 `@VAR@` 形式，保留模板里可能出现的 `${VAR}` | 防止模板中的其它 `${...}` 语法被误改（不影响 `#cmakedefine01` 的处理） |

在默认配置（`CMAKE_BUILD_TYPE=Debug`、`SYSLAB_ENABLE_LOG=ON`、`SYSLAB_ENABLE_ASAN=OFF`）下，执行完 `cmake -S . -B build-debug`（此时尚未运行 `cmake --build` 编译任何 `.c`）就已经生成出真实的 `syslab_config.h`，对照如下：

| 模板 `cmake/syslab_config.h.in` 原文 | 生成产物 `build-debug/libs/common/generated/syslab_config.h` |
|---|---|
| `#define SYSLAB_VERSION "@PROJECT_VERSION@"` | `#define SYSLAB_VERSION "1.2.0"` |
| `#define SYSLAB_BUILD_TYPE "@CMAKE_BUILD_TYPE@"` | `#define SYSLAB_BUILD_TYPE "Debug"` |
| `#cmakedefine01 SYSLAB_ENABLE_LOG` | `#define SYSLAB_ENABLE_LOG 1` |
| `#cmakedefine01 SYSLAB_ENABLE_ASAN` | `#define SYSLAB_ENABLE_ASAN 0` |

#### 为什么必须生成到 `build/` 目录，而不是源码目录里？

因为同一份源码常常要同时维护多套独立配置——比如一边用 `build-debug/` 开日志调试，一边用 `build-release/` 关日志测性能：

```mermaid
flowchart TD
    TPL["同一份模板: cmake/syslab_config.h.in"] --> DBG["cmake -B build-debug -DSYSLAB_ENABLE_LOG=ON"]
    TPL --> REL["cmake -B build-release -DSYSLAB_ENABLE_LOG=OFF"]
    DBG --> H1["build-debug/.../generated/syslab_config.h (LOG=1)"]
    REL --> H2["build-release/.../generated/syslab_config.h (LOG=0)"]
    H1 --> A1["带日志的 Debug 程序"]
    H2 --> A2["静默日志的 Release 程序"]

    style TPL fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style H1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style H2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style A1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style A2 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

把生成产物放在 `${CMAKE_CURRENT_BINARY_DIR}/generated/` 下，两套构建目录各用各的 `syslab_config.h`，互不覆盖，也不会在 `git status` 里弄脏源码目录。

#### 延伸类比：它和 Linux 内核的 Kconfig 是一套思路

如果你接触过 Linux 内核或驱动编译，这套机制与 Kconfig 几乎一一对应：

| Linux 内核（Kconfig） | 本实验 CMake 工程 |
|---|---|
| `Kconfig` 定义配置开关 | `option()` 定义配置开关 |
| `make menuconfig` 选择开关 | `cmake -D...` 传入开关 |
| `.config` 持久化保存结果 | `CMakeCache.txt` 缓存配置结果 |
| 构建系统自动生成配置头文件 | `configure_file()` 自动生成配置头文件 |
| `include/generated/autoconf.h` | `build/.../generated/syslab_config.h` |
| `CONFIG_XXX` 供驱动 C 代码 `#if` 判断 | `SYSLAB_XXX` 供应用 C 代码 `#if` 判断 |

一句话分清四个对象的职责：

| 对象 | 作用 |
|---|---|
| `option()` | 在 CMake 中定义可配置的开关 |
| `syslab_config.h.in` | 手写模板，规定生成的头文件长什么样、哪些位置留空 |
| `configure_file()` | 在配置期读取 CMake 变量填充模板，生成真实文件（除了 `.h`，也可用于生成 `.conf`、`.json`、`.sh` 等任意文本配置） |
| `syslab_config.h` | 供 GCC / Clang 预处理使用的普通 C 头文件，通过 `target_include_directories` 暴露给下游 |

> ⚠️ **容易踩的坑**：`configure_file()` 是按纯文本扫描模板的，**不会跳过 C 语言注释**。不要在 `.h.in` 的 `/* ... */` 注释里顺手写 `#cmakedefine01` 字样，否则 CMake 会把注释本身也改写成 `#define ... 0` 导致语法错误。

---

### 2.2 生成器表达式 `$<...>`：`libs/common/CMakeLists.txt` 剩余部分

继续读完 [libs/common/CMakeLists.txt](libs/common/CMakeLists.txt)：

```cmake
add_library(syslab_common INTERFACE)
add_library(syslab::common ALIAS syslab_common)

# 同时暴露静态源码头文件目录与构建期自动生成的 generated/ 目录
target_include_directories(syslab_common INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}/generated
)

target_compile_features(syslab_common INTERFACE c_std_11)

# 使用生成器表达式按“编译器类型”和“功能开关”动态展开编译选项（不再写死 -g -O0）
target_compile_options(syslab_common INTERFACE
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall;-Wextra>
    $<$<BOOL:${SYSLAB_ENABLE_ASAN}>:-fsanitize=address,undefined;-fno-omit-frame-pointer>
)

# ASan / UBSan 不仅要在编译阶段插桩，链接阶段也必须带相同的 -fsanitize 参数
target_link_options(syslab_common INTERFACE
    $<$<BOOL:${SYSLAB_ENABLE_ASAN}>:-fsanitize=address,undefined>
)

# 按当前构建配置（Debug vs 其它模式）动态注入预处理器宏
target_compile_definitions(syslab_common INTERFACE
    $<IF:$<CONFIG:Debug>,SYSLAB_DEBUG_EXTRA=1,SYSLAB_DEBUG_EXTRA=0>
)
```

这里先看两条新出现的 `target_*` 命令：

- **`target_link_options(<目标> <作用域> <链接参数...>)`**：专门给 **链接器** 附加选项（而 `target_compile_options` 只给编译器传参）。回想实验 04 踩过的坑：开启 ASan 时如果只给编译加 `-fsanitize=address,undefined` 而漏了链接参数，就会报 `undefined reference to '__asan_init'`。把两者都挂在 `syslab_common` 的 `INTERFACE` 上，所有下游可执行程序都会自动同步拿到编译和链接两套参数。
- **`target_compile_definitions(<目标> <作用域> <宏定义...>)`**：给编译器注入 `-D` 宏定义（不需要自己手写 `-D` 前缀，写 `SYSLAB_DEBUG_EXTRA=1` 就会展开为 `-DSYSLAB_DEBUG_EXTRA=1`）。

#### 为什么要用奇怪的 `$<...>`，而不用熟悉的 `if()`？

回想实验 06 讲过的 CMake 三阶段：

```mermaid
flowchart LR
    P1["1. Configure 配置期: 执行 if()、set()、configure_file()"] --> P2["2. Generate 生成期: 逐目标、逐配置展开生成器表达式 $<...>"]
    P2 --> P3["3. Build 构建期: Ninja / Make 调用 gcc"]

    style P1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style P2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style P3 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

- 普通 `if(CMAKE_BUILD_TYPE STREQUAL "Debug")` 在 **Configure 阶段** 就一次性算死了。在 Visual Studio / Xcode 这类多配置生成器里，配置阶段根本还没选是 Debug 还是 Release，这种 `if()` 会直接失效；
- **生成器表达式（Generator Expressions，统一写成 `$<...>`）** 延迟到 **Generate 阶段**，按每个 Target、每种配置、每个编译器分别求值展开，一套写法在 Make、Ninja、Visual Studio、Xcode 下全部通用。

把 `libs/common/CMakeLists.txt` 里的三条生成器表达式逐层剥开：

1. **`$<$<C_COMPILER_ID:GNU,Clang>:-Wall;-Wextra>`**
   - 核心骨架是条件表达式 **`$<条件:为真时的结果>`**（条件为 `1` 时输出冒号右边，为 `0` 时输出空字符串）；
   - 内层 **`$<C_COMPILER_ID:GNU,Clang>`** 判断当前 C 编译器是否为 GCC（在 CMake 里叫 `GNU`）或 `Clang`，匹配则返回 `1`，否则返回 `0`；
   - 冒号右边的分号 `;` 是 CMake 的 **列表分隔符**，`-Wall;-Wextra` 会被拆成两个独立参数 `-Wall -Wextra` 传给 `cc`（防止把它们拼成一个带空格的错误参数）。
2. **`$<$<BOOL:${SYSLAB_ENABLE_ASAN}>:-fsanitize=address,undefined;-fno-omit-frame-pointer>`**
   - **`$<BOOL:值>`** 把 CMake 的布尔值（`ON`/`OFF`/`TRUE`/`FALSE`/`1`/`0`）统一规整为 `1` 或 `0`；
   - 当 `SYSLAB_ENABLE_ASAN=ON` 时展开为 `-fsanitize=address,undefined -fno-omit-frame-pointer`；为 `OFF` 时展开为空，命令里不留任何多余参数。
3. **`$<IF:$<CONFIG:Debug>,SYSLAB_DEBUG_EXTRA=1,SYSLAB_DEBUG_EXTRA=0>`**
   - 三目分支语法 **`$<IF:条件,真分支,假分支>`**；
   - 内层 **`$<CONFIG:Debug>`** 判断当前构建配置是否为 `Debug`（不区分大小写）；
   - `Debug` 模式下展开为 `-DSYSLAB_DEBUG_EXTRA=1`，而在 `Release`、`RelWithDebInfo`、`MinSizeRel` 下统一展开为 `-DSYSLAB_DEBUG_EXTRA=0`，不会出现未定义宏的情况。

把这三条表达式在不同构建条件下的展开结果放在一张表里对比：

| 配置命令                       | `C_COMPILER_ID` 表达式 | `SYSLAB_ENABLE_ASAN` 表达式                                                                            | `$<IF:$<CONFIG:Debug>,...>` |
| ------------------------------ | ------------------------ | -------------------------------------------------------------------------------------------------------- | ----------------------------- |
| 默认（GCC + Debug + ASan=OFF） | `-Wall -Wextra`        | *（空）*                                                                                               | `-DSYSLAB_DEBUG_EXTRA=1`    |
| GCC + Release + ASan=OFF       | `-Wall -Wextra`        | *（空）*                                                                                               | `-DSYSLAB_DEBUG_EXTRA=0`    |
| GCC + Debug + ASan=ON          | `-Wall -Wextra`        | 编译加 `-fsanitize=address,undefined -fno-omit-frame-pointer`，链接加 `-fsanitize=address,undefined` | `-DSYSLAB_DEBUG_EXTRA=1`    |

---

## 三、第二步：`libs/core`、`libs/codec` 与 `app` —— 配置如何零改动生效

看 `libs/core/CMakeLists.txt`、`libs/codec/CMakeLists.txt` 和 `app/CMakeLists.txt`：它们的结构与实验 07 **完全一致，不需要加任何一行额外配置**。

变化全部体现在 C 代码如何直接消费刚才自动生成的配置：

1. 在 [libs/core/src/log.c](libs/core/src/log.c) 中：

   ```c
   #include "core.h"
   #include "syslab_config.h" /* 经由 PRIVATE syslab::common 自动找到 build/.../generated/ */
   #include <stdio.h>

   void core_log(const char *tag, const char *msg) {
   #if SYSLAB_ENABLE_LOG
       printf("[%s] %s\n", tag, msg);
   #else
       (void)tag;
       (void)msg;
   #endif
   }
   ```

   当配置时传入 `-DSYSLAB_ENABLE_LOG=OFF`，`SYSLAB_ENABLE_LOG` 变为 `0`，`core_log()` 在预处理阶段就被编译成空函数（`(void)tag; (void)msg;` 用来防止 `-Wextra` 报未使用参数警告）。
2. 在 [app/main.c](app/main.c) 中，直接打印版本号、构建模式、生成器表达式注入的 `SYSLAB_DEBUG_EXTRA` 以及两个 `option()` 开关状态：

   ```c
   printf("Version    : %s (%d.%d.%d)\n",
          SYSLAB_VERSION, SYSLAB_VERSION_MAJOR, SYSLAB_VERSION_MINOR, SYSLAB_VERSION_PATCH);
   printf("BuildType  : %s (DebugExtra=%d, Log=%d, ASan=%d)\n",
          SYSLAB_BUILD_TYPE, SYSLAB_DEBUG_EXTRA, SYSLAB_ENABLE_LOG, SYSLAB_ENABLE_ASAN);
   ```

所有构建期生成的头文件目录、编译选项、链接选项与宏定义，都顺着实验 07 建立的 `INTERFACE / PUBLIC` 依赖链自动送达各个目标：

```mermaid
flowchart LR
    IN["cmake/syslab_config.h.in"] -->|"configure_file()"| GEN["build/.../generated/syslab_config.h"]
    GEN --> COM["syslab::common (INTERFACE)"]
    GX["生成器表达式: -Wall/-Wextra, ASan编译+链接, SYSLAB_DEBUG_EXTRA"] --> COM
    COM -->|"PRIVATE"| CORE["syslab::core"]
    COM -->|"PUBLIC"| CODEC["syslab::codec"]
    CORE -->|"PUBLIC"| CODEC
    CODEC -->|"PRIVATE"| APP["demo_app"]
    CODEC -->|"PRIVATE"| TEST["test_codec"]

    style IN fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style GEN fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style COM fill:#fef3c7,stroke:#d97706,color:#78350f
    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
    style TEST fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

## 四、第三步：`tests` —— 用 `CTest` 接入单元测试与命令行集成测试

当 `BUILD_TESTING=ON`（默认）时，CMake 进入最后一个子目录 `tests/`。

先看 [tests/test_codec.c](tests/test_codec.c) 的核心结构：它像一个普通 C 程序一样编写，包含 4 组断言（校验和确定性、正常编码、空指针防御、超长负载截断保护）——**全部通过时 `return 0`，只要有一条断言失败就打印出错行号并 `return 1`**。

再看 [tests/CMakeLists.txt](tests/CMakeLists.txt)：

```cmake
# 构建单元测试可执行程序（同样通过 syslab::codec 继承头文件、警告和 ASan 开关）
add_executable(test_codec
    test_codec.c
)
target_link_libraries(test_codec PRIVATE syslab::codec)

# 测试 1：直接运行单元测试程序，退出码为 0 即通过
add_test(
    NAME    unit_codec
    COMMAND test_codec
)

# 测试 2：把主程序 demo_app 当成集成测试运行，并用正则校验标准输出是否包含预期协议帧
add_test(
    NAME    cli_demo_app
    COMMAND demo_app
)
set_tests_properties(cli_demo_app PROPERTIES
    PASS_REGULAR_EXPRESSION "PAYLOAD:sensor-ok\\|CRC=1c1010cf"
)
```

逐条拆解新命令：

1. **`add_test(NAME <测试名> COMMAND <目标名或命令> [参数...])`**：
   - 向 `CTest` 注册一条测试项；
   - **`COMMAND` 后面直接写 CMake 目标名（如 `test_codec` 或 `demo_app`）** 时，CMake 会自动把它替换成该目标最终编译出的完整可执行文件路径（无论它在 `build/tests/` 还是 `build/app/`），不需要自己拼相对路径；
   - 默认判定规则非常简单：**进程退出码为 `0` 算 Passed，非 `0` 算 Failed**（所以当开启 ASan 运行测试时，只要触发内存越界导致 ASan 异常终止返回非零退出码，`CTest` 会立刻捕获失败）。
2. **`set_tests_properties(<测试名> PROPERTIES PASS_REGULAR_EXPRESSION "<正则>")`**：
   - 除了看退出码，还可以让 `CTest` 检查被测程序的标准输出是否匹配指定正则表达式；
   - 这里要匹配字面量竖线 `|`，在正则中需写成 `\|`，而 CMake 双引号字符串本身会先消费一层反斜杠，因此写成 **`\\|`**。

---

## 五、回头归纳：配置期与生成期工具怎么分工？

走到这里，你已经掌握了现代 CMake 控制构建行为的三件套，它们各自的分工非常明确：

| 手段                                                                                               | 生效阶段                    | 最适合解决什么问题                                                                       | 本实验实例                                           |
| -------------------------------------------------------------------------------------------------- | --------------------------- | ---------------------------------------------------------------------------------------- | ---------------------------------------------------- |
| `option()` + `configure_file()`                                                                | Configure 配置期            | 把版本号、构建模式、功能开关固化进 `build/` 下的 C 头文件，供 `#if` 和字符串打印使用 | `syslab_config.h.in` → `syslab_config.h`        |
| `target_compile_options` / `target_link_options` / `target_compile_definitions` + `$<...>` | Generate 生成期             | 按编译器类型、构建配置（Debug/Release）、开关状态动态下发编译/链接参数与宏               | `-Wall -Wextra`、ASan 参数、`SYSLAB_DEBUG_EXTRA` |
| `include(CTest)` + `add_test()`                                                                | Build 之后由 `ctest` 运行 | 把单元测试、CLI 回归测试、ASan 内存检查纳入一条命令统一自动化验收                        | `unit_codec`、`cli_demo_app`                     |

---

## 六、在容器里动手验证全部 4 个场景

进入本实验目录：

```bash
cd labs/01-build-systems/08-cmake-config-genex-ctest
```

### 场景 1：默认 Debug 构建 + 查看生成的 `syslab_config.h` + 运行 `CTest`

```bash
cmake -S . -B build-debug -G Ninja
cat build-debug/libs/common/generated/syslab_config.h
cmake --build build-debug -v
./build-debug/app/demo_app
ctest --test-dir build-debug --output-on-failure -V
```

实测生成的 `syslab_config.h`：

```c
#define SYSLAB_VERSION       "1.2.0"
#define SYSLAB_VERSION_MAJOR 1
#define SYSLAB_VERSION_MINOR 2
#define SYSLAB_VERSION_PATCH 0
#define SYSLAB_BUILD_TYPE    "Debug"

#define SYSLAB_ENABLE_LOG 1
#define SYSLAB_ENABLE_ASAN 0
```

在 `-v` 输出中可以看到 `app/main.c` 自动拿到了生成器表达式注入的 `-DSYSLAB_DEBUG_EXTRA=1`、`-I.../build-debug/libs/common/generated` 以及 `-g -Wall -Wextra`。

运行 `demo_app` 与 `ctest -V` 的实测输出：

```text
Version    : 1.2.0 (1.2.0)
BuildType  : Debug (DebugExtra=1, Log=1, ASan=0)
[app] starting configured CMake demo
[codec] encoded frame via syslab::core
Output frame : PAYLOAD:sensor-ok|CRC=1c1010cf
Frame CRC    : 0x1c1010cf
```

```text
1/2 Test #1: unit_codec .......................   Passed    0.00 sec
2/2 Test #2: cli_demo_app .....................   Passed    0.00 sec

100% tests passed, 0 tests failed out of 2
```

> `ctest` 常用参数：`--test-dir <构建目录>` 指定构建目录（无需 `cd` 进去）、`--output-on-failure` 仅在失败时打印详细日志（适合 CI）、`-V` 强制打印每条测试的完整命令与输出、`-R <正则>` 只跑名字匹配的测试（如 `ctest --test-dir build-debug -R unit`）。

---

### 场景 2：切换到 `Release` 并关闭日志（`-DSYSLAB_ENABLE_LOG=OFF`）

```bash
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DSYSLAB_ENABLE_LOG=OFF
cmake --build build-release -v | grep 'app/main.c'
./build-release/app/demo_app
ctest --test-dir build-release --output-on-failure
```

观察 `-v` 中的编译参数已自动切换为 `-DSYSLAB_DEBUG_EXTRA=0 ... -O3 -DNDEBUG -Wall -Wextra`；运行输出中两行 `[app]` / `[codec]` 日志彻底消失：

```text
Version    : 1.2.0 (1.2.0)
BuildType  : Release (DebugExtra=0, Log=0, ASan=0)
Output frame : PAYLOAD:sensor-ok|CRC=1c1010cf
Frame CRC    : 0x1c1010cf
```

---

### 场景 3：开启 `ASan + UBSan` 并验证编译、链接与测试全部自动生效

```bash
cmake -S . -B build-asan -G Ninja -DSYSLAB_ENABLE_ASAN=ON
cmake --build build-asan -v | grep -E 'app/main\.c|-o app/demo_app'
ldd build-asan/app/demo_app | grep -E 'asan|ubsan'
./build-asan/app/demo_app
ctest --test-dir build-asan --output-on-failure
```

实测可以看到编译和链接命令都自动带上了 `-fsanitize=address,undefined`，`ldd` 确认二进制已链接动态运行库：

```text
	libasan.so.6 => /lib/x86_64-linux-gnu/libasan.so.6 (...)
	libubsan.so.1 => /lib/x86_64-linux-gnu/libubsan.so.1 (...)
```

并且 `ctest` 会直接在 ASan + UBSan 保护下把 `unit_codec` 和 `cli_demo_app` 全部跑一遍。

---

### 场景 4：用 `-DBUILD_TESTING=OFF` 跳过测试构建，并清理临时目录

```bash
cmake -S . -B build-notest -G Ninja -DBUILD_TESTING=OFF
cmake --build build-notest
ls build-notest/tests 2>&1 || true   # 目录不存在，说明 tests/ 被完全跳过

# 清理本次实验产生的全部构建目录
rm -rf build-debug build-release build-asan build-notest
```

---

## 七、当前这版工程的边界

把目前的能力与尚未覆盖的工程需求列出来：

| 工程能力                                                                                                   | 当前状态              |
| ---------------------------------------------------------------------------------------------------------- | --------------------- |
| `CMAKE_BUILD_TYPE` 多构建模式与默认兜底                                                                  | ✅ 已支持             |
| `option()` + `configure_file()` 自动生成构建期 `syslab_config.h`                                     | ✅ 已支持             |
| 生成器表达式 `$<...>` 动态下发编译、链接参数与宏                                                         | ✅ 已支持             |
| `CTest` 自动化单元测试与正则集成测试                                                                     | ✅ 已支持             |
| **引入系统第三方库（如 `ZLIB`、OpenSSL 或仅提供 `.pc` 的 `PkgConfig` 库）**                    | ❌ **尚未支持** |
| **把 `syslab::core` / `syslab::codec` 安装导出，供外部独立项目通过 `find_package()` 直接使用** | ❌ **尚未支持** |
| **ARM64 交叉编译 Toolchain 文件与 `CMakePresets.json` 预设管理**                                   | ❌ **尚未支持** |

下一节将学习 `find_package()`、Module 与 Config 两种查找模式、`PkgConfig`、`$<BUILD_INTERFACE>` / `$<INSTALL_INTERFACE>` 与 `install(EXPORT)`，把本工程升级成可接入外部库、也可对外发布安装包的完整库工程。

---

## 八、本节速查与练习

### 常用命令与语法速查

| 命令 / 语法                                                               | 作用                                                                     |
| ------------------------------------------------------------------------- | ------------------------------------------------------------------------ |
| `set(VAR "val" CACHE STRING "desc" FORCE)`                              | 强制写入字符串类型的缓存变量到 `CMakeCache.txt`                        |
| `configure_file(in out @ONLY)`                                          | 替换模板中的 `@VAR@` 与 `#cmakedefine01` 并输出到构建目录            |
| `#cmakedefine01 VAR`                                                    | 在 `.h.in` 模板中按布尔值稳定展开为 `#define VAR 1` 或 `0`         |
| `target_link_options(t SCOPE flags...)`                                 | 给目标附加链接器选项（可随 `PUBLIC`/`INTERFACE` 传播）               |
| `target_compile_definitions(t SCOPE MACROS...)`                         | 给目标附加 `-D` 预处理器宏（可随 `PUBLIC`/`INTERFACE` 传播）       |
| `$<条件:真值>` / `$<IF:条件,真值,假值>`                               | 生成器表达式条件展开（在 Generate 阶段求值）                             |
| `$<C_COMPILER_ID:GNU,Clang>` / `$<CONFIG:Debug>` / `$<BOOL:${VAR}>` | 常用的三种生成器表达式条件判断                                           |
| `include(CTest)`                                                        | 定义 `BUILD_TESTING`（默认 `ON`）并在开启时调用 `enable_testing()` |
| `add_test(NAME n COMMAND target)`                                       | 注册一条 `CTest` 测试，退出码 `0` 视为通过                           |
| `set_tests_properties(n PROPERTIES PASS_REGULAR_EXPRESSION "re")`       | 额外要求测试的标准输出匹配指定正则表达式                                 |
| `ctest --test-dir build --output-on-failure`                            | 在指定构建目录运行全部测试，失败时自动输出详细日志                       |

### 动手试试看

1. 把 `tests/test_codec.c` 里第 18 行的预期校验和 `0x1c1010cfU` 故意改成 `0xdeadbeefU`，重新执行 `cmake --build build-debug` 和 `ctest --test-dir build-debug --output-on-failure`，观察 `CTest` 如何精准打印出 `FAIL .../test_codec.c:18` 并统计失败数（测完改回）。
2. 在不删除 `build-debug` 的情况下，直接执行 `cmake -B build-debug -DSYSLAB_ENABLE_LOG=OFF && cmake --build build-debug -v`，观察 Ninja 是否 **只重新编译了包含 `syslab_config.h` 的 `log.c` 和 `main.c`**，而没有重复编译 `checksum.c` 和 `codec.c`。
3. 尝试再配置一个 `RelWithDebInfo` 构建目录：`cmake -S . -B build-relinfo -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo`，用 `-v` 核对编译参数里是不是同时出现了 `-O2 -g -DNDEBUG` 和 `-DSYSLAB_DEBUG_EXTRA=0`（测完清理）。

### 常见报错排查

| 报错信息                                                                                          | 原因                                                                                                                                                                        | 解决方法                                                                         |
| ------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------- |
| `expected identifier or '(' before numeric constant`（出现在生成的 `syslab_config.h` 注释行） | 在 `.h.in` 模板的 `/* ... */` 注释中写了字面量 `#cmakedefine` / `#cmakedefine01`，被 `configure_file()` 误改写                                                    | 不要在 `.h.in` 的 C 注释中出现 `#cmakedefine` 关键字                         |
| `fatal error: syslab_config.h: No such file or directory`                                       | 忘了把 `${CMAKE_CURRENT_BINARY_DIR}/generated` 加入 `target_include_directories` | 确认 `libs/common/CMakeLists.txt` 暴露了 `${CMAKE_CURRENT_BINARY_DIR}/generated` |                                                                                  |
| `undefined reference to '__asan_init'`                                                          | 只在 `target_compile_options` 加了 `-fsanitize=address`，漏了 `target_link_options`                                                                                   | 确保同时在 `target_link_options` 中配置相同的 `-fsanitize=address,undefined` |
| `No tests were found!!!`                                                                        | 未在顶层 `CMakeLists.txt` 调用 `include(CTest)` 或 `enable_testing()`，或配置时传了 `-DBUILD_TESTING=OFF`                                                           | 检查顶层 `include(CTest)` 且 `BUILD_TESTING=ON`，重新配置后再跑 `ctest`    |

---

## 下一步

继续进入实验 09（外部依赖接入与库安装导出），学习 `find_package()`、`PkgConfig` 与 `install(EXPORT)`，让项目既能优雅调用第三方库，也能打包安装给外部工程复用。
