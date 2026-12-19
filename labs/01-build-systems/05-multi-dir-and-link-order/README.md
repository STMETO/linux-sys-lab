# 实验 05：静态库、多模块工程与链接顺序排障

> 🎯 **目标**：掌握用 `ar rcs` 打包与检视静态库（`.a`），对比多目录工程的两种主流组织架构——**非递归 Make（`include module.mk`）** 与 **递归 Make（`$(MAKE) -C` + `export`）**，建立它们与 Linux 内核 **Kbuild** 的映射关系，并彻底吃透 GNU 链接器对静态库按 `.o` 粒度单趟扫描的规则与排障方法。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 30 分钟
>
> 📖 **前置要求**：[实验 04：内置函数、多级目录、多模式隔离与交叉编译](../04-engineering-and-cross-build/)

---

## 一、从实验 04 的天花板出发：多模块工程长什么样？

实验 04 已经把单个独立程序的 Makefile 打磨得很完整。但当一个项目拆分成“基础库 + 业务库 + 主程序”多个独立模块时，继续把所有源文件和编译规则都揉进顶层一份 Makefile 会带来三个问题：

1. 公共代码没法打包成独立的二进制静态库（`.a`）交给其他程序复用；
2. 多个团队同时修改同一份巨型 Makefile 冲突不断，职责边界模糊；
3. 一旦出现“主程序依赖业务库、业务库又依赖基础库”的多层依赖，就会碰到经典的静态库链接顺序报错。

本实验构造了一个典型的三模块工程，同时提供 **非递归 Make**（`Makefile`）和 **递归 Make**（`Makefile.recursive`）两套等价实现供对比：

```text
05-multi-dir-and-link-order/
├── Makefile                 # 方案一：非递归 Make（顶层 include 各模块 module.mk）
├── Makefile.recursive       # 方案二：递归 Make（顶层用 export + $(MAKE) -C 逐层调用）
├── libs/
│   ├── core/                # 底层基础库 -> 编译打包为 libcore.a
│   │   ├── core.h           # 声明 core_log() 与 core_checksum()
│   │   ├── log.c            # 编译为 log.o（被 app 与 codec 共同调用）
│   │   ├── checksum.c       # 编译为 checksum.o（仅被 codec 调用，app 不直接调用）
│   │   ├── module.mk        # 供非递归 Make include 的规则片段
│   │   └── Makefile         # 供递归 Make 独立执行的子 Makefile
│   └── codec/               # 上层编解码库（依赖 core）-> 编译打包为 libcodec.a
│       ├── codec.h          # 声明 codec_encode()
│       ├── codec.c          # 内部调用 core_checksum() 与 core_log()
│       ├── module.mk
│       └── Makefile
└── app/                     # 主应用程序 -> 链接生成 demo_app
    ├── main.c               # 调用 core_log() 与 codec_encode()
    ├── module.mk
    └── Makefile
```

模块间的真实调用与依赖方向如下：

```mermaid
flowchart TD
    APP["app/main.o"] -->|"调用 codec_encode()"| CODEC["libcodec.a (codec.o)"]
    APP -->|"调用 core_log()"| LOG["libcore.a 内的 log.o"]
    CODEC -->|"调用 core_checksum()"| CHK["libcore.a 内的 checksum.o"]
    CODEC -->|"调用 core_log()"| LOG

    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
    style CODEC fill:#fef3c7,stroke:#d97706,color:#78350f
    style LOG fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style CHK fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

注意一个刻意安排的结构细节：`libcore.a` 内部包含 **两个独立的 `.o` 成员**——`log.o` 和 `checksum.o`。这在后面排查静态库链接顺序时会起到决定性作用。

---

## 二、什么是静态库 `.a`？—— 彻底拆解 `ar rcs`

在 [libs/core/module.mk](libs/core/module.mk) 里，生成静态库的规则只有三行：

```makefile
$(CORE_LIB): $(CORE_OBJS)
	@mkdir -p $(@D)
	@echo "AR  $@"
	$(Q)$(AR) rcs $@ $^
