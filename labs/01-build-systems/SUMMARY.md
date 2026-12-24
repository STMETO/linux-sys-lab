# 模块 01 知识总览与核心概念词典 —— Makefile 与现代 CMake 全图谱

> **用途**：按 **实验 01 → 实验 10 的学习顺序** 与 **概念由浅入深的依赖顺序**，系统梳理本模块出现过的所有构建系统核心术语、变量、语法与工具，方便通读复盘与日常速查。
>
> **返回模块首页**：[01 - 构建系统（Makefile 与 CMake）](README.md)

---

## 全模块知识全景图

整个模块分为上下两篇：**上篇（01 ~ 05）** 讲透 Make 直接调度编译器的底层机理，**下篇（06 ~ 10）** 讲透现代 CMake 以 Target 为中心的跨平台与工程化抽象。

```mermaid
flowchart TD
    subgraph MK["上篇：Makefile 从原理到工程实战（01 ~ 05）"]
        M1["01 · 编译/链接拆分、规则三要素、mtime 增量与 .PHONY"] --> M2["02 · 四种赋值、自动变量、模式规则与 V=1"]
        M2 --> M3["03 · build/ 分离、| 仅顺序依赖、make -j 与 -MMD -MP"]
        M3 --> M4["04 · wildcard/$(@D)、四层标准变量、多模式与 CROSS_COMPILE"]
        M4 --> M5["05 · ar rcs 静态库、非递归 vs 递归、Kbuild 与链接顺序"]
    end

    subgraph CM["下篇：现代 CMake 工程实战（06 ~ 10）"]
        C6["06 · 元构建三阶段、-S/-B、CMakeCache、Ninja 与 compile_commands"] --> C7["07 · Target、add_library/ALIAS 与 PUBLIC/PRIVATE/INTERFACE"]
        C7 --> C8["08 · CMAKE_BUILD_TYPE、configure_file、生成器表达式与 CTest"]
        C8 --> C9["09 · IMPORTED、find_package(Module/Config/PkgConfig) 与安装导出"]
        C9 --> C10["10 · Sysroot、ARM64 Toolchain 隔离与 CMakePresets.json"]
    end

    M5 --> C6

    style M1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style M3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style M5 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style C6 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style C9 fill:#fef3c7,stroke:#d97706,color:#78350f
    style C10 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

## 一、编译拆分与 Make 底层模型（对应 [实验 01](01-make-mental-model/)）

### 1.1 编译与链接分离、增量编译（Incremental Build）
- **是什么**：先用 `gcc -c` 把每个 `.c` 单独编译成可重定位目标文件 `.o`，再用 `gcc` 调用链接器 `ld` 把所有 `.o` 拼成可执行程序。
- **为什么重要**：改动某一个 `.c` 文件时，只需重新编译对应的那个 `.o` 再重新链接，其余未改动的 `.o` 直接复用，这就是 **增量编译**。
- **四角色分工**：`Makefile` 描述依赖规则 → `make` 解析规则与时间戳并调度 → `Shell` 执行命令 → `gcc` / `ld` 实际完成编译与链接。

### 1.2 规则三要素（Target / Prerequisites / Recipe）
- **基本语法**：
  ```makefile
  目标(Target): 依赖1(Prerequisite) 依赖2 ...
  	执行命令(Recipe)
  ```
- **硬规则**：命令行前面 **必须使用 Tab 缩进**，用空格会触发经典报错 `missing separator`。

### 1.3 `mtime`（最后修改时间）与默认目标
- **判断逻辑**：如果目标文件不存在，或任意普通依赖文件的 `mtime` 比目标文件更新，`make` 就重新执行命令；否则跳过（`make` 不会逐行比对源码内容，`touch` 文件即可触发重编）。
- **默认目标**：直接敲 `make` 不带参数时，默认构建 Makefile 中出现的 **第一条目标**（工程习惯将其命名为 `all`）。

### 1.4 `make` 两阶段执行模型
- **阶段 1（读取解析）**：通读整个 Makefile，展开立即变量，构建完整的目标-依赖有向图。
- **阶段 2（调度执行）**：从最终目标倒推检查依赖关系与 `mtime`，按拓扑顺序逐条执行需要更新的命令。

### 1.5 `.PHONY`（伪目标）
- **是什么**：声明诸如 `all`、`clean`、`test` 这类“动作名”不是真实磁盘文件。
- **解决什么坑**：如果工程目录里恰好存在一个名叫 `clean` 的文件，不加 `.PHONY: clean` 时执行 `make clean` 会被 `make` 误判为“目标已最新”而拒绝清理。

---

## 二、变量、自动变量、模式规则与输出控制（对应 [实验 02](02-vars-and-pattern-rules/)）

### 2.1 四种赋值符与展开时机
- **`:=`（立即展开，推荐默认）**：定义时就立刻求值，类似 C 语言普通赋值，行为可预测且开销低。
- **`=`（递归延迟展开）**：定义时不求值，每次被引用时才重新展开（可引用后面才定义的变量，但滥用易引发性能问题或循环引用）。
- **`?=`（条件默认赋值）**：仅当该变量此前未定义（含环境变量/命令行未传值）时才赋值，常用于 `CC ?= gcc`。
- **`+=`（追加赋值）**：在原值末尾追加空格和新内容，适合按条件拼接编译选项。

### 2.2 常用编译参数
- **`-g`**：生成 DWARF 调试信息（不影响 CPU 运行速度）。
- **`-O0` / `-O2`**：关闭优化（调试友好） / 开启生产级优化。
- **`-Wall -Wextra`**：打开常用与扩展警告，尽早拦截低级 Bug。
- **`-I<dir>`**：添加头文件搜索目录。

### 2.3 自动变量（Automatic Variables）
在规则的命令行（Recipe）中由 `make` 自动替换，消除重复手写文件名：
- **`$@`**：当前规则的目标名（Target）。
- **`$<`**：第一个普通依赖文件名（常用于单文件编译 `-c $< -o $@`）。
- **`$^`**：所有普通依赖文件名列表（自动去重，常用于链接多个 `.o`）。
- **`$*`**：模式规则中 `%` 所匹配到的词干（Stem）。

### 2.4 模式规则（Pattern Rule）
- **写法**：如 `%.o: %.c`，用通配符 `%` 匹配任意相同词干，把几十条一模一样的 `.c → .o` 规则浓缩成一条。

### 2.5 静默输出（`@` 前缀与 `V=1`）
- **`@`**：加在命令行首，只输出执行结果而不回显整条冗长的 `gcc` 命令。
- **`Q` 与 `V=1`**：工程惯例 `V ?= 0`，`Q := @`（默认清爽打印 `CC build/main.o`），排查编译选项时只需执行 `make V=1` 即可回显完整命令行。

---

## 三、目录分离、并行安全与自动头文件依赖（对应 [实验 03](03-out-of-tree-and-auto-deps/)）

### 3.1 构建目录分离（Out-of-Tree `build/`）与路径变换
- **为什么**：把 `.o`、`.d` 和可执行产物统统放进 `build/`，保持 `src/` 与 `include/` 源码树干净，`clean` 只需 `rm -rf build`。
- **`$(patsubst 模式,替换,列表)`**：按模式批量替换文件名（如 `$(patsubst src/%.c,build/%.o,$(SRCS))`）。
- **后缀替换简写**：`$(OBJS:.o=.d)` 等价于 `$(patsubst %.o,%.d,$(OBJS))`。

### 3.2 Order-Only 仅顺序依赖（`|`）
- **写法**：`$(BUILD)/%.o: src/%.c | $(BUILD)`。
- **解决什么问题**：竖线 `|` 右侧的依赖 **只保证先存在（先创建目录），不参与 `mtime` 比较**。如果写成普通依赖，每生成一个 `.o` 都会刷新 `build/` 目录自身的修改时间，导致下一次 `make` 误判所有 `.o` 全部过期而全量重编。

### 3.3 并行编译（`make -j`）
- **是什么**：`make -j$(nproc)` 同时调度多个无相互依赖的编译任务充分利用多核 CPU；前提是所有目录创建和中间依赖都必须声明完整（如配合 `| $(BUILD)`），否则并发时会出现竞态报错。

### 3.4 自动头文件依赖（`-MMD -MP` + `-include`）
- **痛点**：只写 `%.o: %.c` 时，修改了 `.h` 里的结构体字段布局，`make` 不会自动重编引用该头文件的 `.c`，导致多个 `.o` 按新旧两套内存布局混链引发隐蔽崩溃（ABI 错位）。
- **三件套解法**：
  - **`-MMD`**：编译 `.c` 时顺便生成 `.d` 依赖规则文件（记录该 `.o` 实际 `#include` 的所有用户头文件，自动跳过系统头文件）。
  - **`-MP`**：为每个头文件补一条空依赖规则，防止删掉或重命名某个 `.h` 后 `make` 报 `No rule to make target`。
  - **`-include $(DEPS)`**：把所有 `.d` 纳入 Makefile；开头的 `-` 表示首次编译 `.d` 尚不存在时忽略警告继续构建。

