# 实验 10：ARM64 交叉编译 Toolchain 与 `CMakePresets.json`

> 🎯 **目标**：从你在实验 04 学过的 `CROSS_COMPILE=aarch64-linux-gnu-` 出发，彻底看懂为什么 CMake 交叉编译不能只换编译器、什么是 **Sysroot 搜索隔离**；逐行掌握 **`arm64-toolchain.cmake`** 中 `CMAKE_SYSTEM_NAME` 与 `CMAKE_FIND_ROOT_PATH_MODE_*` 四条规则的真实作用；再用 **`CMakePresets.json`** 把 Debug / Release / ASan / ARM64 四套冗长配置固化成团队统一的一键预设，为整个 `01-build-systems` 模块画上句号。
>
> 🖥️ **运行环境**：`[Host 容器]`（含 `aarch64-linux-gnu-gcc` 交叉编译工具链）
>
> ⏱️ **预计耗时**：约 35 分钟
>
> 📖 **前置要求**：[实验 04：内置函数、多模式与交叉编译](../04-engineering-and-cross-build/)、[实验 09：外部依赖接入与库安装导出](../09-cmake-deps-and-install/)

---

## 一、先看两个现实痛点：本实验到底解决什么问题？

走到实验 09 结束，你已经能用现代 CMake 组织多模块工程、配置 Debug/Release/ASan、接入第三方库并打包导出了。但在真正的 Linux 与嵌入式开发（比如给泰山派 RK3566 或 QEMU ARM64 开发板写程序）里，立刻会撞上最后两道坎：

### 痛点 1：CMake 交叉编译为什么不能只传 `-DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc`？

回想实验 04 的 Makefile：我们只需要在命令行传一个 `CROSS_COMPILE=aarch64-linux-gnu-`，就能在 x86_64 容器里编出 ARM64 程序。

到了 CMake 里，很多新手的第一反应是：

```bash
# ❌ 危险的半吊子写法：只换编译器，没有隔离库查找路径！
cmake -S . -B build-arm64 -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc
```

如果工程只用了 C 标准库，这样碰巧能编过；但只要代码里调用了实验 09 学过的 `find_package(ZLIB)` 或 `find_library(z)`，立刻就会发生“**架构串味**”：

```mermaid
flowchart LR
    CC["aarch64-linux-gnu-gcc (编译出 ARM64 的 main.o)"] --> LD["ARM64 链接器"]
    FP["CMake find_library(z) 未做路径隔离"] -->|"顺手去宿主机 /usr/lib 搜"| X86["宿主机 x86_64 的 /usr/lib/x86_64-linux-gnu/libz.so"]
    X86 -->|"把 x86 库硬塞给 ARM64 链接器!"| LD
    LD --> ERR["链接惨败: libz.so: file in wrong format!"]

    style CC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style X86 fill:#fef3c7,stroke:#d97706,color:#78350f
    style ERR fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

要安全地交叉编译，必须同时告诉 CMake 两件事：**换用 ARM64 编译器**，并且 **严禁去宿主机 `/usr/lib` 抓 x86 库，只准去 ARM64 目标板的库目录找**。这就是 **Toolchain（工具链）文件** 存在的全部意义。

### 痛点 2：配置命令越来越长，既难记又没法让 IDE 识别

回看实验 06 ~ 09，一个稍规范的 CMake 项目，每次配置都要敲一长串 `-D` 参数：

```bash
# 每次切换构建模式都要背一遍这些参数，少敲一个就踩坑：
cmake -S . -B build/arm64-debug -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=cmake/arm64-toolchain.cmake \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DBUILD_TESTING=OFF
```

如果团队有 Debug、Release、ASan、ARM64 四套模式：
- 靠人脑记容易敲错；
- 自己写一堆 `build_debug.sh`、`build_arm64.sh`，虽然终端能跑，但 **VS Code（CMake Tools 插件）、CLion、CI 流水线都看不懂你的私有脚本**！

CMake 官方从 3.19 起推出了标准化的 **`CMakePresets.json`（构建预设文件）**：把四套配置写成一份受 Git 管理的 JSON，终端和 IDE 统一只需一条 **`cmake --preset arm64-debug`**。

### 先看本实验的完整目录树

```text
10-cmake-toolchain-and-presets/
├── CMakeLists.txt                   # 顶层工程：支持宿主机与 ARM64 交叉编译，内置 Sysroot 隔离探测开关
├── CMakePresets.json                # 预设清单：固化 debug / release / asan / arm64-debug 四套预设
├── cmake/
│   └── arm64-toolchain.cmake        # ARM64 交叉编译工具链文件（核心主角 1）
├── include/
│   └── sysinfo_util.h               # 公共头文件：查询目标架构、指针位宽与校验和
├── src/
│   ├── sysinfo_util.c               # 通过 __aarch64__ / __x86_64__ 预定义宏识别目标架构
│   └── main.c                       # 打印编译目标架构、构建模式与校验和
└── tests/
    └── test_sysinfo.c               # 宿主机单元测试（交叉编译时由预设自动关闭）