```

展开后的实际命令为：

```bash
ar rcs build/libcore.a build/libs/core/log.o build/libs/core/checksum.o
```

### 2.1 静态库的本质

**静态库（Static Library，Linux 下习惯命名为 `lib<名称>.a`）本质上就是一个“打包了多个 `.o` 文件并附带符号目录的归档文件”**（Archive，类似 `.tar` 包）。

它不是通过编译器重新编译生成的，而是由 GNU 归档工具 `ar`（交叉编译时对应 `$(CROSS_COMPILE)ar`）直接把几个 `.o` 塞进同一个 `.a` 文件里。

`ar` 后面紧跟的三个字母 `rcs` 含义如下：

| 参数  | 英文全称     | 作用                                                                                                                         |
| ----- | ------------ | ---------------------------------------------------------------------------------------------------------------------------- |
| `r` | replace      | 把右侧的 `.o` 文件写入归档；如果归档里已有同名 `.o`，则用新版覆盖替换                                                    |
| `c` | create       | 当目标 `.a` 文件尚不存在时自动创建，且不打印 `creating libcore.a` 提示                                                   |
| `s` | symbol index | 在归档头部写入一张 **符号索引表**（记录“哪个函数在哪个 `.o` 里”），等价于额外执行 `ranlib`，让链接器查找符号更快 |

### 2.2 亲眼看看 `libcore.a` 内部装了什么

构建完成后，用 `ar t`（查看归档成员列表）和 `nm -s`（查看符号索引表与每个 `.o` 的符号）直接透视 `build/libcore.a`：

```bash
ar t build/libcore.a
nm -s build/libcore.a
```

实测输出：

```text
log.o
checksum.o

Archive index:
core_log in log.o
core_checksum in checksum.o

log.o:
0000000000000000 T core_log
                 U printf

checksum.o:
0000000000000000 T core_checksum
```

对照每一块输出：

- `ar t` 证实 `libcore.a` 里确实存放着 `log.o` 和 `checksum.o` 两个独立成员；
- `Archive index:` 就是参数 `s` 生成的目录，直接告诉链接器：`core_log` 在 `log.o` 里，`core_checksum` 在 `checksum.o` 里；
- `T` 表示该 `.o` 在代码段（Text）中 **定义** 了这个全局函数；`U`（Undefined）表示该 `.o` **引用** 了外部符号（如 `printf`），留待最终链接时解决。

### 2.3 顺带了解：用 Makefile 打包动态库（`.so`）怎么写？

静态库 `.a` 用 `ar rcs` 归档，代码会被拷贝进最终可执行程序；如果要编译运行时动态加载的 **动态库 / 共享库（Shared Library，Linux 下命名为 `lib<名称>.so`）**，在 Makefile 里只需要改动两处：

```makefile
# 1. 编译 .o 时加上 -fPIC（Position-Independent Code，生成位置无关代码）
build/libs/core/%.o: libs/core/src/%.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -c $< -o $@

# 2. 用 gcc -shared 链接生成 .so（不再使用 ar）
build/libcore.so: $(CORE_OBJS)
	$(CC) -shared -o $@ $^

# 3. 链接主程序时指定搜索目录 -L 与库名 -l，并用 -Wl,-rpath 告知运行时去哪找 .so
#    （注意 Makefile 里 $$ORIGIN 会被转义成一个 $ORIGIN，表示“可执行文件所在目录”）
build/demo_app: build/app/main.o build/libcore.so
	$(CC) $< -Lbuild -lcore -Wl,-rpath,'$$ORIGIN' -o $@
```

> 关于为什么必须 `-fPIC`（GOT / PLT 机制）、运行时动态加载器 `ld.so` 的查找顺序、`RPATH` vs `RUNPATH`、`soname` 版本号软链接以及 `ldd` / `readelf` 分析，将在 **模块 `02-elf-and-linking`（ELF、符号与动态链接）** 中做完整专题实战，本节聚焦构建系统本身。

---

## 三、多目录工程的两种 Make 组织方式（非递归 vs 递归）

### 3.1 方案一：非递归 Make（`Makefile` + `module.mk`，推荐）

先看顶层 [Makefile](Makefile) 的核心骨架：

```makefile
CROSS_COMPILE ?=
CC            := $(CROSS_COMPILE)gcc
AR            := $(CROSS_COMPILE)ar

BUILD    := build
CPPFLAGS := -Ilibs/core -Ilibs/codec -MMD -MP
CFLAGS   := -g -O0 -Wall -Wextra
LDFLAGS  :=