---

## 四、内置函数、标准分层变量、多模式与交叉编译（对应 [实验 04](04-engineering-and-cross-build/)）

### 4.1 工程高频内置函数
- **`$(wildcard src/*.c)`**：按通配符自动扫描磁盘上的源文件列表。
- **`$(filter-out 排除模式,列表)`**：从列表中剔除特定文件（如排除测试文件）。
- **`$(@D)`**：自动提取当前目标 `$@` 所在的父目录路径，支持多级子目录 `mkdir -p $(@D)`。
- **`$(if 条件,真值,假值)` / `$(error 提示)`**：条件分支与非法参数拦截（如 `BUILD` 传错值直接报错终止）。

### 4.2 GNU 四层标准构建变量
严格按编译流水线职责分层，避免把所有标志全塞进一个 `CFLAGS`：

| 标准变量 | 职责 | 常见内容 |
|---|---|---|
| **`CPPFLAGS`** | 预处理器选项（C/C++ 通用） | `-Iinclude`、`-DDEBUG=1` |
| **`CFLAGS`** | C 编译器选项 | `-Wall -Wextra -g -O0 -std=c11` |
| **`LDFLAGS`** | 链接器路径与控制选项 | `-Lbuild/lib`、`-Wl,-rpath,...` |
| **`LDLIBS`** | 要链接的库名（**必须放命令末尾**） | `-lm`、`-lpthread`、`-lcodec` |