```

---

## 二、先打通底层直觉：什么是交叉编译与 Sysroot？

在看 `arm64-toolchain.cmake` 里的那些长变量名之前，先把物理世界里的 **两台机器、两套目录** 画清楚：

| 概念 | 在本实验中的对应物 | 里面装着什么？ |
|---|---|---|
| **Host（宿主机 / 开发机）** | 你正在敲命令的 Docker 容器（`x86_64` CPU） | 编代码用的工具程序（`cmake`、`ninja`、`aarch64-linux-gnu-gcc`、`python3`），以及给 x86_64 程序用的 `/usr/include`、`/usr/lib/x86_64-linux-gnu/` |
| **Target（目标机 / 开发板）** | ARM64 Linux 板子（如泰山派 RK3566 / QEMU arm64） | 最终要运行 `sysinfo_demo` 的 ARM64 CPU |
| **Sysroot（目标板根目录镜像）** | 容器里的 **`/usr/aarch64-linux-gnu/`**（或厂商 SDK 提供的 `sysroot/`） | 专门给 ARM64 程序编译链接用的头文件（`include/`）和 ARM64 库文件（`lib/`） |

```mermaid
flowchart LR
    subgraph HOST["开发机 Host (x86_64 容器)"]
        TOOLS["构建工具: cmake / ninja / python3 (必须在 Host 运行!)"]
        XCC["交叉编译器: aarch64-linux-gnu-gcc (在 Host 运行, 产出 ARM64 代码)"]
        HLIB["Host 系统库: /usr/lib/x86_64-linux-gnu/libz.so (给 x86 用的, ARM64 绝对不能碰!)"]
    end
    subgraph SYSROOT["目标板 Sysroot (/usr/aarch64-linux-gnu 或厂商 SDK sysroot)"]
        TINC["ARM64 头文件: include/"]
        TLIB["ARM64 库文件: lib/libc.so.6 等"]
    end
    subgraph TARGET["目标板 Target (ARM64 开发板 / QEMU)"]
        BIN["sysinfo_demo (ELF AArch64 可执行程序)"]
    end

    TOOLS -.->|"调度构建"| XCC
    TINC -->|"ONLY 从这里找头文件"| XCC
    TLIB -->|"ONLY 从这里找库"| XCC
    XCC -->|"编出 ARM64 程序"| BIN

    style TOOLS fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style HLIB fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style TINC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style TLIB fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style BIN fill:#dcfce7,stroke:#16a34a,color:#14532d
```

请盯住这张图记住一条铁律，后面四行配置你一秒就能背出来：
> **构建期要执行的“工具程序（Program）”必须在开发机 Host 上跑，所以只去 Host 找；**
> **要编译链接进目标程序的“头文件（Include）、库文件（Library）、CMake 包（Package）”必须匹配目标板 CPU，所以只去 Sysroot 找！**

---

## 三、前半场：逐行拆解 `cmake/arm64-toolchain.cmake`

### 3.1 关键时机：为什么必须用 `-DCMAKE_TOOLCHAIN_FILE=...`，而不能写在 `CMakeLists.txt` 里？

回想实验 06 讲的 `project(... LANGUAGES C)`：当 CMake 执行到 `project()` 这一行时，会立刻去探测 C 编译器、测试它能不能编出可执行程序、并把编译器路径锁死进 `CMakeCache.txt`。

如果你把 `set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)` 写在 `CMakeLists.txt` 里的 `project()` 后面，**早就晚了**——此时 CMake 已经默认锁死了宿主机的 `/usr/bin/cc`！

而通过命令行 `-DCMAKE_TOOLCHAIN_FILE=cmake/arm64-toolchain.cmake`（或预设里的 `"toolchainFile"`）传入的工具链文件，会在 **`project()` 探测编译器之前** 就被 CMake 优先执行：

```mermaid
flowchart LR
    S1["1. 启动 cmake -DCMAKE_TOOLCHAIN_FILE=..."] --> S2["2. 优先加载 arm64-toolchain.cmake (设定目标架构、交叉编译器与 Sysroot)"]
    S2 --> S3["3. 进入 CMakeLists.txt 执行 project() (此时用 aarch64-linux-gnu-gcc 做检测!)"]
    S3 --> S4["4. 后续 find_library / 编译 / 链接全部按 ARM64 规则执行"]

    style S2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S3 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S4 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

此外，把交叉编译配置抽离成独立的 `cmake/arm64-toolchain.cmake` 还有一个巨大的工程好处：**`CMakeLists.txt` 本身完全保持架构无关**——今天编 x86_64，明天换个 `arm64-toolchain.cmake` 编 ARM64，后天换个 `riscv64-toolchain.cmake` 编 RISC-V，业务 `CMakeLists.txt` 一行代码都不用改！