ALL_OBJS :=

# 必须写在所有 include 之前，抢占“第一条规则 = 默认目标”
all:

include libs/core/module.mk
include libs/codec/module.mk
include app/module.mk

all: $(APP_BIN)

$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	@echo "CC  $@"
	$(Q)$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

-include $(ALL_OBJS:.o=.d)
```

再对照 [libs/core/module.mk](libs/core/module.mk)：

```makefile
CORE_DIR  := libs/core
CORE_SRCS := $(CORE_DIR)/log.c $(CORE_DIR)/checksum.c
CORE_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(CORE_SRCS))
CORE_LIB  := $(BUILD)/libcore.a

ALL_OBJS += $(CORE_OBJS)

$(CORE_LIB): $(CORE_OBJS)
	@mkdir -p $(@D)
	@echo "AR  $@"
	$(Q)$(AR) rcs $@ $^
```

这里有四个关键工程细节必须看透：

1. **不带减号的 `include`**：实验 03 引入 `.d` 文件时写了 `-include $(DEPS)`（首次构建 `.d` 尚不存在需忽略）；而这里的 `module.mk` 是项目核心配置文件，缺失属于严重错误，因此用不带 `-` 的 **`include`**，找不到文件立刻报错。
2. **为什么必须在 `include` 前先放一行空的 `all:`？**
   GNU Make 把解析到的 **第一条普通规则** 当成默认目标。如果不先写 `all:`，`include libs/core/module.mk` 读进来的第一条规则是 `$(CORE_LIB): $(CORE_OBJS)`——以后直接敲 `make` 时，Make 只会编完 `libcore.a` 就停手，根本不会编 `libcodec.a` 和 `demo_app`！先写一行 `all:` 占住第一名，等全部 `include` 结束拿到 `$(APP_BIN)` 后，再写 `all: $(APP_BIN)` 补充依赖即可。
3. **所有变量共享同一个全局作用域**：`include` 是原样文本拼接，三个 `module.mk` 运行在同一个 Make 进程里。如果三个模块都把自己的目标文件叫 `OBJS`，后引入的就会覆盖前面的！因此每个模块必须加上专属前缀（`CORE_OBJS`、`CODEC_OBJS`、`APP_OBJS`），再统一通过 `ALL_OBJS += ...` 汇总给顶层加载 `.d` 文件。
4. **全局唯一依赖图带来的最大红利**：
   - 执行 `make -j4` 时，Make 看得见全项目所有 `.c` 文件，可以同时跨模块并发编译 `main.c`、`codec.c`、`log.c`、`checksum.c`；
   - 修改底层头文件 `libs/core/core.h` 时，顶层的 `-include $(ALL_OBJS:.o=.d)` 自动联动重编 `app/main.o`、`codec.o`、`log.o`、`checksum.o`，然后自动重打两个 `.a` 库并重新链接 `demo_app`。

```mermaid
flowchart TD
    TOP["单个 make 进程 (全局依赖图)"] --> ALL["all -> build/demo_app"]
    ALL --> P1["并发编译: app/main.o"]
    ALL --> P2["并发编译: codec.o -> libcodec.a"]
    ALL --> P3["并发编译: log.o + checksum.o -> libcore.a"]

    style TOP fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style ALL fill:#dcfce7,stroke:#16a34a,color:#14532d
    style P1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style P2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style P3 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

---

### 3.2 方案二：传统递归 Make（`Makefile.recursive` + 子目录独立 `Makefile`）

现实中大量老项目采用另一种结构：每个子目录自己维护一份完整的 `Makefile`（可以 `cd` 进去单独敲 `make`），顶层 [Makefile.recursive](Makefile.recursive) 逐层调用子目录：

```makefile
CC     := gcc
AR     := ar
CFLAGS := -g -O0 -Wall -Wextra

# 把顶层变量导出到环境变量，供子 make 进程继承
export CC AR CFLAGS

.PHONY: all clean core codec app

all: app

core:
	$(MAKE) -C libs/core

codec: core
	$(MAKE) -C libs/codec

app: codec
	$(MAKE) -C app
```

重点理解这里新出现的三个写法：