### 4.3 多构建模式隔离（`BUILD=debug|release|asan`）
- **原则**：把不同模式和架构的产物隔离到独立目录（如 `build/x86_64-debug/`、`build/x86_64-asan/`、`build/arm64-release/`），防止切模式时混链残留的旧 `.o`（例如普通 `.o` 和 `-fsanitize=address` 混链）。

### 4.4 交叉编译前缀（`CROSS_COMPILE`）
- **惯例**：Linux 内核与嵌入式工程通用规范——定义 `CC := $(CROSS_COMPILE)gcc`、`AR := $(CROSS_COMPILE)ar`；默认空值编本机程序，传入 `make CROSS_COMPILE=aarch64-linux-gnu-` 一键切换 ARM64 交叉工具链。

---

## 五、静态库、多模块架构、Kbuild 与链接顺序（对应 [实验 05](05-multi-dir-and-link-order/)）

### 5.1 静态库打包（`ar rcs`）
- **命令**：`ar rcs libcore.a log.o checksum.o`（`r` 替换/插入、`c` 不存在则创建、`s` 写入符号索引表供链接器快速查找）。
- **对比动态库**：静态库只是多个 `.o` 的归档；动态库则通过 `-fPIC -c` + `gcc -shared -o libcore.so` 链接生成（底层机制见 [模块 02](../02-elf-and-linking/)）。

### 5.2 多模块组织：非递归 Make vs 递归 Make
- **非递归 Make（`include module.mk`，推荐）**：顶层 Makefile `include` 各子目录片段，整套工程共享 **一张完整全局依赖图**，跨模块改头文件与并行构建 `make -j` 最可靠。
- **递归 Make（`$(MAKE) -C subdir`）**：顶层逐个进入子目录拉起子 `make` 进程，模块间独立性强，但顶层看不见子目录内部细节，容易出现跨目录增量失效或并行顺序竞态。

