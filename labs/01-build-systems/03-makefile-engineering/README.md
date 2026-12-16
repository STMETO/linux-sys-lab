# 实验 03：工程化 Makefile —— 内置函数、多模式与交叉编译

> 🎯 **目标**：掌握 `wildcard` / `patsubst` / `filter-out` 等常用内置函数，构建一份同时支持 Debug / Release / ASan 隔离输出、静态库打包以及 `CROSS_COMPILE=` 交叉编译的工程化 Makefile。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 20 分钟
>
> 📖 **前置要求**：[实验 02](../02-makefile-deps-layout/)

---

## 1. 先跑起来：一套 Makefile 编出四种产物

本实验把工具代码和主程序分离开：
- [include/lab_utils.h](include/lab_utils.h)：声明字符串转大写 `str_to_upper()` 与 32 位 FNV-1a 校验和 `fnv1a_checksum()`；
- [src/strutil.c](src/strutil.c)、[src/checksum.c](src/checksum.c)：先归档成静态库 `libutils.a`；
- [src/main.c](src/main.c)：链接 `libutils.a`，并打印当前架构（`x86_64` / `aarch64`）与构建模式（`debug` / `release`）。

在 **开发容器（Host）** 中依次编译 Debug、Release、ASan 和 ARM64 交叉编译版本：

```bash
cd labs/01-build-systems/03-makefile-engineering

# 1. 默认：本机 Debug 构建
make
./build/host-debug/app

# 2. Release 构建（-O2 -DNDEBUG）
make BUILD=release
./build/host-release/app

# 3. ASan + UBSan 内存检测构建
make BUILD=asan
./build/host-asan/app

# 4. ARM64 交叉编译（与 Linux 内核 / U-Boot 习惯一致）
make CROSS_COMPILE=aarch64-linux-gnu-
file build/aarch64-linux-gnu-debug/app build/aarch64-linux-gnu-debug/libutils.a
```

实际输出（关键部分）：

```text
CC  build/host-debug/main.o
CC  build/host-debug/checksum.o
CC  build/host-debug/strutil.o
AR  build/host-debug/libutils.a
LD  build/host-debug/app
Arch     : x86_64
Mode     : debug/asan
Upper    : LINUX-SYS-LAB-V2 (changed 12 chars)
Checksum : 0xa6bc3572
```

Release 模式运行结果：

```text
Arch     : x86_64
Mode     : release (NDEBUG)
Upper    : LINUX-SYS-LAB-V2 (changed 12 chars)
Checksum : 0xa6bc3572
```

ARM64 交叉编译产物检查：

```text
build/aarch64-linux-gnu-debug/app:        ELF 64-bit LSB pie executable, ARM aarch64, ...
build/aarch64-linux-gnu-debug/libutils.a: current ar archive
```

查看 `build/` 目录结构：

```bash
ls -la build/
```

```text
aarch64-linux-gnu-debug
host-asan
host-debug
host-release
```

四套构建产物完全隔离在独立子目录下，切换模式或架构时 **永远不会混用旧 `.o` 文件**，也不需要每次都 `make clean`。

---

## 2. 拆解 [Makefile](Makefile) 中的 4 个工程技巧

### ① 用内置函数自动拆分库源码与入口源码

```makefile
ALL_SRCS := $(wildcard src/*.c)
LIB_SRCS := $(filter-out src/main.c,$(ALL_SRCS))
APP_SRCS := src/main.c

LIB_OBJS := $(patsubst src/%.c,$(OUT_DIR)/%.o,$(LIB_SRCS))
APP_OBJS := $(patsubst src/%.c,$(OUT_DIR)/%.o,$(APP_SRCS))
```

| 函数 | 含义 | 本例结果 |
|---|---|---|
| `$(wildcard src/*.c)` | 扫描匹配的文件列表 | `src/main.c src/strutil.c src/checksum.c` |
| `$(filter-out src/main.c,...)` | 从列表中剔除指定项 | `src/strutil.c src/checksum.c` |
| `$(patsubst 原模式,目标模式,列表)` | 批量替换路径和后缀 | `build/host-debug/strutil.o ...` |

以后往 `src/` 里新增工具模块（如 `src/crc32.c`），不需要改 Makefile 就会自动编进 `libutils.a`。

### ② 条件分支与防呆校验（`ifeq` + `$(error ...)`）

```makefile
ifeq ($(BUILD),debug)
  MODE_CFLAGS := -g -O0
else ifeq ($(BUILD),release)
  MODE_CFLAGS := -O2 -DNDEBUG
else ifeq ($(BUILD),asan)
  MODE_CFLAGS := -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS     += -fsanitize=address,undefined
else
  $(error Unsupported BUILD=$(BUILD). Use: debug, release, or asan)
endif
```

