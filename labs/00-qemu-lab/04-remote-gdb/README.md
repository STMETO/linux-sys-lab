# 实验 04：跨机远程调试 —— 宿主机 GDB 连接靶机 `gdbserver`

> 🎯 **目标**：打通“容器内编译 → 靶机 `gdbserver` 运行 → 容器 GDB 远程连入定位 Bug → 容器修改重编 → 靶机验证”的完整远程调试工作流。
>
> 🖥️ **运行环境**：`[Host 容器]` 编译与运行 GDB + `[QEMU x86_64]` 运行 `gdbserver`
>
> ⏱️ **预计耗时**：约 20 分钟
>
> 📖 **前置要求**：[实验 01](../01-first-boot/)、[实验 02](../02-multi-terminal/)

---

## 1. 先看故障现场

[sensor_stats.c](sensor_stats.c) 是一个简单的传感器读数统计程序：

- 输入数组：`{80, -1, 100, 0, -1, 60}`；
- 业务规则：负数（如 `-1`）代表传感器采样失败，应当跳过；`>= 0`（包括 `0` 度）都是合法读数；
- 合法值应为 `{80, 100, 0, 60}`，平均值应为 `(80 + 100 + 0 + 60) / 4 = 60`。

在 **开发容器（Host）编译它，然后在靶机（Target）** 直接运行：

```bash
# 在开发容器（Host）中编译
cd labs/00-qemu-lab/04-remote-gdb
make

# 在靶机（Target）中运行
lab-vm exec "cd /mnt/lab/labs/00-qemu-lab/04-remote-gdb && ./sensor_stats"
```

你会看到程序算错了：

```text
Input count    : 6
Expected avg   : 60 (valid values: 80, 100, 0, 60)
Calculated avg : 40
RESULT: MISMATCH!
```

期望平均值是 `60`，程序却算出了 `40`。接下来我们不用加 `printf`，而是通过 **远程 GDB** 定位问题。

---

## 2. 远程调试的连接链路

在真实嵌入式或线上容器环境中，靶机通常资源受限、没有源码、也不装完整的 `gdb`，只放一个极轻量的 `gdbserver`：

```text
开发容器 (Host)                                   QEMU 靶机 (Target)
┌───────────────────────────┐                    ┌───────────────────────────┐
│ 源码 sensor_stats.c        │                    │ 无源码，只运行程序          │
│ 带调试符号的 sensor_stats   │                    │                           │
│ gdb ./sensor_stats        │                    │ gdbserver :1234           │
│ (gdb) target remote       │ ── TCP 127.0.0.1 ──►│   ./sensor_stats          │
│       127.0.0.1:1234      │    :1234 -> :1234  │   (暂停在程序入口等待连接) │
└───────────────────────────┘                    └───────────────────────────┘
```

`lab-vm up` 已经自动把容器的 `127.0.0.1:1234` 转发到靶机的 `1234` 端口，所以两边可以直接通过 TCP 通信。

---

## 3. 分步远程调试

需要打开 **两个开发容器终端**：**终端 A** 用来登录靶机启动 `gdbserver`，**终端 B** 留在开发容器里跑 `gdb`。

### 第一步（终端 A）：在靶机用 `gdbserver` 启动程序

```bash
lab-vm ssh
cd /mnt/lab/labs/00-qemu-lab/04-remote-gdb
gdbserver :1234 ./sensor_stats
```

输出：

```text
Process /mnt/lab/labs/00-qemu-lab/04-remote-gdb/sensor_stats created; pid = 355
Listening on port 1234
```

此时靶机上的 `sensor_stats` 已经创建好并 **暂停在入口处**，等待宿主机 GDB 接入。

### 第二步（终端 B）：在开发容器启动 GDB 并远程连接

在 **终端 B（留在 Host 容器，不要 `lab-vm ssh`**）执行：

```bash
cd labs/00-qemu-lab/04-remote-gdb
gdb ./sensor_stats
```

进入 `(gdb)` 提示符后，连接靶机：

```gdb
(gdb) target remote 127.0.0.1:1234
```

你会看到 GDB 从靶机读取动态库信息并停在加载器入口：

```text
Remote debugging using 127.0.0.1:1234
Reading /lib64/ld-linux-x86-64.so.2 from remote target...
0x00007ffff7fe4b70 in ?? () from target:/lib64/ld-linux-x86-64.so.2
```

> 注：屏幕中可能出现 `warning: File transfers from remote targets can be slow`，这是 GDB 在读取靶机系统动态库符号时的正常提示，忽略即可。与此同时，**终端 A** 会打印一行 `Remote debugging from host 10.0.2.2, port ...`，说明连接已经建立。

### 第三步（终端 B）：设断点并检查中间变量

> ⚠️ 远程调试与本地调试有一个关键区别：**不能用 `run`**（程序已经由 `gdbserver` 启动好了），要用 **`continue`（简写 `c`）** 让它继续运行到断点！

```gdb
(gdb) break calc_average
(gdb) continue
```

程序停在 `calc_average` 函数入口（第 30 行）：

```text
Breakpoint 1, calc_average (raw=0x7fffffffeb10, raw_n=6) at sensor_stats.c:30
30	static int calc_average(const int *raw, int raw_n) {
```

连续执行两次 `next`（简写 `n`），越过 `filter_valid()` 调用：