### 5.3 Linux 内核 `Kbuild`
- **是什么**：Linux 内核基于 GNU Make 设计的声明式构建框架。写驱动或子系统时只需在子目录声明 `obj-y += foo.o`（静态编进内核镜像 `vmlinux`）或 `obj-m += bar.o`（编译为独立可加载内核模块 `.ko`），由顶层 Kbuild 统一接管编译规则。

### 5.4 `ld` 单趟扫描与静态库链接顺序
- **规则**：传统 GNU `ld` 对命令行的静态库从左到右 **单趟扫描（Single-Pass）**，遇到 `.a` 时只提取能满足“目前为止尚未解决的未定义符号”的 `.o`。
- **铁律**：**调用方必须写在左，被依赖的静态库必须写在右**（如 `main.o libcodec.a libcore.a`）。若两个静态库存在历史遗留的循环依赖，可用 **`-Wl,--start-group libA.a libB.a -Wl,--end-group`** 让链接器反复扫描直到无新增解析。

---

## 六、元构建模型与第一个 CMake 工程（对应 [实验 06](06-cmake-mental-model/)）

### 6.1 元构建系统（Meta-Build System）与三阶段模型
- **核心定位**：CMake **不直接编译代码**，而是根据 `CMakeLists.txt` 生成底层构建系统脚本（如 `Makefile` 或 `build.ninja`）。
- **三阶段流程**：
  1. **Configure（配置）**：读取 `CMakeLists.txt`、探测编译器与第三方依赖、写入 `CMakeCache.txt`。
  2. **Generate（生成）**：输出实际的底层构建文件（`Makefile` / `build.ninja`）与 `compile_commands.json`。
  3. **Build（编译）**：执行 `cmake --build build` 统一调度底层工具完成编译链接。

### 6.2 源码外构建（`-S` / `-B`）与 `CMakeCache.txt`
- **`cmake -S . -B build`**：`-S` 指定源码目录，`-B` 指定独立构建目录，严禁在源码根目录直接跑 `cmake .` 污染仓库。
- **`CMakeCache.txt`**：位于构建目录中的持久缓存文件，保存第一次 Configure 时确定的编译器、选项和查找到的库路径。切换编译器、更换 Toolchain 或修改 `-D` 缓存变量异常时，最干净的做法是删掉旧 `build/` 重新配置。

### 6.3 `Generator`（生成器，`-G Ninja`）与 `compile_commands.json`
- **`-G Ninja`**：相比默认的 `Unix Makefiles`，Ninja 语法极简、依赖扫描极快、默认全核并行，是大型 C/C++ 项目首选底层生成器。
- **`CMAKE_EXPORT_COMPILE_COMMANDS=ON`**：导出标准 JSON 编译数据库 `compile_commands.json`（记录每个 `.c`/`.cpp` 的精确编译命令与 `-I`/`-D`），是 **VS Code + `clangd`** 实现精准代码跳转与补全的基石。

### 6.4 工程起步三剑客
- **`cmake_minimum_required(VERSION ...)`**：声明最低 CMake 版本，同时锁定现代 CMake 策略行为。
- **`project(name VERSION x.y.z LANGUAGES C)`**：定义工程名、版本号与启用语言（避免无关的 C++ 编译器探测）。
- **`add_executable(target src...)`**：声明一个可执行程序目标。

---

## 七、Target 思维与依赖可见性传播（对应 [实验 07](07-cmake-targets-and-visibility/)）

### 7.1 Target（目标）思维与 `add_subdirectory()`
- **现代 CMake 核心原则**：摒弃旧式全局污染命令（如 `include_directories()`），一切属性（头文件路径、宏定义、编译选项、链接依赖）全部绑定在具体的 **Target** 上，通过 `target_*()` 系列命令精确管理。
- **`add_subdirectory(dir)`**：按模块边界引入子目录中的 `CMakeLists.txt`，每个模块自管源码与公开头文件。

