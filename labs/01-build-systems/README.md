# 01 - 构建系统（Makefile 与 CMake）

## 模块定位

本模块面向 C/C++ 与 Linux 开发者，所有实验均在 **开发容器（Host）** 中运行。

> **概念速查**：完成全部 10 个实验后，可阅读 [模块 01 知识总览与核心概念词典（SUMMARY.md）](SUMMARY.md)，按顺序复盘 Makefile 与现代 CMake 的全部核心术语与 10 组易混概念对比。

整个模块分为上下两篇，共 10 个递进实验，每篇 5 节：
- **上篇：Makefile 从原理到工程实战（实验 01 ~ 05）** —— 从手工 `gcc` 编译链接拆解起步，讲透 `make` 的时间戳增量机制与两阶段执行模型，逐步演化出变量与模式规则、源码与 `build/` 目录分离、`-MMD -MP` 自动头文件依赖、多模式隔离与 `CROSS_COMPILE` 交叉编译，最后深入静态库、多目录非递归组织、Kbuild 对照与链接顺序排障。
- **下篇：现代 CMake 工程实战（实验 06 ~ 10）** —— 从元构建模型与 `CMakeCache.txt` 起步，重做三模块工程讲透 Target 与 `PUBLIC`/`PRIVATE`/`INTERFACE` 依赖传播，逐步深入 `configure_file`、生成器表达式、`CTest`、`find_package` 与库安装导出，直至 ARM64 Toolchain 文件与 `CMakePresets.json`。

```mermaid
flowchart LR
    subgraph MK["上篇: Makefile (01 ~ 05)"]
        M1["01 手工编译与 Make 原理"] --> M2["02 变量、自动变量与模式规则"]
        M2 --> M3["03 目录分离、并行与自动依赖"]
        M3 --> M4["04 内置函数、多模式与交叉编译"]
        M4 --> M5["05 静态库、多模块与链接顺序"]
    end

    subgraph CM["下篇: 现代 CMake (06 ~ 10)"]
        C6["06 元构建模型与首个工程"] --> C7["07 Target 与可见性传播"]
        C7 --> C8["08 配置生成、生成器表达式与 CTest"]
        C8 --> C9["09 外部依赖与库安装导出"]
        C9 --> C10["10 ARM64 Toolchain 与 Presets"]
    end

    M5 --> C6

    style M1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style M2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style M3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style M4 fill:#fef3c7,stroke:#d97706,color:#78350f
    style M5 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style C6 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style C7 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style C8 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style C9 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style C10 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

## 实验列表

### 上篇：Makefile 从原理到工程实战（已完结）

| 实验 | 主题 | 本节核心掌握内容 | 状态 |
|---|---|---|---|
| [01-make-mental-model](01-make-mental-model/) | 从手工 `gcc` 到第一份 Makefile | 编译与链接拆分、`make`/`gcc`/`ld` 分工、规则三要素、`mtime` 增量判断、两阶段执行模型、`.PHONY` | ✅ 已完成 |
| [02-vars-and-pattern-rules](02-vars-and-pattern-rules/) | 变量、自动变量、模式规则与输出控制 | 四种赋值符展开时机、`CC` 与 `CFLAGS` 参数详解、`$@`/`$<`/`$^`/`$*`、`%.o: %.c` 词干匹配、`@` 与 `V=1` | ✅ 已完成 |
| [03-out-of-tree-and-auto-deps](03-out-of-tree-and-auto-deps/) | 构建目录分离、并行安全与自动头文件依赖 | `patsubst` 与后缀替换、`\|` 仅顺序依赖、`make -j` 并行机制、头文件改动 ABI 错位复现、`-MMD -MP -include` | ✅ 已完成 |
| [04-engineering-and-cross-build](04-engineering-and-cross-build/) | 内置函数、多级目录、多模式隔离与交叉编译 | `wildcard`/`filter-out`/`$(@D)`/`$(if)`/`$(error)`、四层标准变量、`BUILD=debug\|release\|asan`、`CROSS_COMPILE` | ✅ 已完成 |
| [05-multi-dir-and-link-order](05-multi-dir-and-link-order/) | 静态库、多模块工程与链接顺序排障 | `ar rcs` 静态库、非递归 `include` vs 递归 `$(MAKE) -C`、Kbuild 对照、单趟扫描排障、`--start-group` | ✅ 已完成 |

### 下篇：现代 CMake 工程实战（已完结）

| 实验 | 主题 | 本节核心掌握内容 | 状态 |
|---|---|---|---|
| [06-cmake-mental-model](06-cmake-mental-model/) | 元构建模型与第一个 CMake 工程 | Configure/Generate/Build 模型、`-S/-B` 源码外构建、`CMakeCache.txt`、`-G Ninja`、`compile_commands.json` | ✅ 已完成 |
| [07-cmake-targets-and-visibility](07-cmake-targets-and-visibility/) | Target 思维、多目录工程与可见性传播 | `add_subdirectory`、`add_library`、`ALIAS` 别名、`PUBLIC`/`PRIVATE`/`INTERFACE` 传播与故障复现 | ✅ 已完成 |
| [08-cmake-config-genex-ctest](08-cmake-config-genex-ctest/) | 配置生成、生成器表达式与 `CTest` | `CMAKE_BUILD_TYPE`、`option()`、`configure_file()`、`$<...>` 生成器表达式、`ctest` | ✅ 已完成 |
| [09-cmake-deps-and-install](09-cmake-deps-and-install/) | 外部依赖接入与库安装导出 | `find_package`（Module/Config 模式）、`PkgConfig`、`$<BUILD_INTERFACE>`/`$<INSTALL_INTERFACE>`、`install(EXPORT)` | ✅ 已完成 |
| [10-cmake-toolchain-and-presets](10-cmake-toolchain-and-presets/) | ARM64 交叉编译 Toolchain 与 Presets | `arm64-toolchain.cmake`、`CMAKE_FIND_ROOT_PATH_MODE_*`、`CMakePresets.json` 多配置管理 | ✅ 已完成 |

建议从 [实验 01：从手工 gcc 到第一份 Makefile](01-make-mental-model/) 按顺序开始，或直接从 [实验 06](06-cmake-mental-model/) 切入 CMake 部分。
