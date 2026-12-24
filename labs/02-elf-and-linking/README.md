# 02 - ELF、符号与动态链接排障

> **运行环境**　开发容器（Host），全部 6 个实验都在容器内完成，无需启动 QEMU。
>
> **当前进度**　6 / 6 已完成。先从 [实验 01：ELF 文件解剖 —— 从文件结构到内存加载](01-elf-anatomy/) 开始；通学完后可查阅 [模块 02 知识总览与核心概念词典（SUMMARY.md）](SUMMARY.md) 集中复盘所有新术语。

## 从构建产物开始

在 [模块 01](../01-build-systems/) 中，我们把 `.c` 编译成 `.o`，用 `ar` 把多个 `.o` 打包成静态库 `.a`，也用 CMake 生成过共享库 `.so` 和可执行程序。

现在假设你收到的是已经编译好的文件，手里没有整个构建工程。你可能先遇到下面三个问题。

- **文件怎么突然变大了？** 只改了一个数组的初值，程序文件就多出一百万字节。能否找到增长发生在哪一步？
- **明明写了这个函数，为什么链接时找不到？** 编译器和链接器分别在文件里留下了哪些线索？
- **开发机能跑，换一台机器为什么就启动失败？** 怎么查程序需要哪些共享库、系统实际找了哪些目录？

本模块先认识 Linux 常用的 **ELF** （可执行与可链接格式），再用这些文件里的记录解释编译、链接、启动和运行时的现象。

## 学习路线

```mermaid
flowchart TD
    A["01 · 文件里有什么？启动时装入什么？"] --> B["02 · 跨文件调用怎样找到函数？"]
    B --> C["03 · 把代码编成可共享的库"]
    C --> D["04 · 程序启动时怎样找到库？"]
    D --> E["05 · 程序运行中怎样选择插件？"]
    E --> F["06 · 怎样从出错地址回到源码行？"]
    F --> G["模块 03 · 用 GDB 跟踪程序执行"]
    style A fill:#dcfce7,stroke:#16a34a,color:#14532d
    style B fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style D fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style E fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style F fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

## 实验列表

| 实验 | 要解决的问题 | 实验内容 | 状态 |
|---|---|---|---|
| [01-elf-anatomy](01-elf-anatomy/) | 为什么 16 KB 的程序能装下 1 MiB 数组？Linux 如何加载 ELF？ | 建立 ELF 三大表与固件类比认知，用 `file`/`size`/`readelf` 拆解 `.text`/`.rodata`/`.data`/`.bss`、Section vs Segment、伪加载器 `p_filesz`/`p_memsz`、文件偏移 vs 虚拟地址与 PIE | ✅ 已完成 |
| [02-symbols-and-relocation](02-symbols-and-relocation/) | 函数找不到、重复定义或 C 与 C++ 混编失败，如何定位？ | 拆解 `.symtab` 与 `.rela.text`，对照 `objdump -dr` 链接前后机器码，实战 `static`、强弱符号、`undefined reference`、`multiple definition` 与 `extern "C"` | ✅ 已完成 |
| [03-shared-lib-and-pic](03-shared-lib-and-pic/) | 如何用 Makefile 自己生成 `.so`？为什么有时会提示重新编译？ | 亲手编译 `.so`，同屏对比 `static` 直接相对寻址与全局符号 GOT 间接寻址，拆解符号抢占、用户态 `ld.so`、独立双 GOT 与 PLT 延迟绑定，用交互式 GDB 抓拍 `.got.plt` 变身并对比 Full RELRO（`-z relro -z now`） | ✅ 已完成 |
| [04-loader-rpath-and-soname](04-loader-rpath-and-soname/) | 编译链接成功，部署后却找不到库，应该查哪里？ | 拆解构建期 `-L` 与运行期 `ld.so` 分工、提前理清 `SONAME` 三层软链接免重编升级与 ABI 大版本共存，实测 5 级搜索顺序、`RPATH` vs `RUNPATH` 优先级与传递性、`$ORIGIN` 迁移、`LD_DEBUG=libs`、`patchelf` 并串联至 GOT / PLT | ✅ 已完成 |
| [05-dlopen-and-symbol-visibility](05-dlopen-and-symbol-visibility/) | 如何在程序运行后选择插件，只公开需要的接口？ | 实战 `dlopen`/`dlsym`/`dlerror`/`dlclose` 动态切换插件，理清 `static` vs `HIDDEN` vs `DEFAULT` 三层作用域，用 `-fvisibility=hidden` 白名单收紧 `.dynsym` 并实测消除库内 PLT / GOT 开销 | ✅ 已完成 |
| [06-debuginfo-strip-and-addr2line](06-debuginfo-strip-and-addr2line/) | 发布包移除了调试信息，如何从崩溃地址找回源码行？ | 分清 `.dynsym`/`.symtab`/`.debug_*`，实战 `objcopy`/`strip` 调试信息分离、`Build ID` 与 `.gnu_debuglink` 校验、PIE 地址换算、`addr2line`（含调用帧减 1）与 `objdump -dS` / GDB 还原源码行 | ✅ 已完成 |

## 从哪里开始

- 能分清编译和链接，可以直接进入 [实验 01](01-elf-anatomy/)。实验目录内提供 C 源码、Makefile 和分步说明。
- 如果对 `.o` 的来历还不熟悉，先回顾 [手工编译与 Make 原理](../01-build-systems/01-make-mental-model/)。
- 如果想复习静态库的打包和链接顺序，参考 [多模块工程与链接顺序](../01-build-systems/05-multi-dir-and-link-order/)。共享库的构建背景可回看 [外部依赖接入与库安装导出](../01-build-systems/09-cmake-deps-and-install/)。

- 完成全部 6 个实验后，建议通读 [模块 02 知识总览与核心概念词典](SUMMARY.md)，按顺序系统复盘 `ELF`、`PIE`、`GOT`、`PLT`、`SONAME`、`dlopen`、`Build ID` 等全部核心术语与 10 组易混概念对比。

历史实验保留在 [legacy-v1/elf](../../legacy-v1/elf/) 中，旧版编号与本模块的顺序不同。
