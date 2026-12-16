# 实验 04：多模块工程 —— 非递归 vs 递归 Make 与静态库链接顺序排障

> 🎯 **目标**：理解多模块项目的两种主流 Make 组织架构（非递归 `include` 与递归 `$(MAKE) -C`），并通过真实报错掌握 GNU 链接器对静态库（`.a`）按 `.o` 粒度单趟扫描的规则。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 25 分钟
>
> 📖 **前置要求**：[实验 03](../03-makefile-engineering/)

---

## 1. 先看多模块依赖关系

本实验模拟一个真实的三层结构：

```text
app/main.c            ──► 调用 core_log()（在 libs/core/log.c）
                      ──► 调用 codec_encode()（在 libs/codec/codec.c）
                                  │
                                  ▼
libs/codec/codec.c    ──► 调用 core_checksum()（在 libs/core/checksum.c）
                          调用 core_log()（在 libs/core/log.c）
```

打包为静态库后的依赖方向为：

```text
app/main.o  ──依赖──►  libcodec.a (codec.o)  ──依赖──►  libcore.a (log.o, checksum.o)
```

注意一个刻意设计的关键细节：`libcore.a` 里包含 **两个独立的 `.o`**：
- `log.o`：提供 `core_log`（`main.o` 和 `codec.o` 都会调用）；
- `checksum.o`：提供 `core_checksum`（只有 `codec.o` 调用，`main.o` **不调用**）。

---

## 2. 方式一：非递归 Make（推荐的工程架构）

打开顶层 [Makefile](Makefile) 以及三个子模块片段 [libs/core/module.mk](libs/core/module.mk)、[libs/codec/module.mk](libs/codec/module.mk)、[app/module.mk](app/module.mk)：

```makefile
# 顶层 Makefile 只启动一个 make 进程，把各模块规则 include 到同一张全局依赖图中
all:

include libs/core/module.mk
include libs/codec/module.mk
include app/module.mk

all: $(APP_BIN)
```

> 注意第 1 个空 `all:` 写在 `include` 之前，是为了抢占“第一条规则 = 默认目标”的位置；否则 Make 会把 `libs/core/module.mk` 里的 `libcore.a` 当成默认目标，敲 `make` 时就不会编译主程序。

在 **开发容器（Host）** 中并行编译并运行：

```bash
cd labs/01-build-systems/04-makefile-multi-dir
make -j4
./build/demo_app
```

实际输出：

```text
CC  build/app/main.o
CC  build/libs/codec/codec.o
CC  build/libs/core/log.o
CC  build/libs/core/checksum.o
AR  build/libcore.a
AR  build/libcodec.a
LD  build/demo_app
[app] starting multi-module demo
[codec] encoded frame with core_checksum
Output frame: PAYLOAD:sensor-ok|CRC=1c1010cf
```

四个 `.c` 文件全部在 4 核上并行编译，完成后自动归档两个库，再精确等到两个库都就绪后才执行 `LD build/demo_app`，不存在跨目录竞态。

---

## 3. 故障复现：为什么静态库顺序写反就报 `undefined reference`？

现在保持代码和库完全不变，仅仅把链接命令里两个静态库的前后顺序对调（从 `libcodec.a libcore.a` 改成 `libcore.a libcodec.a`）：

```bash
rm -f build/demo_app
make BAD_LINK_ORDER=1
```

实际输出：

```text
LD  build/demo_app
/usr/bin/ld: build/libcodec.a(codec.o): in function `codec_encode':
/home/debug-learning-lab/labs/01-build-systems/04-makefile-multi-dir/libs/codec/codec.c:12: undefined reference to `core_checksum'
collect2: error: ld returned 1 exit status
make: *** [app/module.mk:20: build/demo_app] Error 1
```

明明 `libcore.a` 就在命令行里，而且 `core_log` 也链接成功了，为什么偏偏报找不到 `core_checksum`？

### 原理解析：GNU 链接器 `ld` 的“从左到右单趟扫描 + 按 `.o` 提取”

```text
错误顺序：gcc main.o  libcore.a  libcodec.a

  ① 扫描 main.o      ──► 记录未解析符号表 U = { core_log, codec_encode }
  ② 扫描 libcore.a   ──► 只看 U 中需要的符号：
                         • log.o 定义了 core_log     → 提取 log.o！
                         • checksum.o 没人要         → 直接跳过，不提取！
                         此时 U = { codec_encode }
  ③ 扫描 libcodec.a  ──► codec.o 定义了 codec_encode → 提取 codec.o！
                         codec.o 新增需求：core_checksum
                         此时 U = { core_checksum }
  ④ 命令行扫完了     ──► 链接器不会回头重扫 libcore.a → 报错 undefined reference！
```