### 3.2 逐块拆解 [`cmake/arm64-toolchain.cmake`](cmake/arm64-toolchain.cmake) 全文

整份工具链文件只有 10 行有效代码，分成清晰明了的 4 组：

```cmake
# 1. 声明目标运行环境（设置 CMAKE_SYSTEM_NAME 后，CMake 会自动将 CMAKE_CROSSCOMPILING 置为 TRUE）
set(CMAKE_SYSTEM_NAME      Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

# 2. 指定交叉编译器（用于将源码编译成 ARM64 机器码）
set(CMAKE_C_COMPILER   aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)

# 3. 指定目标板 Sysroot / 库搜索根目录
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)

# 4. 四大查找隔离策略
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
```

逐组讲透每一行：

1. **第 1 组：声明目标机身份**
   - `CMAKE_SYSTEM_NAME Linux`：告诉 CMake 目标板跑的是 Linux（如果是无操作系统的单片机裸机，通常写 `Generic`）。**重要机制**：只要你在 Toolchain 文件里显式设置了 `CMAKE_SYSTEM_NAME`，CMake 就会自动把内置布尔变量 **`CMAKE_CROSSCOMPILING`** 设为 **`TRUE`**！
   - `CMAKE_SYSTEM_PROCESSOR aarch64`：声明目标 CPU 架构为 64 位 ARM。
2. **第 2 组：指定交叉编译器**
   - 告诉 CMake 别找宿主机默认的 `gcc` / `g++`，改用 `aarch64-linux-gnu-gcc` / `aarch64-linux-gnu-g++`（对应实验 04 Makefile 里的 `CROSS_COMPILE=aarch64-linux-gnu-`）。如果交叉工具链不在 `PATH` 环境变量里，这里直接写绝对路径即可（如 `/opt/toolchain/bin/aarch64-linux-gnu-gcc`）。
3. **第 3 组：指定目标板搜索根目录 `CMAKE_FIND_ROOT_PATH`**
   - 告诉 CMake 的 `find_library` / `find_path` / `find_package`：“目标板的东西都装在 `/usr/aarch64-linux-gnu` 这棵目录下”。
   - 未来对接泰山派 RK3566 等开发板厂商 SDK 时，把这里换成厂商提供的 `sysroot` 目录（如果厂商 SDK 含完整 libc，往往还会顺带设置 `CMAKE_SYSROOT`，它会自动给编译器加上 `--sysroot=...` 参数）。
4. **第 4 组：四大搜索隔离策略 `CMAKE_FIND_ROOT_PATH_MODE_*`**
   这四行是交叉编译防呆的核心，先看三个可选值的含义：
   - **`NEVER`**：**绝不去** `CMAKE_FIND_ROOT_PATH` 里找，**只搜宿主机 Host**；
   - **`ONLY`**：**只去** `CMAKE_FIND_ROOT_PATH` 里找，**严禁搜宿主机 Host**；
   - **`BOTH`**：先搜 `CMAKE_FIND_ROOT_PATH`，找不到再去宿主机兜底（交叉编译库时很危险，容易悄悄抓到 x86 库！）。

   把四条策略对照第二章的双世界铁律放在一张表里，立刻过目不忘：

   | 变量名 | 查找对象 | 推荐设置 | 为什么这样设？ |
   |---|---|---|---|
   | `CMAKE_FIND_ROOT_PATH_MODE_PROGRAM` | 可执行工具（`ninja`、`python3`、`protoc`） | **`NEVER`** | 构建期工具要在 **开发机 Host（x86_64）** 上执行，ARM64 版工具在开发机根本跑不起来 |
   | `CMAKE_FIND_ROOT_PATH_MODE_LIBRARY` | 静态/动态库（`.a` / `.so`） | **`ONLY`** | 只能链接 **ARM64 库**，严禁误抓宿主机 `/usr/lib/x86_64-linux-gnu/` 下的 x86 库 |
   | `CMAKE_FIND_ROOT_PATH_MODE_INCLUDE` | 头文件（`.h`） | **`ONLY`** | 避免混入宿主机 x86 架构专属的头文件宏定义 |
   | `CMAKE_FIND_ROOT_PATH_MODE_PACKAGE` | CMake 包配置（`*Config.cmake`） | **`ONLY`** | 防止 `find_package` 误加载宿主机安装目录里的 x86 包配置 |

   ```mermaid
   flowchart TD
       FIND["CMake 执行查找命令"] --> P["find_program() 找构建工具"]
       FIND --> L["find_library() / find_path() / find_package() 找库、头文件、包"]
       P -->|"MODE_PROGRAM = NEVER"| H["只查宿主机 Host (/usr/bin)"]
       L -->|"MODE_LIBRARY / INCLUDE / PACKAGE = ONLY"| S["只查目标板 Sysroot (/usr/aarch64-linux-gnu)"]
       S -.->|"找不到就诚实报 NOTFOUND, 绝不偷抓宿主机 x86 库!"| SAFE["彻底杜绝架构串味"]

       style H fill:#f3e8ff,stroke:#9333ea,color:#581c87
       style S fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
       style SAFE fill:#dcfce7,stroke:#16a34a,color:#14532d
   ```

