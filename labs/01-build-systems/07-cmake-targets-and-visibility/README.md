# 实验 07：Target 思维、多目录工程与 `PUBLIC / PRIVATE / INTERFACE`

> 🎯 **目标**：用现代 CMake 重构实验 05 的多模块静态库工程，掌握 `add_subdirectory` 多目录组织、`STATIC` 与 `INTERFACE` 库、`ALIAS` 命名空间别名，以及 `PUBLIC / PRIVATE / INTERFACE` 的属性传播机制；亲手复现可见性写错导致的编译中断，理解 CMake 如何自动传递头文件路径并排好静态库链接顺序。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 30 分钟
>
> 📖 **前置要求**：[实验 06：为什么需要 CMake](../06-cmake-mental-model/)

---

## 一、从单个可执行文件到多模块工程

在实验 06 中，所有 `.c` 文件都塞在同一个 `add_executable(calc ...)` 里。当工程像实验 05 那样拆成“公共定义 + 基础库 + 编解码库 + 主程序”多个独立子模块时，现代 CMake 采用 **以 Target（目标）为中心** 的模块化组织方式。

先看本实验的四模块目录树：

```text
07-cmake-targets-and-visibility/
├── CMakeLists.txt                     # 顶层入口：按顺序 add_subdirectory 引入四个子模块
├── libs/
│   ├── common/                        # 纯头文件 + 公共编译选项（INTERFACE 库）
│   │   ├── CMakeLists.txt
│   │   └── include/common_defs.h      # 公共常量 SYSLAB_MAX_FRAME_LEN
│   ├── core/                          # 底层静态库（STATIC 库）-> libsyslab_core.a
│   │   ├── CMakeLists.txt
│   │   ├── include/core.h             # 对外公开 API（PUBLIC）
│   │   └── src/
│   │       ├── core_internal.h        # 内部私有常量（PRIVATE，对下游隐藏）
│   │       ├── log.c
│   │       └── checksum.c
│   └── codec/                         # 业务静态库（STATIC 库）-> libsyslab_codec.a
│       ├── CMakeLists.txt
│       ├── include/codec.h            # 公开头文件里 #include "core.h" 与 "common_defs.h"
│       └── src/codec.c
└── app/                               # 主程序（Executable）-> demo_app
    ├── CMakeLists.txt                 # 只写一行链接 syslab::codec，零手写 -I 与 core 链接！
    └── main.c
```

四个目标之间的真实依赖关系如下：