- **ASan 坑点**：`-fsanitize=address` 不仅要传给编译阶段的 `CFLAGS`，也必须传给链接阶段的 `LDFLAGS`，否则链接时会报大量 `undefined reference to __asan_...`。
- **防呆**：如果有人手抖敲成 `make BUILD=relese`，`$(error ...)` 会立刻终止构建并给出提示，避免悄悄编出未定义配置。

### ③ `CROSS_COMPILE` 交叉编译前缀惯例

```makefile
CROSS_COMPILE ?=
CC            := $(CROSS_COMPILE)gcc
AR            := $(CROSS_COMPILE)ar
ARCH_TAG      := $(if $(CROSS_COMPILE),$(patsubst %-,%,$(CROSS_COMPILE)),host)
OUT_DIR       := build/$(ARCH_TAG)-$(BUILD)
```

- 未传 `CROSS_COMPILE` 时：`CC` 展开为 `gcc`，`AR` 展开为 `ar`，`ARCH_TAG` 为 `host`；
- 传入 `CROSS_COMPILE=aarch64-linux-gnu-` 时：`CC` 自动变成 `aarch64-linux-gnu-gcc`，`AR` 自动变成 `aarch64-linux-gnu-ar`，`patsubst %-,%,...` 去掉末尾连字符得到 `aarch64-linux-gnu` 目录标签。
- 这与 Linux 内核、U-Boot、BusyBox 等开源底层项目的交叉编译接口完全一致。

### ④ 静态库归档 `ar rcs`

```makefile
$(STATIC_LIB): $(LIB_OBJS) | $(OUT_DIR)
	@echo "AR  $@"
	$(Q)$(AR) rcs $@ $(LIB_OBJS)
```

`ar` 的三个参数含义：
- `r`（replace）：把 `.o` 插入或替换进归档文件；
- `c`（create）：归档文件不存在时静默创建；
- `s`（symbol index）：写入符号索引表（等价于单独执行 `ranlib`），加快链接器查找速度。

---

## 3. 📝 本节命令与语法小结

| 语法 / 命令 | 作用 |
|---|---|
| `$(wildcard ...)` / `$(patsubst ...)` / `$(filter-out ...)` | 文件通配扫描 / 模式替换 / 过滤剔除 |
| `$(if 条件,真值,假值)` | Make 内置三元条件表达式 |
| `$(error 提示文本)` | 立刻中止 Make 并输出自定义错误信息 |
| `ar rcs libxxx.a a.o b.o` | 将多个 `.o` 打包为带符号索引的静态库 `.a` |
| `make BUILD=release` / `make BUILD=asan` | 按模式隔离构建到独立输出目录 |
| `make CROSS_COMPILE=aarch64-linux-gnu-` | 切换交叉编译工具链并自动隔离输出目录 |
| `make help` | 查看项目支持的构建选项与目标 |

---

## 4. 🧪 动手试试看

1. 故意输错构建模式 `make BUILD=foo`，观察 `$(error ...)` 如何及时拦住错误。
2. 对比 `ls -lh build/host-debug/app build/host-release/app build/host-asan/app` 的体积差异，思考为什么 `host-release` 最小而 `host-asan` 显著变大。
3. 试试组合参数：`make CROSS_COMPILE=aarch64-linux-gnu- BUILD=release V=1`，核对展开后的实际编译命令是否同时带上了 `aarch64-linux-gnu-gcc` 和 `-O2 -DNDEBUG`。
4. 在 `src/main.c` 中把 `assert(msg[0] != '\0');` 临时改成 `assert(msg[0] == '\0');`，分别运行 `build/host-debug/app` 和 `build/host-release/app`，观察 `-DNDEBUG` 对 `assert` 的影响（测完用 `git checkout -- src/main.c` 还原）。

---

## 5. 🚧 常见错误

| 现象 | 原因 | 解决方法 |
|---|---|---|
| `undefined reference to __asan_init` | 只在 `CFLAGS` 里加了 `-fsanitize=address`，链接命令忘了加 | 确保 `LDFLAGS` 同样包含 `-fsanitize=address` |
| `make: aarch64-linux-gnu-gcc: No such file or directory` | 宿主机未安装 ARM64 交叉工具链，或前缀末尾少了连字符 `-` | 核对写成 `CROSS_COMPILE=aarch64-linux-gnu-`（末尾带 `-`） |
| 切到 `BUILD=release` 后提示找不到旧产物 | 不同模式输出在 `build/host-release/` 而非 `build/host-debug/` | 按 `build/<arch>-<mode>/app` 路径执行 |

---

## 下一步

至此你已经能用单份工程化 Makefile 驾驭单模块 C 项目。真实大型工程往往包含多个库目录和应用程序目录——下一节进入 [实验 04：多模块工程与静态库链接顺序排障](../04-makefile-multi-dir/)，对比递归与非递归 Make 架构，并亲手复现静态库链接顺序导致的经典错误。
