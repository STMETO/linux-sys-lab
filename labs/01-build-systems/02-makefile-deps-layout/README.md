# 实验 02：自动头文件依赖、源码分离与并行构建

> 🎯 **目标**：亲眼复现“修改头文件后未触发重编”导致的静默内存错位故障，掌握 `-MMD -MP` 自动依赖生成、独立 `build/` 目录的 order-only 依赖、`make -j` 并行构建、`V=1` 输出切换与 `bear -- make`。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 20 分钟
>
> 📖 **前置要求**：[实验 01](../01-makefile-basics/)

---

## 1. 复现故障：修改 `.h` 没重编有多危险？

先看本实验的代码结构：
- [include/packet.h](include/packet.h)：定义 `struct Packet { int id; int payload; };`；
- [src/writer.c](src/writer.c)：把 `id=1001, payload=4242` 写入结构体；
- [src/reader.c](src/reader.c)：打印 `sizeof(*pkt)` 以及 `id` 和 `payload`；
- [src/main.c](src/main.c)：调用 `fill_packet()` 再交给 `dump_packet()` 打印。

### 第一步：用有缺陷的 `Makefile.broken` 首次构建

[Makefile.broken](Makefile.broken) 里只写了 `$(BUILD)/%.o: src/%.c`，没有追踪头文件依赖。先正常编译运行：

```bash
cd labs/01-build-systems/02-makefile-deps-layout
make -f Makefile.broken
./build_broken/app
```

输出正常：

```text
[main]   sizeof(Packet)=8 | expected: id=1001, payload=4242
[reader] sizeof(Packet)=8 | id=1001, payload=4242
```

### 第二步：往结构体里插一个字段，且只改动 `writer.c` 和 `main.c`

在真实开发里，给结构体新增字段后，往往只会同步编辑用到新字段的那一两个 `.c` 文件，而忘了 `reader.c` 也包含了这个头文件。

打开 [include/packet.h](include/packet.h)，取消 `/* int version; */` 的注释（变成 `int version;`），然后模拟仅改动了 `writer.c` 和 `main.c`：

```bash
sed -i 's|/\* int version; \*/|int version;|' include/packet.h
touch src/writer.c src/main.c
make -f Makefile.broken
./build_broken/app
```

实际输出：

```text
gcc -g -O0 -Wall -Wextra -Iinclude -c src/main.c -o build_broken/main.o
gcc -g -O0 -Wall -Wextra -Iinclude -c src/writer.c -o build_broken/writer.o
gcc -g -O0 -Wall -Wextra -Iinclude -o build_broken/app build_broken/main.o build_broken/writer.o build_broken/reader.o
[main]   sizeof(Packet)=12 | expected: id=1001, payload=4242
[reader] sizeof(Packet)=8 | id=1001, payload=0
```

**没有编译报错，没有链接警告，但运行结果静默错乱了**：

```text
内存实际布局（main.o / writer.o 按新版 12 字节写入）：
  偏移 0~3  : id      = 1001
  偏移 4~7  : version = 0      ◄── 旧版 reader.o 以为这里是 payload！
  偏移 8~11 : payload = 4242

结果：reader.o 读偏移 4，把 version(0) 当成了 payload(4242)！
```

先把 `include/packet.h` 恢复原样并清理临时目录：

```bash
git checkout -- include/packet.h
make -f Makefile.broken clean
```

---

## 2. 工程解法：用 `-MMD -MP` 让编译器自动维护头文件依赖

手工在 Makefile 里写死每个 `.o` 依赖哪些 `.h` 极易遗漏。正确做法是让 GCC 在编译 `.c` 的同时，顺手输出一份 `.d` 依赖清单，再由 Makefile 自动 `include` 进来。

打开生产级 [Makefile](Makefile)，重点看这四行：

```makefile
DEPFLAGS := -MMD -MP
OBJS     := $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)

$(BUILD)/%.o: src/%.c | $(BUILD)
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

-include $(DEPS)
```

用它进行并行构建并查看生成的 `.d` 文件：

```bash
make -j4
./build/app
cat build/reader.d
```

实际输出：

```text
CC  build/main.o
CC  build/writer.o
CC  build/reader.o
LD  build/app
[main]   sizeof(Packet)=8 | expected: id=1001, payload=4242
[reader] sizeof(Packet)=8 | id=1001, payload=4242
build/reader.o: src/reader.c include/packet.h
include/packet.h:
```

逐项理解每一处细节：
1. **`-MMD`**：编译 `src/reader.c` 时自动生成 `build/reader.d`，只列出用户头文件（`include/packet.h`），忽略 `/usr/include/...` 系统头文件，保持依赖文件精简。
2. **`-MP`**：额外生成一行空的 `include/packet.h:` 目标。如果以后删除或重命名了某个头文件，Make 不会因为旧 `.d` 里还记录着它而报错 `No rule to make target`。
3. **`-include $(DEPS)`**：前面的 `-` 表示“首次编译时 `.d` 文件还不存在，不要报错，忽略即可”。