### 7.2 `add_library()` 四种核心目标类型
- **`STATIC`**：生成静态库（`libxxx.a`）。
- **`SHARED`**：生成动态库（`libxxx.so`）。
- **`INTERFACE`**：纯接口库，**不编译生成任何 `.a`/`.so` 文件**，专门用来封装公共编译选项（如警告开关、`-std=c11`）或纯头文件库（Header-only）。
- **`ALIAS`（命名空间别名）**：如 `add_library(syslab::core ALIAS syslab_core)`，带 `::` 的只读别名有两大作用：① **拼写防呆**（拼错时配置阶段立刻报错，不会误翻译成 `-lxxx` 拖到链接阶段）；② **统一仓库内外写法**（子目录源码引用与 `find_package` 安装引用写法完全一致）。

### 7.3 依赖可见性传播三关键字：`PRIVATE` / `INTERFACE` / `PUBLIC`
用于 `target_include_directories`、`target_compile_definitions`、`target_compile_options`、`target_link_libraries`：
- **`PRIVATE`（私有）**：只给自己编译/链接使用，**不传播**给链接自己的下游 Target（如内部实现头文件 `src/`）。
- **`INTERFACE`（仅接口）**：自己编译不用，**只传播**给链接自己的下游 Target（如纯 `INTERFACE` 选项库）。
- **`PUBLIC`（公开 = `PRIVATE` + `INTERFACE`）**：既给自己用，也自动传播给所有链接自己的下游 Target（如公开 API 头文件 `include/`）。

---

## 八、配置生成、生成器表达式与 `CTest`（对应 [实验 08](08-cmake-config-genex-ctest/)）

### 8.1 `CMAKE_BUILD_TYPE` 与 `option()`
- **`CMAKE_BUILD_TYPE`**：单配置生成器（Make/Ninja）下控制构建类型，常见值：`Debug`（`-g`）、`Release`（`-O3 -DNDEBUG`）、`RelWithDebInfo`（`-O2 -g -DNDEBUG`）。
- **`option(VAR "说明" ON/OFF)`**：向命令行暴露布尔开关（如 `-DSYSLAB_ENABLE_LOG=OFF`），自动存入 `CMakeCache.txt`。

### 8.2 `configure_file()` 与模板头文件（`.h.in`）
- **解决的问题**：CMake 变量与 C 语言的 `#define` 宏属于两套互不相通的体系；`configure_file()` 把 CMake 变量按模板自动填充生成配置头文件（如 `build/generated/syslab_config.h`），输出到构建目录绝不污染源码树。
- **关键语法**：
  - **`@VAR@` + `@ONLY`**：只替换 `@VAR@` 占位符，避免误替换 C 代码或脚本里的 `${...}`。
  - **`#cmakedefine01 VAR`**：根据 CMake 布尔变量自动生成 `#define VAR 1` 或 `#define VAR 0`（注意不要把字面 `#cmakedefine` 写进 `.h.in` 的 C 注释中，否则也会被展开）。

### 8.3 生成器表达式（Generator Expressions，`$<...>`）
- **是什么**：形如 `$<CONFIG:Debug>`、`$<$<BOOL:${SYSLAB_ENABLE_ASAN}>:-fsanitize=address>` 的条件表达式。
- **为什么需要**：普通 `if()` 在 Configure 阶段就求值定死；生成器表达式推迟到 **Generate 阶段** 按目标与配置精确求值，尤其在多配置生成器与 `install(EXPORT)` 场景不可替代。

### 8.4 `CTest` 自动化测试框架
- **三步闭环**：顶层调用 `enable_testing()` → 用 `add_test(NAME ... COMMAND ...)` 注册测试用例 → 构建后执行 `ctest --test-dir build --output-on-failure` 一键批量运行回归测试并在失败时自动打印详细日志。

---

## 九、外部依赖接入与库安装导出（对应 [实验 09](09-cmake-deps-and-install/)）

### 9.1 `IMPORTED`（导入目标）
- **是什么**：通过 `add_library(Foo::Bar UNKNOWN IMPORTED)` 创建的“第三方库名片”——**不编译源码**，只封装磁盘上已安装库的 `.so`/`.a` 路径、头文件目录和传递依赖（如 `ZLIB::ZLIB`）。下游只需 `target_link_libraries(app PRIVATE ZLIB::ZLIB)` 即可自动带齐头文件与库路径。