换成正确顺序 `gcc main.o libcodec.a libcore.a`：
1. 扫 `main.o` → 需要 `codec_encode`、`core_log`；
2. 扫 `libcodec.a` → 提取 `codec.o`，新增需求 `core_checksum`；
3. 扫 `libcore.a` → `log.o` 和 `checksum.o` 都被需求命中，全部提取 → 链接成功！

**铁律**：静态库链接顺序必须是 **调用者在前，被调用者在后**（高层业务库在前，底层基础库在后）。如果两个静态库真的存在互相依赖，链接时可用 `-Wl,--start-group libA.a libB.a -Wl,--end-group` 让链接器循环扫描。

---

## 4. 方式二：对比传统的递归 Make（`Makefile.recursive`）

现实中仍有大量老项目采用递归 Make（每个子目录各自写一份 `Makefile`，顶层用 `$(MAKE) -C subdir` 依次进入调用）。本实验同时提供了等价实现 [Makefile.recursive](Makefile.recursive)：

```bash
make clean
make -f Makefile.recursive -j4
./app/demo_app
make -f Makefile.recursive clean
```

输出中可以看到 Make 反复进入和离开各个子目录（`Entering directory ...` / `Leaving directory ...`）。

### 两种架构的核心对比

| 维度 | 非递归 Make（`include module.mk`） | 递归 Make（`$(MAKE) -C`） |
|---|---|---|
| 依赖图视角 | 单一全局依赖图，Make 看得见全貌 | 每个子目录孤立，跨目录依赖容易漏写 |
| `make -j` 并行度 | 所有子目录的 `.c` 可跨模块充分并行 | 必须串行等 `core` → `codec` → `app` 逐层完成 |
| 增量修改响应 | 改 `libs/core/core.h` 自动精准重编 `codec.o` 和 `main.o` | 改公共头文件后若子目录未统一 `-MMD`，极易漏编 |
| 适用场景 | 推荐用于绝大多数中小型 C/C++ 自研工程 | 常见于拼装多个独立第三方子工程或超大型遗留树 |

---

## 5. 📝 本节命令与原则小结

| 要点 | 说明 |
|---|---|
| `include path/to/module.mk` | 把子模块规则并入顶层全局依赖图 |
| `$(dir $@)` | 提取目标文件的目录部分，配合 `mkdir -p $(dir $@)` 自动建多级目录 |
| `$(MAKE) -C subdir` | 递归调用子目录 Make（用 `$(MAKE)` 而非写死 `make` 以传递 `-j` 等参数） |
| 静态库链接顺序 | **调用者在前、被调用者在后**（如 `main.o libcodec.a libcore.a`） |
| `-Wl,--start-group ... -Wl,--end-group` | 遇到循环依赖静态库时，通知 `ld` 反复扫描该组内的库 |

---

## 6. 🧪 动手试试看

1. 用 `ar t build/libcore.a` 查看静态库内部包含的 `.o` 成员列表，再对比 `nm build/libcore.a`，印证 `log.o` 与 `checksum.o` 是分开存放的。
2. 在 [app/module.mk](app/module.mk) 里把 `BAD_LINK_ORDER=1` 分支改成 `-Wl,--start-group $(CORE_LIB) $(CODEC_LIB) -Wl,--end-group`，重新运行 `rm -f build/demo_app && make BAD_LINK_ORDER=1`，验证链接是否通过（测完用 `git checkout -- app/module.mk` 还原）。
3. 试试在 [Makefile.recursive](Makefile.recursive) 中删掉 `codec: core` 和 `app: codec` 的依赖关系，再运行 `make -f Makefile.recursive clean && make -f Makefile.recursive -j4`，观察并发竞态如何触发报错（测完还原）。

---

## 7. 🚧 常见错误

| 现象 | 原因 | 解决方法 |
|---|---|---|
| 敲 `make` 只编了 `libcore.a` 没编主程序 | `include libs/core/module.mk` 写在了第一个 `all:` 规则之前 | 在所有 `include` 之前先写一行空的 `all:` 占住默认目标 |
| 静态库已在命令行里，却报 `undefined reference` | 静态库顺序写反（被依赖库排在了调用者前面） | 把依赖其他库的库放左边，基础底层库放右边 |
| 多级子目录 `.o` 编译报目录不存在 | `build/libs/core/` 尚未创建 | 在模式规则中使用 `mkdir -p $(dir $@)` |

---

## 下一步

至此 **Makefile 从入门到工程实战（01~04）** 全部完成。接下来将进入本模块的第二部分——**现代 CMake 工程实战（05~08）**，从 Target 思维、多目录工程、`configure_file` 与生成器表达式，一直做到 `find_package` 安装导出与 `CMakePresets.json`。