### 3.3 看看 [`CMakeLists.txt`](CMakeLists.txt) 如何配合与验证隔离

在 [`CMakeLists.txt`](CMakeLists.txt) 里，我们特意加了两段非常实用的观测代码：

```cmake
# 1. 在配置阶段打印清晰的构建摘要，一眼核对当前是不是交叉编译
message(STATUS "=== Build Summary ===")
message(STATUS "  CMAKE_CROSSCOMPILING : ${CMAKE_CROSSCOMPILING}")
message(STATUS "  Target System / Arch : ${CMAKE_SYSTEM_NAME} / ${CMAKE_SYSTEM_PROCESSOR}")
message(STATUS "  C Compiler           : ${CMAKE_C_COMPILER}")
message(STATUS "  Build Type           : ${CMAKE_BUILD_TYPE}")

# 2. 隔离探测开关：开启后主动查系统 libz，亲眼验证宿主机 vs ARM64 的查找结果差异！
if(CHECK_HOST_ZLIB_LEAK)
    find_library(PROBED_ZLIB NAMES z)
    message(STATUS "  [Sysroot Probe] find_library(z) => ${PROBED_ZLIB}")
endif()
```

稍后在第五章实操时，打开 `-DCHECK_HOST_ZLIB_LEAK=ON`，你会亲眼看到：
- 宿主机 `debug` 模式下：`find_library(z)` 找到了 `/usr/lib/x86_64-linux-gnu/libz.so`；
- ARM64 `arm64-debug` 模式下：`find_library(z)` 诚实返回 `PROBED_ZLIB-NOTFOUND` —— `ONLY` 策略成功拦住了宿主机 x86 库的泄露！

另外注意源码 [`src/sysinfo_util.c`](src/sysinfo_util.c)：它通过 GCC 针对不同架构自动定义的预定义宏（`__aarch64__` vs `__x86_64__`）在编译期返回当前目标架构名称，编译出的 ARM64 程序内部就会自带 `"aarch64 (ARM64)"` 字符串。

---

## 四、后半场：逐块拆解 `CMakePresets.json` —— 把冗长命令固化成一键预设

### 4.1 为什么要用 `CMakePresets.json`，而不用自己写 `build.sh`？

你可能想：把那一长串 `cmake -S . -B ...` 塞进一个 `build_arm64.sh` 脚本不也能省事吗？

区别在于 **通用性与工具生态**：
- 自己写的 `build.sh` 只有人敲终端时能用，**VS Code 的 CMake Tools 插件、CLion、CI 平台根本读不懂你的 Shell 脚本**，你还得在 IDE 设置里手动把 `-DCMAKE_TOOLCHAIN_FILE=...` 再抄一遍；
- **`CMakePresets.json`** 是 CMake 官方标准文件（放在项目根目录，提交进 Git 团队共享）。只要仓库里有它：
  - 命令行直接用 `cmake --preset <名>`、`cmake --build --preset <名>`、`ctest --preset <名>`；
  - VS Code / CLion 打开目录自动在底部状态栏弹出 4 个现成配置让你点选；
  - 新同事克隆仓库后，敲 `cmake --list-presets` 一眼就能看清项目支持哪些构建模式！

> 顺带认识它的兄弟文件 **`CMakeUserPresets.json`**：如果你本机有私有 SDK 路径（如 `/home/me/my-rk-sdk`），不适合提交进 Git 影响别人，就写在 `CMakeUserPresets.json` 里（它可继承 `CMakePresets.json` 中的预设）并加入 `.gitignore`。

### 4.2 先看继承树：用 `hidden: true` + `inherits` 消除重复配置

如果 4 套预设都要写 `"generator": "Ninja"`、`"binaryDir": "${sourceDir}/build/${presetName}"` 和 `"CMAKE_EXPORT_COMPILE_COMMANDS": "ON"`，全复制 4 遍既啰嗦又难改。

`CMakePresets.json` 支持面向对象式的 **预设继承**：先定义一个 `"hidden": true`（对用户隐藏，不会出现在 `--list-presets` 里）的母模板 `"base"`，其余预设用 `"inherits"` 继承并只覆写自己独特的那一两项！