现在验证修改 `include/packet.h` 后的行为：

```bash
touch include/packet.h
make
```

实际输出：

```text
CC  build/main.o
CC  build/writer.o
CC  build/reader.o
LD  build/app
```

所有依赖 `include/packet.h` 的 3 个 `.o`（包括未被触碰的 `reader.o`）全部自动重编，静默 ABI 错位问题被彻底杜绝。

---

## 3. 目录分离、order-only 依赖与 `V=1` 开关

### ① 为什么 `| $(BUILD)` 前面要加竖线 `|`？

如果写成普通依赖 `$(BUILD)/%.o: src/%.c $(BUILD)`，每当 `build/` 里生成一个新的 `.o` 或 `.d` 文件时，**目录 `build/` 自身的修改时间也会更新**——下次 `make` 会误以为所有 `.o` 都过期而全部重编！

加上竖线 `| $(BUILD)` 称为 **order-only 依赖（仅顺序依赖）**：
- 目录不存在时，先执行 `mkdir -p build` 再编译 `.o`（保证 `make -j4` 多核并行时绝不会因目录未建好而竞态失败）；
- 目录已经存在后，忽略目录的时间戳变化，不再触发误重编。

### ② `V=1` 静默/详细输出切换

默认 `make` 只打印 `CC build/main.o`，方便一眼抓出编译警告；排查 `-I` / `-D` / 链接参数时，加上 `V=1` 就能展开完整命令：

```bash
make clean
make V=1
```

输出会显示每条完整的 `gcc -g -O0 -Wall -Wextra -Iinclude -MMD -MP ...` 命令行。

### ③ 配合 `bear` 生成 `compile_commands.json`（供 `clangd` 跳转）

本项目的头文件放在 `include/` 下，直接打开源码时 `clangd` 可能不知道 `-Iinclude`。执行一次：

```bash
make clean
bear -- make
```

目录里会自动生成 `compile_commands.json`（已被 `.gitignore` 忽略），在 VS Code 中对 `#include "packet.h"` 或 `fill_packet()` 按 `F12` 即可精准跳转。测试完可运行 `rm -f compile_commands.json`。

---

## 4. 📝 本节命令与语法小结

| 语法 / 选项 | 作用 |
|---|---|
| `-MMD -MP` | 让 GCC 自动生成不含系统头文件的 `.d` 依赖清单，并防止删头文件报错 |
| `-include $(DEPS)` | 加载 `.d` 文件，首次构建缺失时不报错 |
| `target: deps \| $(BUILD)` | order-only 依赖：保证目录先创建，但不按目录时间戳触发重编 |
| `make -j4` | 4 并发执行独立编译规则 |
| `make V=1` | 展开被 `@` 隐藏的完整编译器命令行 |
| `bear -- make` | 拦截编译命令生成 `compile_commands.json` 供 `clangd` 使用 |

---

## 5. 🧪 动手试试看

1. 把 [Makefile](Makefile) 里的 `| $(BUILD)` 改成普通依赖 `$(BUILD)`，执行 `make` 后再连跑两次 `make`，观察为什么会重复触发编译（测完改回 `| $(BUILD)`）。
2. 在 [Makefile](Makefile) 正常开启 `-MMD -MP` 的情况下，再试一次给 `include/packet.h` 加上 `int version;` 并只 `touch src/writer.c`，观察 `reader.o` 是否自动重编、输出结果是否恢复正确（测完用 `git checkout -- include/packet.h` 还原）。
3. 对比 `-MM`、`-MMD` 和 `-MD` 的区别：把 `DEPFLAGS` 临时改成 `-MD` 后查看 `build/reader.d` 多出了什么内容。

---

## 6. 🚧 常见错误

| 现象 | 原因 | 解决方法 |
|---|---|---|
| 删掉某个 `.h` 后 `make` 报错 `No rule to make target 'include/old.h'` | 忘了加 `-MP`，旧 `.d` 文件仍引用已删除的头文件 | 给 `DEPFLAGS` 补上 `-MP`，或执行 `make clean` |
| `make -j` 偶发报错 `cannot open output file build/xxx.o: No such file or directory` | 目录创建没有写成前置依赖 | 使用 `\| $(BUILD)` order-only 依赖 |
| `make V=1` 无变化 | 目标已是最新，没有执行任何编译命令 | 先 `make clean` 再 `make V=1` |

---

## 下一步

你已经掌握了干净、安全的单目录 Makefile 核心架构。下一节进入 [实验 03：内置函数、多模式与交叉编译模板](../03-makefile-engineering/)，学会用一套模板同时支持 Debug / Release / ASan、静态库打包和 ARM64 交叉编译。