1. **`-C 目录`**：先切换工作目录到指定子目录，再读取那里的 `Makefile` 执行。
2. **为什么写 `$(MAKE)` 而不是直接写死 `make`？**
   `$(MAKE)` 是 Make 的特殊内置变量（展开为当前正在运行的 `make` 自身路径）。使用 `$(MAKE)` 时，Make 会自动把顶层的并行令牌池（`-j` jobserver）、预览模式（`-n`）、命令行覆盖变量（如 `CC=clang`）透传给子 Make 进程；如果写死小写的 `make`，这些全局调度联动都会失效。
3. **`export CC AR CFLAGS`**：
   普通 Makefile 变量默认 **不会** 传递给子进程。加上 `export` 后，顶层设置的 `CC`、`AR`、`CFLAGS` 会进入子进程环境变量，配合子目录 `Makefile` 里的 `CC ?= gcc` / `CFLAGS ?= ...`，就能从顶层统一控制所有子目录的编译器和编译选项。

---

### 3.3 非递归 Make vs 递归 Make 核心对比

| 对比维度             | 非递归 Make（`include module.mk`）                 | 递归 Make（`$(MAKE) -C`）                          |
| -------------------- | ---------------------------------------------------- | ---------------------------------------------------- |
| Make 进程数与依赖图  | 1 个进程，单一完整全局依赖图                         | 每个子目录启动 1 个子进程，各自维护局部依赖图        |
| `make -j` 并行效率 | 跨所有模块充分并发编译所有 `.c`                    | 必须串行等 `core` → `codec` → `app` 逐层退出 |
| 跨模块头文件联动     | 改 `core.h` 自动精准重编 `codec.o` 与 `main.o` | 子目录间容易漏写跨目录头文件依赖，需手工维护         |
| 产物目录隔离         | 所有产物统一收进顶层 `build/`                      | 默认散落在各自子目录中                               |
| 子目录独立构建       | 需从顶层触发（如 `make build/libcore.a`）          | 可直接 `cd libs/core && make` 独立运行             |
| 适用场景             | 推荐用于绝大多数自研 C/C++ 多模块项目                | 适合拼装多个互相独立的第三方开源子工程               |

---

## 四、延伸对照：认识 Linux 内核的 Kbuild 构建系统

如果你以后学习 Linux 驱动或嵌入式开发（例如在板子上编译驱动模块），打开内核源码子目录里的 `Makefile` 时，会发现它和前面学过的 Makefile 长得不太一样——里面一行 `gcc` 命令都没有，往往只有三两行类似 `obj-y`、`obj-m` 的声明。

下面花几分钟搞懂这套机制的大致轮廓，就能把实验 01 ~ 05 的知识直接衔接过去。

### 4.1 Kbuild 是什么？为什么内核不让子目录自己写 `gcc` 命令？

Linux 内核包含数万个 `.c` 文件和上千个驱动子目录。如果每个驱动开发者都在各自目录里手写 `gcc` 命令、头文件路径、优化选项和 `-MMD` 依赖规则，一旦内核升级编译参数，上千份文件根本没法统一维护。

因此 Linux 内核基于 GNU Make 封装了一套专用的构建框架，叫做 **Kbuild（Kernel Build System）**。

它的核心思路只有一句话：**“编译规则由内核顶层统一托管，子目录只负责报清单”**。

- 内核顶层框架（`scripts/Makefile.build`）写好了全部通用的编译、依赖追踪、链接和打包规则；
- 各个子目录里的 `Makefile`（或 `Kbuild` 文件）本质上就是一份极简的 **声明清单**（非常像我们 3.1 节写的 `module.mk`），只告诉顶层框架“我这个目录有哪些文件要编译”。

### 4.2 读懂子目录里最常见的 3 种声明：`obj-y`、`obj-m` 与子目录

Linux 内核代码编译后通常有两种去向：要么直接焊死在内核主镜像（`vmlinux` / `bzImage`）里随系统开机启动，要么单独编成一个 `.ko`（Kernel Object）驱动文件，等系统跑起来后再按需动态加载或卸载。

Kbuild 用变量名后缀来区分这两种去向：