```mermaid
flowchart TD
    BASE["base (hidden: true) —— Ninja + build/${presetName} + compile_commands.json"]
    BASE -->|"inherits"| DBG["debug (+ CMAKE_BUILD_TYPE=Debug)"]
    BASE -->|"inherits"| REL["release (+ CMAKE_BUILD_TYPE=Release)"]
    BASE -->|"inherits"| ARM["arm64-debug (+ toolchainFile=arm64-toolchain.cmake, BUILD_TESTING=OFF)"]
    DBG -->|"inherits"| ASAN["asan (+ SYSLAB_ENABLE_ASAN=ON)"]

    style BASE fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style DBG fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style REL fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style ASAN fill:#fef3c7,stroke:#d97706,color:#78350f
    style ARM fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 4.3 拆解 [`CMakePresets.json`](CMakePresets.json) 的三大区块

一份完整的 `CMakePresets.json` 围绕 CMake 的三个阶段，分成 **配置（`configurePresets`）**、**构建（`buildPresets`）**、**测试（`testPresets`）** 三段，后两段通过 `"configurePreset"` 绑定到第一段：

```mermaid
flowchart LR
    CFG["configurePresets (cmake --preset debug)"] -->|"configurePreset: debug"| BLD["buildPresets (cmake --build --preset debug)"]
    CFG -->|"configurePreset: debug"| TST["testPresets (ctest --preset debug)"]

    style CFG fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style BLD fill:#fef3c7,stroke:#d97706,color:#78350f
    style TST fill:#dcfce7,stroke:#16a34a,color:#14532d
```

打开 [`CMakePresets.json`](CMakePresets.json) 核对核心字段：

```json
{
  "version": 3,
  "cmakeMinimumRequired": { "major": 3, "minor": 21, "patch": 0 },
  "configurePresets": [
    {
      "name": "base",
      "hidden": true,
      "generator": "Ninja",
      "binaryDir": "${sourceDir}/build/${presetName}",
      "cacheVariables": {
        "CMAKE_EXPORT_COMPILE_COMMANDS": "ON"
      }
    },
    {
      "name": "debug",
      "displayName": "Host Debug (x86_64)",
      "inherits": "base",
      "cacheVariables": { "CMAKE_BUILD_TYPE": "Debug" }
    },
    {
      "name": "asan",
      "displayName": "Host Debug + ASan/UBSan (x86_64)",
      "inherits": "debug",
      "cacheVariables": { "SYSLAB_ENABLE_ASAN": "ON" }
    },
    {
      "name": "arm64-debug",
      "displayName": "ARM64 Cross-Compile Debug (aarch64)",
      "inherits": "base",
      "toolchainFile": "${sourceDir}/cmake/arm64-toolchain.cmake",
      "cacheVariables": {
        "CMAKE_BUILD_TYPE": "Debug",
        "BUILD_TESTING": "OFF"
      }
    }
  ],
  "buildPresets": [
    { "name": "debug", "configurePreset": "debug" },
    { "name": "arm64-debug", "configurePreset": "arm64-debug" }
  ],
  "testPresets": [
    { "name": "debug", "configurePreset": "debug", "output": { "outputOnFailure": true } }
  ]
}
```

逐个解释新字段：
- **`"version": 3`**：指定 Preset 规范版本号。当前容器的 CMake 是 `3.22.1`，`version: 3`（CMake 3.21 引入）刚好原生支持 `"toolchainFile"` 字段以及 `configure/build/test` 三类预设。
- **`"${sourceDir}"` 与 `"${presetName}"`**：Preset 内置宏！`binaryDir` 写成 `"${sourceDir}/build/${presetName}"` 后，4 个预设会自动落盘到 `build/debug`、`build/release`、`build/asan`、`build/arm64-debug` 四个互相隔离的目录，彼此零冲突。
- **`"toolchainFile"`**：等价于在命令行传 `-DCMAKE_TOOLCHAIN_FILE=...`。
- **为什么 `arm64-debug` 里设了 `"BUILD_TESTING": "OFF"`，且 `testPresets` 里没有 `arm64-debug`？**
  因为交叉编译出的 `test_sysinfo` 是 **ARM64 机器码**，直接在 x86_64 开发容器里跑 `ctest` 会报 `Exec format error`（除非额外配置 `CMAKE_CROSSCOMPILING_EMULATOR` 为 `qemu-aarch64` 或拷贝到真实开发板 / QEMU ARM64 靶机执行）。

### 4.4 前后对比：使用 Preset 到底省了多少事？

#### 对比 1：ARM64 交叉编译（配置 + 编译）

以前需要手敲完整参数：

```bash
cmake -S . -B build/arm64-debug -G Ninja     -DCMAKE_TOOLCHAIN_FILE=cmake/arm64-toolchain.cmake     -DCMAKE_BUILD_TYPE=Debug     -DCMAKE_EXPORT_COMPILE_COMMANDS=ON     -DBUILD_TESTING=OFF
cmake --build build/arm64-debug
```

用上 `CMakePresets.json` 后：

```bash
cmake --preset arm64-debug
cmake --build --preset arm64-debug
```

#### 对比 2：开启 ASan（配置 + 编译 + 跑测试）

以前需要手敲完整三段命令，并自己记住构建目录和 `--output-on-failure`：

```bash
cmake -S . -B build/asan -G Ninja     -DCMAKE_BUILD_TYPE=Debug     -DCMAKE_EXPORT_COMPILE_COMMANDS=ON     -DSYSLAB_ENABLE_ASAN=ON
cmake --build build/asan
ctest --test-dir build/asan --output-on-failure
```

用上 `CMakePresets.json` 后：

```bash
cmake --preset asan
cmake --build --preset asan
ctest --preset asan
```

---

## 五、在容器里动手验证全部 5 个场景

进入本实验目录：

```bash
cd labs/01-build-systems/10-cmake-toolchain-and-presets
```

### 场景 1：列出所有预设，并用 `debug` 预设走通“配置 → 编译 → 测试”三连

```bash
cmake --list-presets
cmake --preset debug
cmake --build --preset debug
./build/debug/sysinfo_demo
ctest --preset debug
```

`cmake --list-presets` 输出（注意 `"hidden": true` 的 `base` 不会显示出来）：

```text
Available configure presets:

  "debug"       - Host Debug (x86_64)
  "release"     - Host Release (x86_64)
  "asan"        - Host Debug + ASan/UBSan (x86_64)
  "arm64-debug" - ARM64 Cross-Compile Debug (aarch64)
