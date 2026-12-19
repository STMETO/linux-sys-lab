# 实验 07：Target 思维、多目录工程与 `PUBLIC / PRIVATE / INTERFACE`

> 🎯 **目标**：按实际构建顺序从底层到顶层拆解一个四模块 CMake 工程，掌握 `add_subdirectory` 多目录组织、`add_library` 的 `STATIC / SHARED / INTERFACE` 库类型、`ALIAS` 别名、`target_link_libraries` 以及 `PUBLIC / PRIVATE / INTERFACE` 的属性传播机制；亲手复现可见性写错导致的编译中断，理解 CMake 如何自动传递头文件路径并排好静态库链接顺序。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 30 分钟
>
> 📖 **前置要求**：[实验 06：为什么需要 CMake](../06-cmake-mental-model/)

---

## 一、工程全貌：从单目录到四模块入口

在实验 06 中，所有 `.c` 文件都放在同一个目录里，由一条 `add_executable(calc ...)` 直接编成一个可执行文件。

当工程像实验 05 那样拆成“公共定义 + 基础库 + 编解码库 + 主程序”四个独立模块时，我们需要把每个模块放进各自的子目录，让每个子目录只维护自己的 `CMakeLists.txt`。

先看本实验的完整目录树：

```text
07-cmake-targets-and-visibility/
├── CMakeLists.txt                     # 顶层入口：按依赖顺序引入四个子目录
├── libs/
│   ├── common/                        # 模块 1：公共头文件与公共编译选项（无 .c 源码）
│   │   ├── CMakeLists.txt
│   │   └── include/common_defs.h      # 公共常量 SYSLAB_MAX_FRAME_LEN
│   ├── core/                          # 模块 2：基础库（日志 + 校验和）-> libsyslab_core.a
│   │   ├── CMakeLists.txt
│   │   ├── include/core.h             # 对外公开 API
│   │   └── src/
│   │       ├── core_internal.h        # 内部私有常量（不希望被外部看到）
│   │       ├── log.c
│   │       └── checksum.c
│   └── codec/                         # 模块 3：编解码库 -> libsyslab_codec.a
│       ├── CMakeLists.txt
│       ├── include/codec.h            # 公开头文件，内部 #include 了 core.h 与 common_defs.h
│       └── src/codec.c
└── app/                               # 模块 4：主程序 -> demo_app
    ├── CMakeLists.txt
    └── main.c
```

四个模块之间的调用关系如下（箭头表示“依赖于”）：

```mermaid
flowchart TD
    APP["app (主程序 demo_app)"] --> CODEC["libs/codec (编解码库)"]
    CODEC --> CORE["libs/core (基础库)"]
    CODEC --> COM["libs/common (公共定义与选项)"]
    CORE --> COM

    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
    style CODEC fill:#fef3c7,stroke:#d97706,color:#78350f
    style CORE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style COM fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

### 先看顶层入口 [CMakeLists.txt](CMakeLists.txt)

执行 `cmake -S . -B build` 时，CMake 首先读取根目录的 `CMakeLists.txt`：

```cmake
cmake_minimum_required(VERSION 3.16)
project(multi_target_demo VERSION 1.0.0 LANGUAGES C)

# 控制是否复现“把 PUBLIC 误写成 PRIVATE”导致的头文件传播中断故障（默认关闭）
option(BROKEN_VISIBILITY "Intentionally use PRIVATE instead of PUBLIC for codec -> core" OFF)