```makefile
# 某驱动子目录里的 Makefile 示例（全文可能就只有这 4 行）
obj-y += core_helper.o          # y = yes：直接编译并链接进内核本体
obj-m += my_sensor_drv.o        # m = module：单独编译成可动态加载的 my_sensor_drv.ko
obj-y += sub_driver/            # 末尾带 /：继续进入 sub_driver/ 子目录读取它的 Makefile
obj-$(CONFIG_DEMO_NET) += net.o # 结合配置文件动态决定是编进内核、编成模块还是不编
```

逐行看懂它们的含义：

| 写法                         | 字母含义                 | 最终产物与用途                                                                                                                                            |
| ---------------------------- | ------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `obj-y += foo.o`           | `y` = yes（内置）      | 把 `foo.c` 编译为 `foo.o` 并直接链接进内核主镜像，开机常驻、不可卸载                                                                                  |
| `obj-m += bar.o`           | `m` = module（模块）   | 把 `bar.c` 编译打包为独立内核模块 **`bar.ko`**，可用 `insmod`/`rmmod` 动态加载卸载                                                          |
| `obj-y += subdir/`         | 末尾 `/` 表示目录      | 通知 Kbuild 进入该子目录继续收集那里的 `obj-y` / `obj-m` 清单                                                                                         |
| `obj-$(CONFIG_XXX) += ...` | 变量拼接（实验 02 已学） | `make menuconfig` 生成的 `.config` 会定义 `CONFIG_XXX=y` 或 `m` 或未定义，展开后自动变成 `obj-y`、`obj-m` 或 `obj-`（空列表，直接跳过不编） |

```mermaid
flowchart LR
    SUB["驱动子目录 Makefile (只写 obj-y / obj-m 清单)"] -->|"被内核顶层框架 include"| KB["Kbuild 顶层引擎 (scripts/Makefile.build)"]
    CFG[".config (CONFIG_XXX=y/m)"] --> KB
    KB -->|"处理 obj-y 列表"| VML["链接进内核本体 vmlinux / bzImage"]
    KB -->|"处理 obj-m 列表"| KO["打包为独立驱动模块 *.ko"]

    style SUB fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style KB fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style VML fill:#dcfce7,stroke:#16a34a,color:#14532d
    style KO fill:#fef3c7,stroke:#d97706,color:#78350f
```

### 4.3 看懂外部内核模块的经典编译命令

日常自己写一个独立驱动（不在内核源码树里面）时，最常见的编译命令长这样：

```bash
make -C /lib/modules/$(uname -r)/build M=$(PWD) modules
```

拆成三段立刻就能看懂：

1. **`-C /lib/modules/$(uname -r)/build`**：用 3.2 节学过的 `-C` 切换到系统内置的内核构建目录，借用它的顶层 Kbuild 框架来执行构建；
2. **`M=$(PWD)`**：向内核框架传入变量 `M`，告诉它“我要编译的外部驱动源码和那几行 `obj-m` 声明放在当前目录 `$(PWD)` 下”；
3. **`modules`**：指定构建目标为内核模块，于是框架根据你的 `obj-m` 在当前目录产出 `.ko` 文件。

### 4.4 Kbuild 与实验 01 ~ 05 知识对照

| 你在内核 / 驱动里见到的 Kbuild 写法                  | 对应实验 01 ~ 05 学过的底层机制                                                                                        |
| ---------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------- |
| 子目录 `obj-y` / `obj-m` 声明清单                | **非递归片段思想**（本节 3.1 `module.mk`）：子目录只报清单，规则由顶层框架统一套用                             |
| `obj-$(CONFIG_XXX)` 动态开关                       | **变量字符串展开**（实验 02）：由配置值拼出不同目标列表                                                          |
| `make -C /lib/modules/.../build M=$(PWD)`          | **递归 Make 的 `-C` 切换目录**（本节 3.2）：把控制权交给顶层框架目录                                           |
| `make V=1` / 默认打印 `CC [M] xxx.o`             | **`ifeq ($(V),1)` 与 `@` 静默开关**（实验 02）                                                               |
| `make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-` | **`CROSS_COMPILE=` 交叉编译前缀**（实验 04）                                                                   |
| 目录里生成的 `.xxx.o.cmd` 隐藏文件                 | **自动依赖文件的升级版**（实验 03 `-MMD`）：除头文件外还记录了完整编译命令行，从而实现修改编译参数也能自动重编 |

---