```

运行 `sysinfo_demo` 与 `ctest --preset debug` 输出：

```text
Target Arch : x86_64 (64-bit)
Build Type  : Debug
Sample Text : sensor-ok
Checksum    : 0x1c1010cf
```

```text
1/2 Test #1: unit_sysinfo .....................   Passed    0.00 sec
2/2 Test #2: cli_sysinfo_demo .................   Passed    0.00 sec

100% tests passed, 0 tests failed out of 2
```

---

### 场景 2：并排构建 `release` 与 `asan` 预设

```bash
cmake --preset release && cmake --build --preset release && ctest --preset release
cmake --preset asan    && cmake --build --preset asan    && ctest --preset asan
ldd build/asan/sysinfo_demo | grep -E 'asan|ubsan'
```

`asan` 预设继承自 `debug`，仅用 3 行 JSON 就叠加了 `SYSLAB_ENABLE_ASAN=ON`，`ldd` 确认动态链接了 `libasan.so.6` 和 `libubsan.so.1`，并且 `ctest --preset asan` 全通过。

---

### 场景 3：一键交叉编译 ARM64 程序，并用 `file` / `readelf` 验明真身

```bash
cmake --preset arm64-debug
cmake --build --preset arm64-debug
file build/arm64-debug/sysinfo_demo
readelf -h build/arm64-debug/sysinfo_demo | grep -E 'Class:|Machine:'
strings build/arm64-debug/sysinfo_demo | grep 'aarch64'
./build/arm64-debug/sysinfo_demo || true
```

核对配置阶段打印的构建摘要：

```text
-- === Build Summary ===
--   CMAKE_CROSSCOMPILING : TRUE
--   Target System / Arch : Linux / aarch64
--   C Compiler           : /usr/bin/aarch64-linux-gnu-gcc
--   Build Type           : Debug
```

核对产物检查输出：

```text
build/arm64-debug/sysinfo_demo: ELF 64-bit LSB pie executable, ARM aarch64, ..., interpreter /lib/ld-linux-aarch64.so.1, ..., with debug_info, not stripped
  Class:                             ELF64
  Machine:                           AArch64
```

直接在 x86_64 容器里运行它，内核立刻拒绝执行：

```text
bash: ./build/arm64-debug/sysinfo_demo: cannot execute binary file: Exec format error
```

这正是交叉编译成功的直接铁证——编出的是纯正的 64 位 ARM 可执行文件（带 `-g` 调试符号），传到 ARM64 开发板（如泰山派 RK3566）或 QEMU aarch64 虚拟机上即可直接运行。

---

### 场景 4：亲眼验证 Sysroot 搜索隔离（阻止把宿主机 x86 库错链进 ARM64！）

预设允许在命令行继续追加临时 `-D` 参数覆盖。现在对 `debug` 和 `arm64-debug` 同时打开 `-DCHECK_HOST_ZLIB_LEAK=ON`：

```bash
cmake --preset debug -DCHECK_HOST_ZLIB_LEAK=ON | grep -E 'CROSSCOMPILING|Sysroot Probe'
cmake --preset arm64-debug -DCHECK_HOST_ZLIB_LEAK=ON | grep -E 'CROSSCOMPILING|Sysroot Probe'
```

对比两条实测输出：

```text
# Host (debug 预设): 正常查到宿主机的 x86_64 libz.so
--   CMAKE_CROSSCOMPILING : FALSE
--   [Sysroot Probe] find_library(z) => /usr/lib/x86_64-linux-gnu/libz.so