# 按目录引入各个独立子模块（每个子目录下都有自己的 CMakeLists.txt）
add_subdirectory(libs/common)
add_subdirectory(libs/core)
add_subdirectory(libs/codec)
add_subdirectory(app)
```

前两行 `cmake_minimum_required` 和 `project` 你在实验 06 已经熟悉了。这里新出现两条命令：

1. **`option(<变量名> "<帮助说明>" <默认值>)`**：声明一个布尔类型的配置开关（`ON` 或 `OFF`）并存入 `build/CMakeCache.txt`。这里定义了默认关闭的 `BROKEN_VISIBILITY`，后面在演示故障时会通过命令行 `-DBROKEN_VISIBILITY=ON` 打开它。
2. **`add_subdirectory(<子目录路径>)`**：让 CMake 进入指定子目录并执行其中的 `CMakeLists.txt`，同时在 `build/` 下建立对应的镜像输出目录（如 `build/libs/core/`、`build/app/`）。
   - 子目录里创建出来的 **目标（Target）是全局可见的**，所以后面的 `app` 能直接引用前面 `libs/codec` 创建出来的库；
   - 子目录里用 `set()` 定义的 **普通变量只在当前目录及更深子目录有效**，不会污染兄弟目录，免去了实验 05 非递归 Make 中手动给变量加 `CORE_` / `CODEC_` 前缀的负担。

接下来，我们严格跟着 CMake 执行 `add_subdirectory` 的顺序，依次拆解 `common → core → codec → app` 这四个子目录的 `CMakeLists.txt`。

---

## 二、第一步：`libs/common` —— 纯配置库、`INTERFACE` 与 `ALIAS`

先看 `libs/common/` 里有什么文件：它只有一个头文件 [libs/common/include/common_defs.h](libs/common/include/common_defs.h)（定义了常量 `SYSLAB_MAX_FRAME_LEN 128`），**没有任何 `.c` 源文件**。同时我们希望整个工程的其它模块都统一使用 `-g -O0 -Wall -Wextra` 和 C11 标准。

打开 [libs/common/CMakeLists.txt](libs/common/CMakeLists.txt)：

```cmake
# INTERFACE 库本身没有 .c 源文件，不编译出 .a/.so，只用来向外传递公共头文件和编译选项
add_library(syslab_common INTERFACE)

# 定义带命名空间风格的别名，供其他模块统一以 syslab::common 形式链接
add_library(syslab::common ALIAS syslab_common)