## 五、深度排障：静态库链接顺序与 GNU `ld` 单趟扫描机制

现在做本节最核心的一个排障实验。

### 5.1 复现报错：仅仅颠倒两个静态库的前后顺序

在 [app/module.mk](app/module.mk) 中，默认链接顺序是 `main.o libcodec.a libcore.a`。现在删掉旧的 `build/demo_app`，传入 `BAD_LINK_ORDER=1` 把两个静态库的位置对调成 **`main.o libcore.a libcodec.a`**，并开启 `V=1` 看完整命令：

```bash
cd labs/01-build-systems/05-multi-dir-and-link-order
make
rm -f build/demo_app
make BAD_LINK_ORDER=1 V=1
```

实测报错输出：

```text
LD  build/demo_app
gcc  build/app/main.o build/libcore.a build/libcodec.a -o build/demo_app
/usr/bin/ld: build/libcodec.a(codec.o): in function `codec_encode':
.../libs/codec/codec.c:12: undefined reference to `core_checksum'
collect2: error: ld returned 1 exit status
make: *** [app/module.mk:26: build/demo_app] Error 1
```

停下来仔细看这个令人困惑的现象：

- `build/libcore.a` 明明就在命令行里；
- `codec.c` 里同样调用了 `libcore.a` 里的 `core_log()`，**`core_log` 居然没有报错**，唯独 **`core_checksum` 报了 `undefined reference`**！

### 5.2 彻底搞懂原因：GNU `ld` 的“单趟扫描 + 按 `.o` 粒度提取”

GNU 链接器 `ld` 在链接命令行中 **从左到右扫描每一个输入文件**，内部维护一张 **当前未解析符号表 `U`**，并遵循两条铁律：

1. **遇到普通 `.o` 文件**：无条件全部装入，把它定义的符号从 `U` 中消掉，把它引用但未找到的符号加入 `U`；
2. **遇到静态库 `.a` 文件**：**不会** 把整个 `.a` 全部装入！而是查 `Archive index`，**只提取那些定义了“当前 `U` 里正好缺的符号”的 `.o` 成员**，用不到的 `.o` 成员直接跳过；并且 **扫描过这个 `.a` 之后，永远不会再回头重扫它！**

现在用这张规则，把报错命令 `gcc main.o libcore.a libcodec.a` 逐帧回放一遍：

| 扫描步骤 | 当前处理的文件       | 链接器的动作                                                                                                                                                                              | 处理后的未解析符号表 `U`     |
| -------- | -------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------ |
| 第 1 步  | `build/app/main.o` | 无条件装入；发现它调用了 `core_log` 和 `codec_encode`                                                                                                                                 | `{ core_log, codec_encode }` |
| 第 2 步  | `build/libcore.a`  | 查索引表：`log.o` 定义了 `U` 里的 `core_log` → **提取 `log.o`**！但当前 `U` 里 **没人要 `core_checksum`** → **`checksum.o` 被直接跳过！**               | `{ codec_encode }`           |
| 第 3 步  | `build/libcodec.a` | 查索引表：`codec.o` 定义了 `codec_encode` → **提取 `codec.o`**！`codec.o` 内部调用了 `core_log`（已在第 2 步装入，直接满足）和 `core_checksum`（未装入，加入 `U`！） | `{ core_checksum }`          |
| 第 4 步  | 命令行结束           | `ld` 不会回头重扫第 2 步的 `libcore.a`，`U` 非空 → **报错 `undefined reference to core_checksum`！**                                                                       | ❌ 链接失败                    |