# ARM64 (arm64-debug 预设): 严守 ONLY 隔离，绝不偷抓宿主机 x86_64 libz.so！
--   CMAKE_CROSSCOMPILING : TRUE
--   [Sysroot Probe] find_library(z) => PROBED_ZLIB-NOTFOUND
```

---

### 场景 5：检查 4 个独立构建目录与 `compile_commands.json`，最后清理

```bash
ls -d build/*
ls -lh build/debug/compile_commands.json build/arm64-debug/compile_commands.json

# 清理构建产物
rm -rf build
```

可以看到 `build/debug`、`build/release`、`build/asan`、`build/arm64-debug` 四个目录互不打架，且因为母模板 `"base"` 开启了 `CMAKE_EXPORT_COMPILE_COMMANDS=ON`，每个目录下都自动生成了供 `clangd` 精准代码跳转用的 `compile_commands.json`。

---

## 六、`01-build-systems` 全模块收官总结：Makefile vs 现代 CMake

恭喜你走完了整个 `01-build-systems` 模块的全部 10 个实验！把上篇（Makefile 01 ~ 05）与下篇（CMake 06 ~ 10）连起来回看，你会发现 **两套构建系统解决的其实是同一组核心工程问题，只是抽象层次不同**：

```mermaid
flowchart LR
    subgraph MK["上篇: Makefile (贴近底层规则与命令行)"]
        M1["01 规则三要素与 mtime 增量"] --> M2["02 变量、自动变量与模式规则"]
        M2 --> M3["03 目录分离与 -MMD/-MP 自动依赖"]
        M3 --> M4["04 多模式 build/ 与 CROSS_COMPILE"]
        M4 --> M5["05 ar rcs 静态库、非递归/递归与 Kbuild"]
    end
    subgraph CM["下篇: 现代 CMake (面向对象 Target 依赖图)"]
        C6["06 Configure/Generate/Build 与 Ninja"] --> C7["07 Target、ALIAS 与 PUBLIC/PRIVATE/INTERFACE"]
        C7 --> C8["08 CMAKE_BUILD_TYPE、configure_file、$<...> 与 CTest"]
        C8 --> C9["09 IMPORTED 名片、find_package 与 install(EXPORT)"]
        C9 --> C10["10 Toolchain Sysroot 隔离与 CMakePresets.json"]
    end

    M5 --> C6

    style M1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style M5 fill:#fef3c7,stroke:#d97706,color:#78350f
    style C6 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style C10 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### Makefile 与现代 CMake 能力对照表

| 工程需求 | Makefile（实验 01 ~ 05） | 现代 CMake（实验 06 ~ 10） |
|---|---|---|
| 头文件依赖追踪 | 手写 `DEPFLAGS := -MMD -MP` + `-include $(DEPS)` | 生成器自动管理（Ninja / Make 原生带 `-MD -MF`） |
| 多模块头文件路径与链接顺序 | 手工维护 `CPPFLAGS` 与库先后顺序（写反即 `undefined reference`） | 按 `PUBLIC / PRIVATE / INTERFACE` 声明依赖，CMake 自动传播 `-I` 并拓扑排序链接 |
| 多构建模式（Debug / Release / ASan） | 自己拼 `build/$(ARCH)-$(BUILD)/` 与 `ifeq` 分支 | `CMAKE_BUILD_TYPE` + 生成器表达式 `$<...>` + `CMakePresets.json` |
| 引入第三方库 & 打包发布 | 手写 `pkg-config` 或硬编码 `-I/-L/-l` | `find_package`（Module / Config）+ `PkgConfig` + `install(EXPORT)` |
| ARM64 交叉编译 | 命令行 `CROSS_COMPILE=aarch64-linux-gnu-` | 独立 `arm64-toolchain.cmake` + Sysroot 四项查找隔离 |
| IDE 代码跳转（`clangd`） | 需借助外部工具 `bear -- make` 拦截生成 | 内置 `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON` 原生直出 |

### 真实项目怎么选型？

- **选 Makefile / Kbuild**：编写 Linux 内核模块 / 驱动（内核 Kbuild 强制使用）、只有 1~5 个源文件的极简 C 工具、单片机极简裸机工程、或维护已有 Makefile 老项目；
- **选现代 CMake + Ninja + `CMakePresets.json`**：中大型多模块 C/C++ 应用、同时面向 Linux / Windows / ARM64 开发板交叉编译、接入多个第三方 SDK 库、需要对外发布标准库安装包、以及需要 VS Code / CLion 开箱即用协作的工程。

---

## 七、本节速查与练习

### 常用命令与语法速查

| 命令 / 字段 | 作用 |
|---|---|
| `-DCMAKE_TOOLCHAIN_FILE=<path>` | 在 `project()` 探测编译器之前加载交叉编译工具链文件 |
| `CMAKE_SYSTEM_NAME` / `CMAKE_SYSTEM_PROCESSOR` | 声明目标板系统与 CPU 架构（设置前者会自动开启 `CMAKE_CROSSCOMPILING=TRUE`） |
| `CMAKE_FIND_ROOT_PATH` | 指定目标板 Sysroot / 库搜索根目录 |
| `CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER` | 查找构建期宿主机工具时，绝不去目标板目录找 |
| `CMAKE_FIND_ROOT_PATH_MODE_{LIBRARY,INCLUDE,PACKAGE} ONLY` | 查找目标库、头文件、包配置时，只准在目标板目录找 |
| `cmake --list-presets` | 列出 `CMakePresets.json` 中全部非隐藏配置预设 |
| `cmake --preset <name>` | 按指定预设执行 Configure + Generate |
| `cmake --build --preset <name>` | 按指定预设执行编译 |
| `ctest --preset <name>` | 按指定预设执行测试 |
| `"hidden": true` + `"inherits"` | 在 `CMakePresets.json` 中抽取公共母模板，消除重复配置 |

### 动手试试看

1. **体验 `CMAKE_FIND_ROOT_PATH_MODE_LIBRARY` 设成 `BOTH` 的危险后果**：临时把 `cmake/arm64-toolchain.cmake` 里的 `CMAKE_FIND_ROOT_PATH_MODE_LIBRARY` 从 `ONLY` 改成 `BOTH`，再执行 `cmake --preset arm64-debug -DCHECK_HOST_ZLIB_LEAK=ON`，亲眼看看 ARM64 交叉编译怎么悄悄抓到了宿主机的 `/usr/lib/x86_64-linux-gnu/libz.so`（测完立刻改回 `ONLY`！）。
2. **新增一个 `arm64-release` 预设**：在 `CMakePresets.json` 的 `configurePresets` 中新增一个继承自 `"arm64-debug"` 的 `"arm64-release"`（只需把 `CMAKE_BUILD_TYPE` 覆写为 `"Release"`），并在 `buildPresets` 中配对添加后执行 `cmake --preset arm64-release && cmake --build --preset arm64-release`，对比 `ls -lh build/arm64-debug/sysinfo_demo build/arm64-release/sysinfo_demo` 的文件体积差异。
3. **体验 `CMakeUserPresets.json`**：在当前目录新建一个 `CMakeUserPresets.json`（先加进 `.gitignore` 或测完删除），继承 `"debug"` 预设并把 `binaryDir` 改为 `${sourceDir}/build/my-local`，运行 `cmake --list-presets` 验证 CMake 自动合并了工程预设与个人预设。

### 常见报错排查

| 报错信息 | 原因 | 解决方法 |
|---|---|---|
| `aarch64-linux-gnu-gcc: No such file or directory` | 未安装 ARM64 交叉工具链，或不在 `PATH` 中 | 容器内确认 `which aarch64-linux-gnu-gcc`；外部 SDK 请在 toolchain 文件中写编译器绝对路径 |
| `libxxx.so: file in wrong format`（交叉编译链接报错） | 没用 Toolchain 文件，或把 `CMAKE_FIND_ROOT_PATH_MODE_LIBRARY` 设成了 `BOTH` / `NEVER`，误链了宿主机 x86 库 | 确保使用 `-DCMAKE_TOOLCHAIN_FILE=...` 且 `LIBRARY / INCLUDE / PACKAGE` 三项模式均为 `ONLY` |
| `CMake Error: Could not read presets from ...: Unrecognized "version"` | `CMakePresets.json` 的 `"version"` 字段高于当前 CMake 支持版本（如在 CMake 3.22 中写了 `"version": 6`） | 将 `"version"` 调整为当前 CMake 支持的版本（CMake 3.21+ 用 `3`，3.23+ 用 `4`，3.25+ 用 `6`） |
| 交叉编译后运行 `ctest` 报 `Exec format error` | 在 x86_64 开发机上直接执行了 ARM64 可执行测试文件 | 交叉编译预设中设 `BUILD_TESTING=OFF`，或把测试二进制放到 ARM64 开发板 / QEMU 靶机中执行 |

---

## 下一步

你已经完整打通了 **构建系统（Makefile + 现代 CMake）** 全部 10 个核心实验！

接下来的 **模块 `02-elf-and-linking`（ELF、符号与动态链接）** 将把我们刚刚编出来的 `.o`、`.a`、`.so` 和可执行文件彻底切开，用 `readelf`、`nm`、`objdump`、`ldd` 和 `addr2line` 看透二进制世界里的符号解析、动态库 `-fPIC` / GOT / PLT、`RPATH` 与 `soname` 机制。