```mermaid
flowchart TD
    APP["demo_app (Executable)"] -->|"PRIVATE"| CODEC["syslab::codec (STATIC)"]
    CODEC -->|"PUBLIC"| CORE["syslab::core (STATIC)"]
    CODEC -->|"PUBLIC"| COM["syslab::common (INTERFACE)"]
    CORE -->|"PRIVATE"| COM

    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
    style CODEC fill:#fef3c7,stroke:#d97706,color:#78350f
    style CORE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style COM fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

---

## 二、核心概念：什么是 Target？三种库与 `ALIAS` 别名

在现代 CMake 里，不要把库仅仅当成“磁盘上的一个 `.a` 文件”，而要把它当成一个 **封装了源码与使用说明书的对象（Target）**：
- **构建需求（Build Requirements）**：编我自己时，需要哪些头文件、宏定义、编译选项和依赖库；
- **使用需求（Usage Requirements）**：别人链接我时，应该自动继承哪些头文件、宏定义、编译选项和传递依赖库。

### 2.1 `add_library` 语法与 `STATIC / SHARED / INTERFACE` 库类型

在实验 06 中，我们用 `add_executable(<可执行文件名> <源文件...>)` 告诉 CMake 把若干 `.c` 编译并链接成一个**可执行程序**。

在多模块工程里，公共模块不会直接生成可执行程序，而是打包成 **库（Library）** 供其它模块复用。CMake 里创建库目标的命令就是 **`add_library`**，它的基本语法为：

```cmake
add_library(<目标名> <库类型> <源文件1> <源文件2> ...)
```

各部分含义如下：
- **`<目标名>`**：在 CMake 内部标识这个库的名字（例如 `syslab_core`）。在 Linux 下，CMake 会自动给它补上 `lib` 前缀和对应的库后缀，生成真实文件名（如 `libsyslab_core.a` 或 `libsyslab_core.so`）；
- **`<库类型>`**：决定 CMake 把这些源码编成什么形态的库，最常见的有三种：
  - **`STATIC`（静态库）**：将后面的 `.c` 各自编译为 `.o`，再用归档工具 `ar` 打包成静态库 `lib<目标名>.a`（对应实验 05 手写的 `ar rcs`）。链接时按需把用到的 `.o` 拷贝进最终可执行文件；
  - **`SHARED`（动态库 / 共享库）**：编译为位置无关代码（`-fPIC`）并链接成 `lib<目标名>.so`，程序运行时动态加载；
  - **`INTERFACE`（接口库）**：**不接受任何 `.c` 源文件，也不会编出 `.a` 或 `.so` 文件**。它纯粹用来挂载头文件目录、宏定义、编译选项或依赖关系，供其它目标通过链接来继承（常见于纯头文件库或统一的编译配置包）；
  - （如果不写类型关键字，CMake 默认编为 `STATIC`，或在配置时传入 `-DBUILD_SHARED_LIBS=ON` 统一切换为 `SHARED`。）
- **`<源文件...>`**：参与编译进这个库的 `.c` 文件列表（`INTERFACE` 库因为没有源码需要编译，省略此项）。

把实验 06 的可执行目标与本实验的库目标放在一起对照：

| 创建命令 | 目标类型 | Linux 下的实际产物 | 典型用途 |
|---|---|---|---|
| `add_executable(demo_app main.c)` | 可执行程序 | `demo_app` | 最终运行的程序入口 |
| `add_library(syslab_core STATIC src/log.c src/checksum.c)` | 静态库 | `libsyslab_core.a` | 打包 `.o` 供本工程内其它模块或程序静态链接 |
| `add_library(foo SHARED foo.c)` | 动态库 | `libfoo.so` | 运行时动态加载的共享库 |
| `add_library(syslab_common INTERFACE)` | 接口库 | **无二进制产物** | 纯头文件库，或承载公共 `-I`、警告参数与语言标准的配置包 |

### 2.2 `ALIAS` 语法：为什么要写 `add_library(syslab::core ALIAS syslab_core)`？

在每个库的 `CMakeLists.txt` 里，你会看到紧跟在普通 `add_library` 后面的第二行：

```cmake
add_library(syslab_core STATIC src/log.c src/checksum.c)
add_library(syslab::core ALIAS syslab_core)
```

`add_library` 除了创建真实的库之外，还支持一种专门的 **别名（`ALIAS`）** 形式：

```cmake
add_library(<别名> ALIAS <已存在的真实目标名>)
```

- **`ALIAS`** 是 CMake 关键字，意思是“不要新建一个库，而是给已经存在的真实目标 `<已存在的真实目标名>` 起一个只读别名 `<别名>`”；
- **只读限制**：给目标添加头文件路径、编译选项或依赖时（如 `target_include_directories`），左边必须写**真实目标名** `syslab_core`，不能写别名 `syslab::core`；只有其它模块在 `target_link_libraries` 里**引用/链接**它时，才写别名 `syslab::core`。

为什么要多写这一行带 `::` 命名空间风格的别名？有两个工程作用：
1. **拼写防呆**：假设你在 `target_link_libraries(demo_app PRIVATE syslab_cor)` 里手滑少打了一个字母 `e`，CMake 找不到名为 `syslab_cor` 的 Target，会误以为它是系统外部库而偷偷翻译成 `-lsyslab_cor`，拖到最后链接阶段才报莫名其妙的 `-l` 找不到错误；而带 `::` 的名字（如 `syslab::cor`）会被 CMake 强制认定为 Target 名，**只要拼错，在配置阶段立刻报错拦截！**
2. **源码内联与安装导入写法统一**：后续在实验 09 把库安装导出给外部项目通过 `find_package` 调用时，导出的导入目标名也是 `syslab::core`，这样无论是子目录源码引用还是外部安装引用，消费端代码一字不改。

---

## 三、彻底吃透 `PUBLIC`、`PRIVATE`、`INTERFACE`

在实验 06 里你已经见过 `target_include_directories` 和 `target_compile_options`。本实验新引入了用于把两个目标连接起来的命令 **`target_link_libraries`**：

```cmake
target_link_libraries(<当前目标> <作用域> <要链接的依赖目标...>)
```

它不仅负责把依赖库的 `.a` / `.so` 加到最终链接命令行里，还会把依赖库对外公开的头文件路径、宏定义和编译选项自动传递过来。

而决定这些属性“**传不传给下游**”的核心，就是 **`PUBLIC`、`PRIVATE`、`INTERFACE`** 这组关键字。无论是在 `target_include_directories`、`target_compile_options`、`target_compile_features` 还是 `target_link_libraries` 中，它们的语义完全统一。

### 3.1 一张真值表看穿三者区别

假设目标 **`A`** 上设置了一条属性（比如一条 `-I` 头文件路径、一个编译选项或一个依赖库）：

| 作用域关键字 | 目标 **`A` 自己编译时** 用不用？ | 链接了 `A` 的 **下游目标 `B`** 继不继承？ | 一句话判断标准 |
|---|---|---|---|
| **`PRIVATE`** | ✅ 用 | ❌ 不继承 | “这是我内部实现用的，对外隐藏” |
| **`INTERFACE`** | ❌ 不用 | ✅ 继承 | “我自己不编译，专门提供给链接我的下游用” |
| **`PUBLIC`** | ✅ 用 | ✅ 继承 | “我自己的实现要用，我对外公开的 `.h` 接口也暴露了它，所以下游也必须拿到” |

用集合关系可以写成：**`PUBLIC` = `PRIVATE` + `INTERFACE`**。

### 3.2 对照本实验的 4 个真实模块，看每一处为什么要这么选

#### ① `libs/common/CMakeLists.txt` —— 为什么全是 `INTERFACE`？

```cmake
add_library(syslab_common INTERFACE)
add_library(syslab::common ALIAS syslab_common)

