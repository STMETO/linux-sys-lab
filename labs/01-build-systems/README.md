# 01 - 构建系统（Makefile 与 CMake）

## 写给谁

本模块面向日常编写 C/C++ 项目的开发者，默认所有实验均在 **开发容器（Host）** 中运行。

前半部分（实验 01~04）系统梳理 **GNU Make**：从规则与变量展开时机起步，逐步推进到自动头文件依赖、源码与产物分离、多模式与交叉编译、以及多目录非递归工程组织；后半部分（实验 05~08）梳理 **现代 CMake**：覆盖 Target 属性传播、生成器表达式、外部依赖接入、安装导出与 `CMakePresets.json`。

```text
Makefile 工程化主线（01 ~ 04）              现代 CMake 工程化主线（05 ~ 08）
┌──────────────────────────────┐          ┌──────────────────────────────┐
│ 01 规则、增量、变量展开与模式 │          │ 05 Target 思维与多目录工程    │
│ 02 自动依赖 -MMD 与 build/   │  ──────► │ 06 config.h、生成器表达式     │
│ 03 函数、多模式与交叉编译     │          │ 07 find_package 与安装导出   │
│ 04 多模块非递归与链接顺序排障 │          │ 08 ARM64 Toolchain 与 Presets│
└──────────────────────────────┘          └──────────────────────────────┘
```

## 实验列表

### 第一部分：Makefile 从入门到工程实战

| 实验 | 主题 | 核心内容 | 状态 |
|---|---|---|---|
| [01-makefile-basics](01-makefile-basics/) | 规则、增量构建、变量展开与模式规则 | 目标/依赖、`=` vs `:=` vs `?=`、`%.o: %.c`、`$@`/`$<`/`$^`、`.PHONY` | ✅ 已完成 |
| [02-makefile-deps-layout](02-makefile-deps-layout/) | 自动头文件依赖、目录分离与并行安全 | 复现头文件改动未重编导致的 ABI 错位、`-MMD -MP`、`build/` 与 `\|` order-only 依赖、`V=1`、`bear -- make` | ✅ 已完成 |
| [03-makefile-engineering](03-makefile-engineering/) | 内置函数、多模式与交叉编译模板 | `wildcard` / `patsubst` / `filter-out`、`BUILD=debug\|release\|asan`、`libutils.a`、`CROSS_COMPILE=` | ✅ 已完成 |
| [04-makefile-multi-dir](04-makefile-multi-dir/) | 多模块工程与静态库链接顺序排障 | 非递归 `include` vs 递归 `$(MAKE) -C`、按 `.o` 粒度提取归档、复现并定位静态库链接顺序错误 | ✅ 已完成 |

### 第二部分：现代 CMake 工程实战

| 实验 | 主题 | 核心内容 | 状态 |
|---|---|---|---|
| `05-cmake-modern-targets` | Target 思维与多目录工程 | `build/` 源码外构建、`PUBLIC`/`PRIVATE`/`INTERFACE`、`add_subdirectory`、`Ninja` | 🚧 下一批编写 |
| `06-cmake-config-genex` | 配置生成、生成器表达式与 CTest | `option()`、`configure_file()`、`$<CONFIG:...>`、`$<BUILD_INTERFACE:...>`、`ctest` | 🚧 下一批编写 |
| `07-cmake-deps-and-install` | 外部依赖接入与库安装导出 | `find_package`、`PkgConfig`、`install(TARGETS ... EXPORT ...)` 生成 `*Config.cmake` | 🚧 下一批编写 |
| `08-cmake-toolchain-presets` | 交叉编译 Toolchain 与 Presets | ARM64 Toolchain 文件、`CMakePresets.json` 统一管理多套配置 | 🚧 下一批编写 |

建议按编号从 [实验 01](01-makefile-basics/) 开始。