```mermaid
flowchart LR
    S1["1. 扫 main.o: 需要 core_log, codec_encode"] --> S2["2. 扫 libcore.a: 只提取 log.o, 跳过 checksum.o"]
    S2 --> S3["3. 扫 libcodec.a: 提取 codec.o, 新增需求 core_checksum"]
    S3 --> S4["4. 扫描结束不回头: core_checksum 未解析 -> 报错"]

    style S1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S4 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

把顺序改回正确顺序 **`main.o libcodec.a libcore.a`** 再走一遍：

1. 扫 `main.o` → `U = { core_log, codec_encode }`；
2. 扫 `libcodec.a` → 提取 `codec.o`，`U` 更新为 `{ core_log, core_checksum }`；
3. 扫 `libcore.a` → `log.o` 满足 `core_log`，`checksum.o` 满足 `core_checksum`，两个成员全部被提取 → `U` 清空，**链接成功**！

### 5.3 两条实用解法

1. **常规铁律（99% 的情况）**：静态库链接顺序永远遵循 **调用者在前、被调用者在后**（应用对象文件 → 上层业务库 → 底层基础库 → 系统库 `-lm`）。
2. **循环依赖急救（`-Wl,--start-group ... -Wl,--end-group`）**：
   如果老项目里真的出现 `libA.a` 调 `libB.a`、`libB.a` 又反过来调 `libA.a` 的互相依赖，单靠调顺序无解，可以用链接器分组参数让 `ld` 对组内的库反复循环扫描直到没有新符号被解析：

   ```bash
   gcc main.o -Wl,--start-group libcore.a libcodec.a -Wl,--end-group -o demo_app
   ```

   其中 **`-Wl,参数`** 的意思是告诉 `gcc` 驱动程序：“把逗号后面的选项原封不动透传给底层的链接器 `ld`”。

在容器中直接验证分组解法（即使保持错误的 `libcore.a` 在前顺序也能顺利链接）：

```bash
make BAD_LINK_ORDER=1 GROUP_LINK=1 V=1
./build/demo_app
```

实测输出：

```text
LD  build/demo_app
gcc  build/app/main.o -Wl,--start-group build/libcore.a build/libcodec.a -Wl,--end-group -o build/demo_app
[app] starting multi-module demo
[codec] encoded frame using core_checksum
Output frame: PAYLOAD:sensor-ok|CRC=1c1010cf
```

---

## 六、在容器里动手验证全部 6 个场景

```bash
cd labs/01-build-systems/05-multi-dir-and-link-order

# 1. 非递归 Make 并行构建并运行
make clean && make -j4
./build/demo_app

# 2. 检视静态库内部成员与符号索引表
ar t build/libcore.a
nm -s build/libcore.a

# 3. 复现错误的静态库链接顺序报错
rm -f build/demo_app
make BAD_LINK_ORDER=1 V=1

# 4. 用 --start-group/--end-group 解除报错
make BAD_LINK_ORDER=1 GROUP_LINK=1 V=1
./build/demo_app

# 5. 验证跨模块自动头文件依赖（修改 core.h 自动联动重编 app、codec、core）
touch libs/core/core.h
make