### 9.2 `find_package()` 两种模式与 `PkgConfig`
- **Module 模式**：查找 `Find<Pkg>.cmake` 脚本（如 CMake 自带的 `FindZLIB.cmake`，或在 `CMAKE_MODULE_PATH` 中自写脚本），多用于本身未提供 CMake 配置文件的经典老库。
- **Config 模式**：查找库作者随开发包一起安装的 `<Pkg>Config.cmake`（如 `SysLabConfig.cmake`），现代 CMake 库均推荐提供 Config 包。
- **`PkgConfig`**：借助 `find_package(PkgConfig)` + `pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)` 读取 Linux 生态常见的 `.pc` 文件，并自动包装成 `PkgConfig::ZLIB` 导入目标。
- **两条易混搜索路径**：
  - **`CMAKE_MODULE_PATH`**：供 Module 模式寻找自定义 `FindXXX.cmake`。
  - **`CMAKE_PREFIX_PATH`**：供 Config 模式（及查找头文件/库）指定第三方包的安装根目录（如 `/opt/syslab`）。

### 9.3 三个目录与 `$<BUILD_INTERFACE>` / `$<INSTALL_INTERFACE>`
- **三目录区分**：源码目录（仓库代码） → 构建目录（`build/` 中间产物） → 安装前缀目录（`cmake --install build --prefix /opt/syslab` 产出的标准 `include/` + `lib/` + `bin/` 发布包）。
- **路径分流**：同一份头文件在仓库内位于 `${CMAKE_CURRENT_SOURCE_DIR}/include`，安装后位于 `<prefix>/include`。用 `$<BUILD_INTERFACE:...>` 与 `$<INSTALL_INTERFACE:include>` 分别声明，避免把开发机绝对路径硬编码进导出文件。

### 9.4 标准安装与导出四步（`install` / `EXPORT` / `Config`）
- **`EXPORT_NAME` + `NAMESPACE`**：在 `install(EXPORT SysLabTargets NAMESPACE syslab:: ...)` 中，配合 `set_target_properties(syslab_core PROPERTIES EXPORT_NAME core)`，确保外部导入名与仓库内别名同为 `syslab::core`。
- **`SysLabConfig.cmake` 与 `find_dependency()`**：总入口脚本使用 `find_dependency(ZLIB)` 替下游自动查找本库的传递依赖，再 `include(SysLabTargets.cmake)` 加载导入目标。
- **`write_basic_package_version_file()`**：生成 `SysLabConfigVersion.cmake`（如 `SameMajorVersion`），让下游 `find_package(SysLab 1.3 REQUIRED)` 具备自动版本兼容性校验。

---

## 十、交叉编译 Toolchain 与 `CMakePresets.json`（对应 [实验 10](10-cmake-toolchain-and-presets/)）

### 10.1 交叉编译与 `Sysroot`
- **交叉编译**：在宿主机（如 x86-64 开发容器）上编译运行于目标平台（如 ARM64 开发板 / QEMU 靶机）的程序。
- **`Sysroot`**：宿主机上存放目标架构头文件与库文件的隔离根目录，防止链接时误把宿主机的 x86-64 库（如 `/usr/lib/x86_64-linux-gnu/libz.so`）混进 ARM64 程序。

### 10.2 `Toolchain` 文件（`-DCMAKE_TOOLCHAIN_FILE=...`）
- **为什么必须命令行传入而不能写在 `CMakeLists.txt` 中**：CMake 在解析 `project()` 时就会立即探测并锁死编译器与目标架构；`-DCMAKE_TOOLCHAIN_FILE` 确保这些设定在 `project()` **之前** 生效。
- **核心四项隔离策略**：
  - `CMAKE_SYSTEM_NAME`（`Linux`）、`CMAKE_SYSTEM_PROCESSOR`（`aarch64`）、`CMAKE_C_COMPILER`（`aarch64-linux-gnu-gcc`）、`CMAKE_FIND_ROOT_PATH`（目标 Sysroot 路径）。
  - `CMAKE_FIND_ROOT_PATH_MODE_PROGRAM = NEVER`（宿主机跑构建工具如 `protoc`/`pkg-config`）。
  - `CMAKE_FIND_ROOT_PATH_MODE_LIBRARY` / `INCLUDE` / `PACKAGE = ONLY`（库、头文件、包 **严禁** 越界去宿主机系统目录查找）。