target_include_directories(syslab_common INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_options(syslab_common INTERFACE -g -O0 -Wall -Wextra)
target_compile_features(syslab_common INTERFACE c_std_11)
```

`syslab_common` 是一个 `INTERFACE` 库，没有任何 `.c` 文件需要编译——如果对它写 `PRIVATE` 或 `PUBLIC`，CMake 会直接报错。它的全部作用就是把 `common/include`、`c_std_11` 和 `-g -O0 -Wall -Wextra` 作为接口配置传递给链接它的目标。

这里顺便说明两处新出现的写法：
- **`${CMAKE_CURRENT_SOURCE_DIR}`**：CMake 内置变量，始终展开为 **当前正在解析的这份 `CMakeLists.txt` 所在的绝对目录**（在这里就是 `.../libs/common`）。在多目录工程里优先用它而不是 `${PROJECT_SOURCE_DIR}`，即便以后移动整个子目录位置，内部路径依然有效。
- **`target_compile_features(... INTERFACE c_std_11)`**：声明要求 C11 语言标准，CMake 会根据编译器自动转换成 GCC 的 `-std=c11`（或其它编译器的等价参数），并且会随 `INTERFACE` 传播给所有依赖它的目标。

#### ② `libs/core/CMakeLists.txt` —— `PUBLIC` 与 `PRIVATE` 划分公开/私有边界

```cmake
add_library(syslab_core STATIC src/log.c src/checksum.c)
add_library(syslab::core ALIAS syslab_core)

target_include_directories(syslab_core
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(syslab_core PRIVATE syslab::common)
```

- `libs/core/include` 里是公开头文件 `core.h`，下游要 `#include "core.h"`，因此用 **`PUBLIC`**；
- `libs/core/src` 里藏着内部头文件 `core_internal.h`（定义了 `CORE_HASH_MULTIPLIER`），只有 `checksum.c` 自己用，不希望下游乱引用内部细节，因此用 **`PRIVATE`**；
- `syslab_core` 自己编译需要继承 `syslab::common` 的 `-Wall -Wextra`，但 `core.h` 里并未包含 `common_defs.h`，所以链接 `syslab::common` 用 **`PRIVATE`**。

#### ③ `libs/codec/CMakeLists.txt` —— 为什么 `codec → core` 必须是 `PUBLIC`？

打开 [libs/codec/include/codec.h](libs/codec/include/codec.h) 看第 4~5 行：

```c
#include "common_defs.h" /* 公开接口依赖公共常量 */
#include "core.h"        /* 公开接口用到了 core_crc_t */
```

这意味着：**只要下游 `app/main.c` 写了 `#include "codec.h"`，预处理器就一定会顺藤摸瓜去打开 `core.h` 和 `common_defs.h`！**

因此，`libs/codec` 对 `syslab::core` 和 `syslab::common` 的依赖 **必须** 声明为 **`PUBLIC`**：

```cmake
target_link_libraries(syslab_codec
    PUBLIC syslab::common
    PUBLIC syslab::core
)
```

#### ④ `app/CMakeLists.txt` —— 消费端自动继承全部属性

看 [app/CMakeLists.txt](app/CMakeLists.txt) 全文，只有两句有效代码：

```cmake
add_executable(demo_app main.c)
target_link_libraries(demo_app PRIVATE syslab::codec)
```

`app` **没有写一行 `target_include_directories`**，**没有写一行 `target_compile_options`**，**也没有手动写 `syslab::core`**——但 CMake 会顺着 `PUBLIC` 和 `INTERFACE` 属性链，把 `demo_app` 需要的头文件目录、编译选项与底层静态库全部自动传递过来（`demo_app` 是最终可执行程序，不会再被其它 Target 链接，因此自身用 `PRIVATE` 即可）：

```mermaid
flowchart LR
    COM["syslab::common: -Icommon/include, -g -O0 -Wall -Wextra"] -->|"INTERFACE -> PUBLIC"| CODEC["syslab::codec"]
    CORE["syslab::core: -Icore/include (PUBLIC), 隐藏 core/src (PRIVATE)"] -->|"PUBLIC"| CODEC
    CODEC -->|"+ -Icodec/include -> 全部传递给"| APP["demo_app (自动获 3 个 -I + 警告选项 + 链接 codec 再链接 core)"]

    style COM fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style CORE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style CODEC fill:#fef3c7,stroke:#d97706,color:#78350f
    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

## 四、顶层多目录组织：`add_subdirectory`、`option` 与 `if`

看顶层 [CMakeLists.txt](CMakeLists.txt)：

```cmake
cmake_minimum_required(VERSION 3.16)
project(multi_target_demo VERSION 1.0.0 LANGUAGES C)

option(BROKEN_VISIBILITY "Intentionally use PRIVATE instead of PUBLIC for codec -> core" OFF)

add_subdirectory(libs/common)
add_subdirectory(libs/core)
add_subdirectory(libs/codec)
add_subdirectory(app)
```

逐一解释这里新出现的三个命令：
1. **`add_subdirectory(路径)`**：让 CMake 进入指定子目录执行其中的 `CMakeLists.txt`，并在 `build/` 下自动建立对应的镜像输出子目录（如 `build/libs/core/`、`build/app/`）。
   - 子目录中通过 `add_library` / `add_executable` 创建的 **Target 是全局可见的**，因此 `app/CMakeLists.txt` 可以直接链接 `libs/codec` 里创建的 `syslab::codec`；
   - 普通变量则是 **子目录局部作用域**（子目录里 `set()` 的普通变量不会污染父目录或兄弟目录），彻底避免了实验 05 非递归 Make 中必须手动给每个变量加 `CORE_` / `CODEC_` 前缀的麻烦。
2. **`option(选项名 "帮助说明" 默认值)`**：声明一个布尔开关并写入 `CMakeCache.txt`（默认值 `OFF`），配置时可通过 `-DBROKEN_VISIBILITY=ON` 覆盖为 `ON`。
3. **`if(条件) ... else() ... endif()`**：CMake 的条件分支语句。当 `BROKEN_VISIBILITY` 为 `ON` 时，在 `libs/codec/CMakeLists.txt` 中故意把 `PUBLIC syslab::core` 改为 `PRIVATE syslab::core`，用来亲手验证可见性写错的后果。

---

## 五、在容器里动手验证：对比正常构建与可见性故障

进入本实验目录：

```bash
cd labs/01-build-systems/07-cmake-targets-and-visibility
```

### 场景 1：正常构建并用 `-v` 检查自动传播的 `-I` 路径与链接顺序

```bash
cmake -S . -B build -G Ninja
cmake --build build -v
./build/app/demo_app
```

仔细核对 `-v` 展开出的三条关键底层命令：

1. **编译 `syslab_core` 的 `checksum.c` 时**（同时拿到了 `PUBLIC` 和 `PRIVATE` 路径）：
   ```text
   /usr/bin/cc -I.../libs/core/include -I.../libs/core/src -I.../libs/common/include -g -O0 -Wall -Wextra ... -c .../libs/core/src/checksum.c
   ```
2. **编译 `demo_app` 的 `app/main.c` 时**（精准拿到 3 个公开目录，且成功隔离了 `libs/core/src`！）：
   ```text
   /usr/bin/cc -I.../libs/codec/include -I.../libs/common/include -I.../libs/core/include -g -O0 -Wall -Wextra ... -c .../app/main.c
   ```
3. **最终链接 `demo_app` 时**（CMake 自动拉入传递依赖并排好静态库顺序！）：
   ```text
   /usr/bin/cc app/CMakeFiles/demo_app.dir/main.c.o -o app/demo_app libs/codec/libsyslab_codec.a libs/core/libsyslab_core.a
   ```
   对比实验 05 里因为手写顺序颠倒触发的 `BAD_LINK_ORDER=1` 报错：在 CMake 里，你只需如实声明“谁依赖谁”，**链接顺序完全由 CMake 沿依赖图拓扑排序自动生成，永远不会排反**。

运行结果：

```text
[app] starting CMake multi-target demo
[codec] encoded frame via syslab::core
Output frame : PAYLOAD:sensor-ok|CRC=1c1010cf
Frame CRC    : 0x1c1010cf
```

---

### 场景 2：复现故障 —— 把 `codec → core` 错写成 `PRIVATE` 会发生什么？

现在在一个独立目录开启 `-DBROKEN_VISIBILITY=ON`：

```bash
cmake -S . -B build-broken -G Ninja -DBROKEN_VISIBILITY=ON
cmake --build build-broken
```

实测报错输出：

```text
[1/7] Building C object app/CMakeFiles/demo_app.dir/main.c.o
FAILED: app/CMakeFiles/demo_app.dir/main.c.o
/usr/bin/cc -I.../libs/codec/include -I.../libs/common/include -g -O0 -Wall -Wextra ... -c .../app/main.c
In file included from .../app/main.c:1:
.../libs/codec/include/codec.h:5:10: fatal error: core.h: No such file or directory
    5 | #include "core.h"
      |          ^~~~~~~~
compilation terminated.
[2/7] Building C object libs/core/CMakeFiles/syslab_core.dir/src/checksum.c.o
[3/7] Building C object libs/core/CMakeFiles/syslab_core.dir/src/log.c.o
[4/7] Building C object libs/codec/CMakeFiles/syslab_codec.dir/src/codec.c.o
ninja: build stopped: subcommand failed.
```

观察输出中的两个细节：
- `[4/7] libs/codec/src/codec.c` **自己编译完全通过了**（因为 `PRIVATE` 依然满足 `codec` 自己的编译需求）；
- `[1/7] app/main.c` 的 `-I` 列表里只剩下 `libs/codec/include` 和 `libs/common/include`，**`-I.../libs/core/include` 在 `syslab_codec` 处被 `PRIVATE` 截断了**，导致 `app` 在展开 `codec.h` 第 5 行时找不到 `core.h`！

```mermaid
flowchart LR
    CORE["syslab::core (-Icore/include)"] -->|"PRIVATE (被截断!)"| CODEC["syslab::codec (自身编译通过)"]
    CODEC -.->|"未传播 -Icore/include"| APP["demo_app (编译报错: core.h Not found)"]

    style CORE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style CODEC fill:#fef3c7,stroke:#d97706,color:#78350f
    style APP fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

**实战选型原则**：
- 被依赖库的头文件出现在你的 **公开 `.h`** 里 → 用 **`PUBLIC`**；
- 被依赖库的头文件只出现在你的 **内部 `.c`** 里 → 用 **`PRIVATE`**（此时 CMake 在链接阶段仍会自动把静态库 `.a` 传递给最终可执行程序，但不会把头文件目录泄露给下游！）；
- 你自己是无 `.c` 源码的纯头文件/配置库 → 用 **`INTERFACE`**。

验证完毕后清理临时构建目录：

```bash
rm -rf build build-broken
```

---

## 六、当前这版多目录 CMake 工程的边界

把目前的能力与尚未覆盖的工程需求列出来：

| 工程能力 | 当前状态 |
|---|---|
| `add_subdirectory` 多目录模块化管理与作用域隔离 | ✅ 已支持 |
| `STATIC` 与 `INTERFACE` 库、`ALIAS` 命名空间防呆 | ✅ 已支持 |
| `PUBLIC / PRIVATE / INTERFACE` 自动传播头文件与静态库链接顺序 | ✅ 已支持 |
| **Debug / Release / ASan 多构建模式与条件编译开关** | ❌ **尚未支持**（`-g -O0` 目前写死在 `syslab_common` 中） |
| **将 CMake 版本号与开关自动生成为 C 头文件 `config.h`** | ❌ **尚未支持** |
| **根据当前构建模式、编译器或语言动态展开编译参数（生成器表达式 `$<...>`）** | ❌ **尚未支持** |
| **集成自动化单元测试（`CTest`）** | ❌ **尚未支持** |

下一节将在本工程架构基础上，引入 `CMAKE_BUILD_TYPE`、`configure_file()`、生成器表达式 `$<...>` 以及 `CTest` 自动化测试。

---

## 七、本节速查与练习

### 常用命令与语法速查

| 命令 / 语法 | 作用 |
|---|---|
| `add_subdirectory(subdir)` | 引入子目录的 `CMakeLists.txt` 并在 `build/` 下镜像输出目录 |
| `add_library(name STATIC ...)` | 声明静态库目标 |
| `add_library(name INTERFACE)` | 声明纯头文件/配置接口库（无 `.c` 源码，不产出 `.a`） |
| `add_library(ns::name ALIAS name)` | 创建带命名空间的只读别名，拼写错误在配置期立刻暴露 |
| `target_link_libraries(A PUBLIC\|PRIVATE\|INTERFACE B)` | 声明 Target `A` 依赖 Target `B` 并控制属性传播范围 |
| `option(VAR "desc" OFF)` | 定义布尔配置开关（可通过 `-DVAR=ON` 覆盖） |

### 动手试试看

1. 在 `app/main.c` 中尝试新增一行 `#include "core_internal.h"` 并重新构建，验证 `libs/core` 的 `PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src` 确实成功把内部头文件隔离在了下游之外（测完删掉该行）。
2. 如果你把 `libs/codec/include/codec.h` 中的 `core_crc_t` 改成 `uint32_t` 并把 `#include "core.h"` 移到 `libs/codec/src/codec.c` 内部，然后把 `codec → core` 改成 `PRIVATE`，再编译 `demo_app`（前提是 `app/main.c` 不直接调用 `core_log`），用 `-v` 观察链接命令里 CMake 是否 **仍然** 自动帮 `demo_app` 链接上了 `libsyslab_core.a`！思考为什么静态库即便用 `PRIVATE` 链接也会把 `.a` 文件本身传递到最终链接命令，而不会传递 `-I` 头文件路径。
3. 在 `app/CMakeLists.txt` 里把 `syslab::codec` 故意拼错成 `syslab::codc` 和 `syslab_codc` 分别跑一次 `cmake -S . -B build-err`，亲眼对比带 `::` 别名与不带 `::` 时报错阶段的区别（测完还原并 `rm -rf build-err`）。

### 常见报错排查

| 报错信息 | 原因 | 解决方法 |
|---|---|---|
| `fatal error: core.h: No such file or directory`（但 `codec.c` 自己编过了） | `codec.h` 公开包含了 `core.h`，却在 `target_link_libraries` 中把 `syslab::core` 写成了 `PRIVATE` | 将 `target_link_libraries` 中的 `PRIVATE` 改为 `PUBLIC` |
| `INTERFACE library can only be used with the INTERFACE keyword` | 对 `add_library(... INTERFACE)` 目标使用了 `PRIVATE` 或 `PUBLIC` | 将该目标上的所有 `target_*` 作用域全部改为 `INTERFACE` |
| `Target "demo_app" links to: syslab::codc but the target was not found.` | 目标名拼写错误，或 `add_subdirectory` 顺序漏掉了定义该目标的子目录 | 核对目标别名拼写及顶层 `add_subdirectory` 列表 |

---

## 下一步

继续进入实验 08（配置生成、生成器表达式与 `CTest`），把写死的 `-g -O0` 升级为按构建类型动态切换的现代配置体系。