```gdb
(gdb) next
32	    int valid_n = filter_valid(raw, raw_n, valid);
(gdb) next
34	    int sum = 0;
```

现在打印过滤后的结果 `valid_n`、数组 `valid` 的前 4 个元素，以及原始长度 `raw_n`：

```gdb
(gdb) print valid_n
$1 = 3
(gdb) print valid[0]@4
$2 = {80, 100, 60, 32767}
(gdb) print raw_n
$3 = 6
```

**第一个 Bug 已经暴露了**：

- 输入里有 4 个合法值 `{80, 100, 0, 60}`，但 `valid_n` 只有 **`3`**；
- `valid[0]@4` 显示有效数组里只有 `{80, 100, 60}`，合法读数 `0` 被吞掉了（第 4 个元素 `32767` 是栈上未初始化的随机值）。

先别急着退出，在 `return` 语句（第 39 行）再设一个断点，看看除法是怎么算的：

```gdb
(gdb) break 39
(gdb) continue
```

停在第 39 行后查看 `sum`：

```text
Breakpoint 2, calc_average (raw=0x7fffffffeb10, raw_n=6) at sensor_stats.c:39
39	    return sum / raw_n;
```

```gdb
(gdb) print sum
$4 = 240
```

**第二个 Bug 也抓住了**：

- `sum` 是 `240`；
- 第 39 行写成了 `sum / raw_n`（`240 / 6 = 40`），而不是 `sum / valid_n`！

让程序跑完并退出 GDB：

```gdb
(gdb) continue
(gdb) quit
```

此时 **终端 A** 的 `gdbserver` 也会随着程序退出而自动结束。

---

## 4. 在宿主机修复、重编并在靶机验证

用 `nl -ba sensor_stats.c` 或在 VS Code 中打开 `sensor_stats.c`，可以看到两处问题：

1. `filter_valid()` 中的 `if (raw[i] > 0)` 漏掉了 `0`，应改为 **`if (raw[i] >= 0)`**；
2. `calc_average()` 中的 `return sum / raw_n;` 除数不对，应改为 **`return valid_n > 0 ? sum / valid_n : 0;`**。

在 **开发容器（Host）** 修改 `sensor_stats.c` 后，重新编译并直接在靶机运行：

```bash
make
lab-vm exec "cd /mnt/lab/labs/00-qemu-lab/04-remote-gdb && ./sensor_stats"
```

预期输出：

```text
Input count    : 6
Expected avg   : 60 (valid values: 80, 100, 0, 60)
Calculated avg : 60
RESULT: PASS!
```

> 练习结束后，如果想恢复成未修复的原始题目代码，在容器内执行 `git checkout -- sensor_stats.c` 即可。

---

## 5. 📝 本节命令小结

| 命令                             | 执行位置  | 作用                                        |
| -------------------------------- | --------- | ------------------------------------------- |
| `gdbserver :1234 ./程序`       | QEMU 靶机 | 在靶机监听 `1234` 端口并拉起待调试程序    |
| `gdb ./程序`                   | Host 容器 | 用本地带调试符号的二进制启动 GDB            |
| `target remote 127.0.0.1:1234` | Host GDB  | 连接到靶机 `gdbserver`                    |
| `break 函数名 / 行号`          | Host GDB  | 设置断点                                    |
| `continue` (`c`)             | Host GDB  | 远程调试启动/继续执行（替代本地的 `run`） |
| `next` (`n`)                 | Host GDB  | 单步跳过当前行                              |
| `print valid[0]@4`             | Host GDB  | 打印数组从索引 0 开始的连续 4 个元素        |

---

## 6. 🧪 动手试试看

1. 如果在远程调试中对 `filter_valid` 设断点并单步跟踪（`step` / `next`），观察 `i = 3`（即 `raw[3] == 0`）时程序是如何跳过 `if` 分支的。
2. 尝试把 `readings` 全部改成 `-1`（`{-1, -1, -1}`），如果不做 `valid_n > 0` 判断，程序在靶机上会触发什么异常？用远程 GDB 捕获它。
3. 思考：为什么在 Host 端执行 `gdb ./sensor_stats` 时，Host 和 Target 上的二进制必须完全一致？如果 Host 改完代码忘了 `make` 就连 Target 会发生什么？

---

## 7. 🚧 常见错误

| 现象                                                                            | 原因                                   | 解决方法                                                    |
| ------------------------------------------------------------------------------- | -------------------------------------- | ----------------------------------------------------------- |
| `127.0.0.1:1234: Connection refused` 或 `Connection timed out`              | 靶机里还没启动 `gdbserver :1234 ...` | 先在终端 A（靶机内）运行 `gdbserver :1234 ./sensor_stats` |
| 在 `(gdb)` 里输入 `run` 报错 `The "remote" target does not support "run"` | 远程模式下进程已由 `gdbserver` 创建  | 改用 `continue`（`c`）运行到断点                        |
| 断点行号对不上源码                                                              | 改完源码后忘了重新 `make`            | 在 Host 容器重新执行 `make` 后再启动 `gdbserver`        |

---

## 下一步

至此你已经熟练掌握 `x86_64` 靶机的全部日常工作流。最后一节进入 [实验 05：ARM64 交叉编译与设备树初探](../05-arm64-dtb-preview/)，认识本环境的跨架构与硬件描述能力。