# INTERFACE 作用域：自己不编译，只把 include 目录和警告选项传递给链接我的下游目标
target_include_directories(syslab_common INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_options(syslab_common INTERFACE
    -g
    -O0
    -Wall
    -Wextra
)
target_compile_features(syslab_common INTERFACE c_std_11)
```

逐行拆解这里第一次出现的全部新语法：

### 2.1 `add_library` 与 `INTERFACE` 库

在实验 06 中，我们用 `add_executable(<可执行文件名> <源文件...>)` 告诉 CMake 编译出一个可执行程序。而在多模块工程里，要创建一个 **库（Library）** 供其它模块复用，对应的命令就是 **`add_library`**：

```cmake
add_library(<目标名> <库类型> [源文件...])
```

这里传入的库类型是 **`INTERFACE`（接口库）**：
- 因为 `libs/common` 没有 `.c` 源文件，不需要编译任何代码，也不会在磁盘上产出 `.a` 或 `.so` 文件；
- 它的全部作用，就是作为一个“属性容器”，把头文件目录、编译选项、语言标准打包挂在 `syslab_common` 这个目标上，供下游模块链接并自动继承。

### 2.2 `add_library(<别名> ALIAS <真实目标名>)`

第二行同样叫 `add_library`，但中间的关键字变成了 **`ALIAS`**：

```cmake
add_library(syslab::common ALIAS syslab_common)
```

- **`ALIAS`** 的作用是给已经存在的真实目标 `syslab_common` 起一个 **只读别名** `syslab::common`，**不会**新建另一个库；
- **只读规则**：给这个库配置属性时（如紧接着的 `target_include_directories`），左边必须写 **真实目标名** `syslab_common`，不能写别名 `syslab::common`；只有下游模块在链接它时才使用 `syslab::common`。

为什么要多写这一行带 `::` 的命名空间别名？有两个工程原因：
1. **拼写防呆**：假设下游模块手滑把库名拼错成 `syslab_commn`（不带 `::`），CMake 找不到这个 Target 时，会误以为它是操作系统里的外部库，默默翻译成 `-lsyslab_commn`，直到最后链接阶段才报莫名其妙的找不到库错误；而带 `::` 的名字（如 `syslab::commn`）会被 CMake 强制识别为 Target，**只要拼错，在配置阶段就立刻报错拦截**。
2. **源码引用与安装导入写法统一**：后面学到 `find_package()` 引入已安装的外部库时，导出的目标名也是 `包名::目标名` 形式（如 `syslab::common`）。提前用 `ALIAS` 保持同名，消费端代码未来无需修改。

### 2.3 `INTERFACE` 作用域、`${CMAKE_CURRENT_SOURCE_DIR}` 与 `c_std_11`

看下面三条 `target_*` 命令：
- **`${CMAKE_CURRENT_SOURCE_DIR}`**：CMake 内置变量，始终展开为 **当前正在读取的这份 `CMakeLists.txt` 所在的绝对路径**（在这里就是 `.../libs/common`）。多目录工程里用它拼接路径，哪怕将来把整个子目录挪到别处，路径也依然正确。
- **`target_compile_features(... INTERFACE c_std_11)`**：声明要求 C11 语言标准。CMake 会按当前编译器自动翻译（在 GCC 下等价于 `-std=c11`），不需要手动记不同编译器的参数名。
- **作用域关键字 `INTERFACE`**：你在实验 06 的 `target_include_directories(calc PRIVATE ...)` 里见过 `PRIVATE`；这里三个命令全写成了 **`INTERFACE`**。它的含义是：**我自己不编译源码，这些属性完全提供给“将来链接我的下游目标”使用**。对一个 `INTERFACE` 库写 `PRIVATE` 或 `PUBLIC`，CMake 会直接报错。

---

## 三、第二步：`libs/core` —— 静态库 `STATIC`、`PUBLIC / PRIVATE` 与 `target_link_libraries`

CMake 接着进入第二个子目录 `libs/core`。先看它的目录结构：
- [libs/core/include/core.h](libs/core/include/core.h)：对外公开的 API，声明了类型 `typedef uint32_t core_crc_t;` 以及函数 `core_log()`、`core_checksum()`；
- [libs/core/src/core_internal.h](libs/core/src/core_internal.h)：内部私有头文件，定义了哈希乘数 `CORE_HASH_MULTIPLIER`，只有 `checksum.c` 自己用，不希望对外暴露；
- `src/log.c`、`src/checksum.c`：具体的 C 语言实现。

打开 [libs/core/CMakeLists.txt](libs/core/CMakeLists.txt)：

```cmake
# 声明静态库目标 syslab_core（生成 libsyslab_core.a）
add_library(syslab_core STATIC
    src/log.c
    src/checksum.c
)
add_library(syslab::core ALIAS syslab_core)

# PUBLIC : include/ 里的 core.h 是公开接口，core 自己编译需要，链接 core 的下游也需要
# PRIVATE: src/ 里的 core_internal.h 是内部实现细节，只给 core 自己编译用，不对外暴露
target_include_directories(syslab_core
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# core 自己需要继承 common 的警告和 C11 选项，但不需要强制要求下游也必须感知 common
target_link_libraries(syslab_core PRIVATE syslab::common)
```

这里新出现了三个关键知识点：

### 3.1 `STATIC` 静态库（以及与 `SHARED`、`INTERFACE` 的区别）

```cmake
add_library(syslab_core STATIC src/log.c src/checksum.c)
```

- **`STATIC`** 告诉 CMake：把 `src/log.c` 和 `src/checksum.c` 各自编译为 `.o` 目标文件，再用归档工具 `ar` 把它们打包成一个静态库文件（对应实验 05 手写的 `ar rcs`）。
- Linux 下 CMake 会自动给目标名加上 `lib` 前缀和 `.a` 后缀，因此最终生成 `build/libs/core/libsyslab_core.a`。
- 如果把这里的 `STATIC` 换成 **`SHARED`**，CMake 就会开启 `-fPIC` 并链接生成动态库 `libsyslab_core.so`；如果省略类型关键字不写，默认生成静态库，也可以在配置时传 `-DBUILD_SHARED_LIBS=ON` 统一切换为动态库。

紧接着的 `add_library(syslab::core ALIAS syslab_core)` 与上一节完全一致：为真实静态库目标 `syslab_core` 创建带命名空间的只读别名。

### 3.2 用 `PUBLIC` 和 `PRIVATE` 切开公开与私有头文件

看 `target_include_directories` 这两行：

```cmake
target_include_directories(syslab_core
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
```

对照 `libs/core` 里的两个头文件，立刻就能明白这两个关键字在解决什么问题：
- **`PUBLIC`（公开：自己用 + 传给下游）**：`include/core.h` 既要被 `log.c` / `checksum.c` 自己包含，也要被将来调用 `core` 的下游模块包含。挂上 `PUBLIC` 后，任何链接 `syslab::core` 的目标都会自动获得 `-I.../libs/core/include`；
- **`PRIVATE`（私有：只自己用，不传给下游）**：`src/core_internal.h` 只是内部实现细节，只在编译 `checksum.c` 时需要 `-I.../libs/core/src`。挂上 `PRIVATE` 后，下游即使写了 `#include "core_internal.h"` 也找不到它，真正做到了模块封装。

### 3.3 `target_link_libraries`：把两个目标连接起来

```cmake
target_link_libraries(syslab_core PRIVATE syslab::common)
```

这是本实验最重要的新命令，基本语法为：

```cmake
target_link_libraries(<当前目标> <作用域> <要链接的依赖目标...>)
```

它同时做两件事：
1. **传递编译属性**：把被依赖目标上的 `INTERFACE` 和 `PUBLIC` 属性（头文件路径、编译选项、C 标准等）自动注入到 `<当前目标>`；
2. **记录链接关系**：如果被依赖目标是静态库（`.a`）或动态库（`.so`），在最终生成可执行文件时自动按依赖顺序把它加入链接命令。

这里为什么选 **`PRIVATE`** 而不是 `PUBLIC`？
- `syslab_core` 自己编译 `log.c` 和 `checksum.c` 时，需要继承 `syslab::common` 提供的 `-g -O0 -Wall -Wextra` 和 `c_std_11`；
- 但打开 `libs/core/include/core.h` 可以看到，**`core.h` 并没有 `#include "common_defs.h"`**，也就是说使用 `core.h` 的下游并不依赖 `common`。因此用 `PRIVATE` 恰到好处。

---

## 四、第三步：`libs/codec` —— 当公开头文件依赖另一个库时

CMake 接着进入第三个子目录 `libs/codec`。在看它的 `CMakeLists.txt` 之前，先看一眼它的公开头文件 [libs/codec/include/codec.h](libs/codec/include/codec.h)：

```c
#include "common_defs.h" /* 公开接口用到了 SYSLAB_MAX_FRAME_LEN */
#include "core.h"        /* 公开接口用到了 core_crc_t */
#include <stddef.h>

struct CodecFrame {
    char text[SYSLAB_MAX_FRAME_LEN];
    core_crc_t crc;
};
```

注意一个关键事实：**只要下游的 `app/main.c` 写了 `#include "codec.h"`，C 预处理器就会顺着第 4~5 行去打开 `common_defs.h` 和 `core.h`**。

这意味着：下游编译自己的 `.c` 文件时，手里 **必须同时拥有** `libs/common/include` 和 `libs/core/include` 这两条 `-I` 路径，否则连 `codec.h` 都展开不下去！

带着这个事实，再看 [libs/codec/CMakeLists.txt](libs/codec/CMakeLists.txt)：

```cmake
add_library(syslab_codec STATIC
    src/codec.c
)
add_library(syslab::codec ALIAS syslab_codec)

target_include_directories(syslab_codec
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# 故障演示开关：
#   默认（OFF）: codec.h 公开包含了 core.h，因此使用 PUBLIC 链接 syslab::core（正确）
#   开启（-DBROKEN_VISIBILITY=ON）: 故意错写成 PRIVATE，观察下游 app 编译时如何报错
if(BROKEN_VISIBILITY)
    target_link_libraries(syslab_codec
        PUBLIC  syslab::common
        PRIVATE syslab::core
    )
else()
    target_link_libraries(syslab_codec
        PUBLIC syslab::common
        PUBLIC syslab::core
    )
endif()
```

逐点看懂这份文件：
1. **`PUBLIC syslab::common` 与 `PUBLIC syslab::core`**：因为 `codec.h` 的公开接口直接暴露了 `common_defs.h` 和 `core.h`，所以 `syslab_codec` 对它俩的依赖 **必须** 写成 **`PUBLIC`**——不仅 `codec.c` 自己编译能拿到 `-Icommon/include` 和 `-Icore/include`，还会把这两条依赖的公开属性继续往外传给链接 `syslab::codec` 的下游。
2. **`if(<条件>) ... else() ... endif()`**：CMake 的条件分支语句，这里读取的 `BROKEN_VISIBILITY` 正是顶层 `CMakeLists.txt` 用 `option()` 定义的开关。
   - 默认 `BROKEN_VISIBILITY=OFF`，走 `else()` 分支（正确配置）；
   - 当我们手动传入 `-DBROKEN_VISIBILITY=ON`，就会走 `if()` 分支，故意把 `syslab::core` 降级成 `PRIVATE`——稍后在第七节亲自验证它如何把下游 `app` 编译弄崩。

---

## 五、第四步：`app` —— 下游如何自动继承全部属性

最后，CMake 进入第四个子目录 `app`。先看 [app/main.c](app/main.c) 的开头：

```c
#include "codec.h" /* 只需包含 codec.h，它会间接引入 core.h 与 common_defs.h */
#include <stdio.h>
```

再看 [app/CMakeLists.txt](app/CMakeLists.txt) 全文——**只有两句有效代码**：

```cmake
add_executable(demo_app
    main.c
)

target_link_libraries(demo_app PRIVATE syslab::codec)
```

停下来对比一下实验 05 的 Makefile：
- `app/CMakeLists.txt` **没有写一行 `target_include_directories`**；
- **没有写一行 `target_compile_options`**；
- **甚至没有手动写链接 `syslab::core`**。

为什么编译 `demo_app` 不仅能找到 3 个库的头文件，还能拿到 `-g -O0 -Wall -Wextra -std=c11`，并且最终链接时连 `libsyslab_core.a` 的顺序都不会错？

顺着刚刚走完的 4 个目录，把整条属性传递链串起来看：

```mermaid
flowchart LR
    COM["syslab::common: -Icommon/include, -g -O0 -Wall -Wextra, c_std_11"] -->|"INTERFACE -> PUBLIC"| CODEC["syslab::codec"]
    CORE["syslab::core: -Icore/include (PUBLIC), 隐藏 core/src (PRIVATE)"] -->|"PUBLIC"| CODEC
    CODEC -->|"+ -Icodec/include -> 全部传递给"| APP["demo_app (自动获 3 个 -I + 警告选项 + 链接 codec 再链接 core)"]

    style COM fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style CORE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style CODEC fill:#fef3c7,stroke:#d97706,color:#78350f
    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

- `demo_app` 本身是最终可执行程序，不会再被其它 Target 链接，它是依赖树的终点，因此这里直接用 `PRIVATE` 即可；
- `libs/core/src` 因为被 `syslab_core` 标记为 `PRIVATE`，在这一整条链路上被严密拦截，`demo_app` 完全看不到 `core_internal.h`。

---

## 六、回头归纳：Target 思维与三类作用域真值表

把刚才亲手走完的 4 个真实文件抽象提炼一下，现代 CMake 的核心模型就全部清晰了。

### 6.1 什么是 Target（目标）？

在现代 CMake 中，不要把一个库仅仅看成磁盘上的 `.a` 文件，而要把它看成一个 **自带两份说明书的对象（Target）**：
- **构建需求（Build Requirements）**：编我自己时，需要哪些 `-I` 路径、编译选项与依赖库；
- **使用需求（Usage Requirements）**：别人链接我时，应该自动继承哪些 `-I` 路径、编译选项与传递依赖库。

本实验用到的 Target 类型汇总如下：

| 创建命令 | 目标类型 | Linux 下的实际产物 | 典型用途 |
|---|---|---|---|
| `add_executable(demo_app main.c)` | 可执行程序 | `demo_app` | 最终运行的程序入口 |
| `add_library(syslab_core STATIC ...)` | 静态库 | `libsyslab_core.a` | 打包 `.o` 供其它模块或程序静态链接 |
| `add_library(foo SHARED ...)` | 动态库 | `libfoo.so` | 运行时动态加载的共享库 |
| `add_library(syslab_common INTERFACE)` | 接口库 | **无二进制产物** | 纯头文件库，或承载公共 `-I`、警告参数与语言标准的配置包 |

### 6.2 `PUBLIC / PRIVATE / INTERFACE` 真值表

无论在 `target_include_directories`、`target_compile_options`、`target_compile_features` 还是 `target_link_libraries` 中，这三个关键字的语义完全一致：

假设在目标 **`A`** 上配置了一条属性（头文件路径、编译选项或依赖目标）：

| 作用域关键字 | 目标 **`A` 自己编译时** 用不用？ | 链接了 `A` 的 **下游目标 `B`** 继不继承？ | 对应本实验中的例子 |
|---|---|---|---|
| **`PRIVATE`** | ✅ 用 | ❌ 不继承 | `syslab_core` 的 `src/` 目录；`syslab_core` 链接 `syslab::common`；`demo_app` 链接 `syslab::codec` |
| **`INTERFACE`** | ❌ 不用 | ✅ 继承 | `syslab_common` 的 `include/`、`-g -O0 -Wall -Wextra`、`c_std_11` |
| **`PUBLIC`** | ✅ 用 | ✅ 继承 | `syslab_core` 的 `include/`；`syslab_codec` 链接 `syslab::core` 与 `syslab::common` |

用集合关系可以记住：**`PUBLIC` = `PRIVATE` + `INTERFACE`**。

**实战选型原则**：
- 被依赖库的头文件出现在你的 **公开 `.h`** 里 → 用 **`PUBLIC`**；
- 被依赖库的头文件只出现在你的 **内部 `.c`** 里（或你是终点可执行程序） → 用 **`PRIVATE`**（此时静态库 `.a` 在最终链接时仍会被 CMake 自动带入，但不会把 `-I` 头文件路径泄露给下游）；
- 你自己是无 `.c` 源码的纯头文件/配置库 → 用 **`INTERFACE`**。

---

## 七、在容器里动手验证：对比正常构建与可见性故障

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

仔细核对 `-v` 打印出的三条关键底层命令：

1. **编译 `syslab_core` 的 `checksum.c` 时**（同时拿到了 `PUBLIC` 的 `include/`、`PRIVATE` 的 `src/`，以及从 `syslab::common` 继承来的 `common/include` 与警告参数）：
   ```text
   /usr/bin/cc -I.../libs/core/include -I.../libs/core/src -I.../libs/common/include -g -O0 -Wall -Wextra ... -c .../libs/core/src/checksum.c
   ```
2. **编译 `demo_app` 的 `app/main.c` 时**（自动拿到了 3 个公开头文件目录，且成功隔离了 `libs/core/src`）：
   ```text
   /usr/bin/cc -I.../libs/codec/include -I.../libs/common/include -I.../libs/core/include -g -O0 -Wall -Wextra ... -c .../app/main.c
   ```
3. **最终链接 `demo_app` 时**（CMake 自动拉入传递依赖并排好静态库顺序）：
   ```text
   /usr/bin/cc app/CMakeFiles/demo_app.dir/main.c.o -o app/demo_app libs/codec/libsyslab_codec.a libs/core/libsyslab_core.a
   ```
   对比实验 05 中因为手写链接顺序颠倒触发的 `BAD_LINK_ORDER=1` 报错：在 CMake 中，只要如实声明 `demo_app → codec → core`，**链接顺序会由 CMake 按依赖图拓扑排序自动生成**，把调用方 `libsyslab_codec.a` 放在前面、被调用方 `libsyslab_core.a` 放在后面。

运行输出：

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

验证完毕后清理临时构建目录：

```bash
rm -rf build build-broken
```

---

## 八、当前这版多目录 CMake 工程的边界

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

## 九、本节速查与练习

### 常用命令与语法速查

| 命令 / 语法 | 作用 |
|---|---|
| `add_subdirectory(subdir)` | 引入子目录的 `CMakeLists.txt` 并在 `build/` 下镜像输出目录 |
| `add_library(name STATIC ...)` | 声明静态库目标（Linux 下生成 `lib<name>.a`） |
| `add_library(name SHARED ...)` | 声明动态库目标（Linux 下生成 `lib<name>.so`） |
| `add_library(name INTERFACE)` | 声明纯头文件/配置接口库（无 `.c` 源码，不产出 `.a` / `.so`） |
| `add_library(ns::name ALIAS name)` | 为已存在的真实目标创建带命名空间的只读别名，拼写错误在配置期立刻暴露 |
| `target_link_libraries(A PUBLIC\|PRIVATE\|INTERFACE B)` | 声明目标 `A` 依赖目标 `B` 并控制属性传播范围 |
| `target_compile_features(A ... c_std_11)` | 声明 C11 语言标准要求（自动按编译器翻译为 `-std=c11` 等参数） |
| `${CMAKE_CURRENT_SOURCE_DIR}` | 当前正在解析的 `CMakeLists.txt` 所在的绝对目录路径 |
| `option(VAR "desc" OFF)` | 定义布尔配置开关（可通过 `-DVAR=ON` 覆盖） |

### 动手试试看

1. 在 `app/main.c` 中尝试新增一行 `#include "core_internal.h"` 并重新构建，验证 `libs/core` 的 `PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src` 确实把内部头文件隔离在了下游之外（测完删掉该行）。
2. 如果你把 `libs/codec/include/codec.h` 中的 `core_crc_t` 改成 `uint32_t` 并把 `#include "core.h"` 移到 `libs/codec/src/codec.c` 内部，然后把 `codec → core` 改成 `PRIVATE`，再编译 `demo_app`（前提是 `app/main.c` 不直接调用 `core_log`），用 `-v` 观察链接命令里 CMake 是否 **仍然** 自动帮 `demo_app` 链接上了 `libsyslab_core.a`！思考为什么静态库即便用 `PRIVATE` 链接也会把 `.a` 文件本身传递到最终链接命令，而不会传递 `-I` 头文件路径。
3. 在 `app/CMakeLists.txt` 里把 `syslab::codec` 故意拼错成 `syslab::codc` 和 `syslab_codc` 分别跑一次 `cmake -S . -B build-err`，亲眼对比带 `::` 别名与不带 `::` 时报错阶段的区别（测完还原并 `rm -rf build-err`）。

### 常见报错排查

| 报错信息 | 原因 | 解决方法 |
|---|---|---|
| `fatal error: core.h: No such file or directory`（但 `codec.c` 自己编过了） | `codec.h` 公开包含了 `core.h`，却在 `target_link_libraries` 中把 `syslab::core` 写成了 `PRIVATE` | 将 `target_link_libraries` 中的 `PRIVATE` 改为 `PUBLIC` |
| `INTERFACE library can only be used with the INTERFACE keyword` | 对 `add_library(... INTERFACE)` 目标使用了 `PRIVATE` 或 `PUBLIC` | 将该目标上的所有 `target_*` 作用域全部改为 `INTERFACE` |
| `target_include_directories can not be used on an ALIAS target` | 把属性写在了只读别名（如 `syslab::core`）而不是真实目标 `syslab_core` 上 | `target_*` 命令左边改用真实目标名 `syslab_core` |
| `Target "demo_app" links to: syslab::codc but the target was not found.` | 目标名拼写错误，或 `add_subdirectory` 顺序漏掉了定义该目标的子目录 | 核对目标别名拼写及顶层 `add_subdirectory` 列表 |

---

## 下一步

继续进入实验 08（配置生成、生成器表达式与 `CTest`），把写死的 `-g -O0` 升级为按构建类型动态切换的现代配置体系。