### 10.3 `CMakePresets.json`
- **是什么**：CMake 官方标准 JSON 配置文件，将冗长的 `-G Ninja -DCMAKE_TOOLCHAIN_FILE=... -DCMAKE_BUILD_TYPE=...` 固化为版本受控的一键预设，且原生被 VS Code / CLion / CI 识别。
- **三大区块与复用技巧**：`configurePresets`（配置）、`buildPresets`（构建）、`testPresets`（测试）；用 **`hidden: true`** 定义公共基类预设，再用 **`inherits`** 继承派生出 `debug`、`release`、`asan`、`arm64-debug`，彻底消除重复配置。

---

## 十一、10 组最易混淆概念速查对比表

| 容易混淆的一组概念 | 一句话核心区别 |
|---|---|
| **`:=` vs `=` vs `?=`** | `:=` 定义时立即展开（默认推荐）；`=` 引用时延迟展开；`?=` 未定义时才给默认值 |
| **普通依赖 vs Order-Only 依赖（`\|`）** | 普通依赖比目标新就重编；`\|` 右侧只保证先创建存在，不因目录 `mtime` 变动误触发重编 |
| **`CPPFLAGS` / `CFLAGS` / `LDFLAGS` / `LDLIBS`** | 预处理 `-I/-D` / 编译 `-Wall -g` / 链接路径 `-L` / 链接库 `-l`（放末尾） |
| **非递归 Make vs 递归 Make** | 非递归 `include` 共享一张全局依赖图（增量与并行更可靠）；递归 `$(MAKE) -C` 各子目录独立拉进程 |
| **`PRIVATE` vs `INTERFACE` vs `PUBLIC`** | 只给自己用 / 只传给下游用 / 自己和下游都用 |
| **普通 Target / `INTERFACE` / `ALIAS` / `IMPORTED`** | 编自己源码 / 纯选项或头文件接口 / 只读防呆别名 / 封装外部已安装库 |
| **`configure_file()` vs `target_compile_definitions()`** | 前者生成持久化配置头文件（适合版本号与大量开关，增量影响可控）；后者直接加 `-D` 命令行宏 |
| **`find_package` Module 模式 vs Config 模式** | Module 查 `FindXXX.cmake`（适配老库）；Config 查库自带的 `XXXConfig.cmake`（现代标准） |
| **`CMAKE_MODULE_PATH` vs `CMAKE_PREFIX_PATH`** | 前者找自定义 `FindXXX.cmake` 脚本；后者指明已安装第三方包的根目录前缀 |
| **Makefile vs 现代 CMake 选型** | 小型纯 Linux C 工程、内核模块（Kbuild）、极简嵌入式脚本选 Makefile；中大型多库、跨平台、IDE/第三方依赖生态选 CMake |

---

## 十二、全模块高频命令速查表

| 你想做的事 | 常用命令 |
|---|---|
| 并行编译并回显完整编译命令（Make） | `make -j$(nproc) V=1` |
| 切换构建模式或交叉编译（Make） | `make BUILD=asan` / `make CROSS_COMPILE=aarch64-linux-gnu-` |
| 配置并导出 `compile_commands.json`（CMake） | `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON` |
| 统一驱动编译并查看详细命令（CMake） | `cmake --build build -v` |
| 运行 CTest 并在失败时打印详情 | `ctest --test-dir build --output-on-failure` |
| 安装开发包到指定前缀目录 | `cmake --install build --prefix /tmp/syslab_pkg` |
| 列出并一键执行 `CMakePresets.json` 预设 | `cmake --list-presets` → `cmake --preset debug && cmake --build --preset debug && ctest --preset debug` |

---

返回模块首页：[01 - 构建系统（Makefile 与 CMake）](README.md)