# 6. 对比运行传统递归 Make，并清理产物
make clean
make -f Makefile.recursive -j4
./app/demo_app
make -f Makefile.recursive clean
```

---

## 七、Makefile 上篇总结与边界 —— 引出下篇：现代 CMake

到这里，**上篇：Makefile 从原理到工程实战（实验 01 ~ 05）** 全部收官。回顾五节一路走来的完整演化：

| 节次                                         | 解决的核心工程问题                                                                                          |
| -------------------------------------------- | ----------------------------------------------------------------------------------------------------------- |
| [实验 01](../01-make-mental-model/)           | 从手工 `gcc` 拆分编译与链接，建立 `mtime` 增量与两阶段依赖图思维                                        |
| [实验 02](../02-vars-and-pattern-rules/)      | 用变量、自动变量与 `%.o: %.c` 模式规则消除重复，引入 `V=1` 输出控制                                     |
| [实验 03](../03-out-of-tree-and-auto-deps/)   | 用 `patsubst`、`\|` 仅顺序依赖与 `-MMD -MP -include` 实现目录分离、并行安全与自动头文件追踪            |
| [实验 04](../04-engineering-and-cross-build/) | 用 `wildcard`/`filter-out`/`$(@D)`/四层标准变量实现多级目录、多模式隔离与 `CROSS_COMPILE=` 交叉编译 |
| **实验 05**                            | 用 `ar rcs` 封装静态库，对比非递归与递归多模块架构（对照 Kbuild），吃透链接器单趟扫描规则                 |

**既然手写 Makefile 已经能做到这一步，为什么现代 C/C++ 大型工程普遍转向 CMake？**

回头看刚刚完成的实验 05，即使是最干净的非递归 Make，在工程规模继续扩大时仍有三个难以靠手写克服的天花板：

1. **依赖传递全靠人肉维护**：顶层 `Makefile` 仍需手动收集 `-Ilibs/core -Ilibs/codec`，链接 `app` 时仍需人肉记住“先写 `libcodec.a` 再写 `libcore.a`”——当项目有 50 个库互相依赖时，人肉排序极易出错；
2. **外部第三方库接入与分发极其繁琐**：想引入系统中装好的 Protobuf / OpenSSL / zlib，或者把自己的 `libcore.a` 安装导出让别的工程一行引入，纯 Makefile 需要手写大量易碎的探测脚本；
3. **跨平台与多构建后端成本高**：切换 Ninja 加速构建、直接生成 `compile_commands.json`（无需 `bear`）、兼顾 Linux / macOS / Windows 编译环境，在 Makefile 中很难维护。

这正是下篇 **现代 CMake（实验 06 ~ 09）** 的出发点：在 CMake 的 **Target 依赖传播模型** 下，你只需声明“`codec` 依赖 `core`、`app` 依赖 `codec`”，头文件路径传递与静态库链接顺序全部由 CMake 自动计算并生成底层构建文件（Makefile 或 Ninja）。

---

## 八、本节速查与练习

### 语法与命令速查

| 语法 / 命令                               | 作用                                                                   |
| ----------------------------------------- | ---------------------------------------------------------------------- |
| `ar rcs libxxx.a a.o b.o`               | 创建/更新带符号索引表的静态库 `.a`                                   |
| `ar t libxxx.a`                         | 列出静态库内部包含的 `.o` 成员文件                                   |
| `nm -s libxxx.a`                        | 查看静态库的符号索引表（`Archive index`）及各 `.o` 的符号定义/引用 |
| `include path/to/module.mk`             | 非递归 Make：将子模块规则并入全局依赖图（文件缺失时直接报错）          |
| `$(MAKE) -C subdir`                     | 递归 Make：切换目录调用子 Make，自动继承 `-j` 等调度参数             |
| `export VAR1 VAR2`                      | 将顶层 Makefile 变量导出给子 Make 进程                                 |
| `-Wl,--start-group ... -Wl,--end-group` | 通知底层链接器 `ld` 循环扫描组内静态库以解决循环依赖                 |

### 动手试试看

1. 把顶层 [Makefile](Makefile) 中 `include` 之前的那一行空 `all:` 临时注释掉，然后执行 `make clean && make`，观察默认目标变成了谁、有没有生成 `build/demo_app`（测完恢复 `all:`）。
2. 在递归 Make 中测试顶层变量透传：运行 `make -f Makefile.recursive CC=clang`，观察三个子目录里的编译命令是否都自动切换成了 `clang`（测完执行 `make -f Makefile.recursive clean`）。
3. 试试用本节顶层 [Makefile](Makefile) 进行交叉编译：`make clean && make CROSS_COMPILE=aarch64-linux-gnu-`，再用 `file build/demo_app` 与 `aarch64-linux-gnu-nm -s build/libcore.a` 检查产物（测完 `make clean`）。

### 常见报错排查

| 报错信息                                                                    | 原因                                                                             | 解决方法                                                                                       |
| --------------------------------------------------------------------------- | -------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| `undefined reference to 'core_checksum'`（且 `libcore.a` 已在命令行中） | 静态库顺序写反（`libcore.a` 排在了调用它的 `libcodec.a` 之前）               | 调整顺序为“调用者在前、被调用者在后”，循环依赖则用 `-Wl,--start-group ... -Wl,--end-group` |
| 敲 `make` 只生成了 `libcore.a`，没有生成可执行程序                      | `include libs/core/module.mk` 写在了 `all:` 之前，被子模块规则抢占了默认目标 | 在所有 `include` 之前先写一行空的 `all:`                                                   |
| `Makefile.recursive` 下 `make -j4` 偶发报找不到 `libcore.a`           | 顶层未显式写 `codec: core` 和 `app: codec`，子目录并发抢跑                   | 补全顶层子模块间的先后依赖，或改用非递归 Make                                                  |

---

## 下一步

至此 Makefile 上篇（01 ~ 05）全部完成。接下来进入下篇 **现代 CMake 工程实战**——[实验 06：Target 模型与多目录工程](../06-cmake-modern-targets/)（编写中）。
