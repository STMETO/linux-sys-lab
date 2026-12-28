# 实验 08：`gdbserver` 远程调试与 ARM64 跨架构配置

> **目标**：理解 `gdb` + `gdbserver` 双端分离架构与底层 RSP（Remote Serial Protocol）通信机制；在 `lab-vm` 靶机上对 **彻底剥离符号（`strip`）的程序** 分别完成“从头启动远程调试”与“`--attach` 在线附着热调 + 无损 `detach`”；掌握跨架构调试 ARM64 程序时 `gdb-multiarch`、AAPCS64 寄存器约定以及 `set sysroot` / `set solib-search-path` 的完整工程配置。
>
> **预计耗时**：45 ~ 60 分钟
>
> **运行环境**：`Host 开发容器 + lab-vm QEMU 靶机`
>
> **前置实验**：[实验 07：汇编级调试、`-O2` 优化陷阱与 `.gdbinit` 效率配置](../07-asm-optimization-and-gdbinit/)、[模块 00 实验 04：远程 GDB 初体验](../../00-qemu-lab/04-remote-gdb/)

---

## 一、双端架构、编译产物与实验代码速览

### 1.1 为什么嵌入式开发板与生产环境离不开 `gdbserver`？

在 [模块 00 实验 04](../../00-qemu-lab/04-remote-gdb/) 中我们初步体验过远程连接，当时靶机直接运行的是带 `-g` 的完整程序。但到了真实的嵌入式开发板（如泰山派 RK3566、工业网关）或受限生产容器里，往往面临三个现实限制：

1. **装不下完整 GDB**：完整 `gdb` 连同 Python 等依赖动辄几十 MB，而轻量代理 **`gdbserver`** 只有几百 KB；
2. **放不下庞大的调试符号**：部署到设备上的永远是 `strip --strip-all` 瘦身后的发布版，源码和带 `-g` 的完整二进制只留在开发者的电脑（Host）上；
3. **CPU 架构不同**：你的开发电脑是 `x86-64`，而目标板是 `ARM64 (aarch64)`。

**双端分离（Host GDB + Target `gdbserver`）** 正是为了解决这三件事而生：

```mermaid
flowchart LR
    subgraph HOST["Host 开发机（算力强、存源码与符号）"]
        SRC["C 源码 + 带 -g 完整二进制"] --> HGDB["gdb / gdb-multiarch（解析 DWARF 符号）"]
    end

    subgraph TARGET["Target 靶机 / 开发板（资源受限）"]
        GSRV["gdbserver（轻量 ptrace 代理）"] -->|"读写寄存器与内存 / 插 0xcc"| APP["strip 后的瘦身程序"]
    end

    HGDB <-->|"TCP 网络或串口（RSP 协议报文）"| GSRV

    style SRC fill:#dcfce7,stroke:#16a34a,color:#14532d
    style HGDB fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style GSRV fill:#fef3c7,stroke:#d97706,color:#78350f
    style APP fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

两端的分工非常明确：
- **靶机 `gdbserver`**：**完全不需要懂源码和 DWARF 调试信息**，只负责用 `ptrace()` 暂停/恢复目标进程、读写内存与寄存器，并把结果打包发回 Host；
- **开发机 `gdb` / `gdb-multiarch`**：手里拿着源码和未剥离的完整二进制（或 `.debug` 文件），把你的 `break process_telemetry`、`print *pkt` 翻译成具体的内存地址请求发给 `gdbserver`。

### 1.2 编译 4 个产物并看懂实验代码

先在 Host 开发容器中执行 `make`：

```bash
cd /home/debug-learning-lab/labs/03-gdb/08-remote-gdbserver-and-arm64
make
ls -lh gateway_x86 gateway_x86_strip gateway_arm64 gateway_arm64_strip
```

[Makefile](Makefile) 一次生成了 4 个文件：

| 文件 | 编译工具与参数 | 存放位置与用途 |
|---|---|---|
| `gateway_x86`（20K） | `gcc -g -O0` | **留存 Host**：带完整符号，供第 2、3 节 Host GDB 加载 |
| `gateway_x86_strip`（15K） | `strip --strip-all` | **放入 `lab-vm` 靶机运行**：无任何符号表与调试信息 |
| `gateway_arm64`（17K） | `aarch64-linux-gnu-gcc -g -O0` | **留存 Host**：供第 4 节 `gdb-multiarch` 跨架构分析 |
| `gateway_arm64_strip`（10K） | `aarch64-linux-gnu-strip` | 模拟部署到 ARM64 开发板（如 RK3566）的瘦身固件 |

再快速浏览 [gateway_agent.c](gateway_agent.c) 的结构与关键行号：

```c
// ① 遥测数据包结构体（共 12 字节：偏移 +0、+4、+8 各一个 4 字节 int）
 6  typedef struct {
 7      int sensor_id;     // +0: 传感器编号
 8      int raw_temp;      // +4: 原始温度
 9      int calibrated;    // +8: 校准结果
10  } TelemetryPacket;

// ② 全局校准参数（第 3 节会通过远程 attach 在线热改 g_gain）
13  static int g_gain = 2;
14  static int g_offset = -5;
15  static int g_sent_count = 0;

// ③ 核心计算函数：calibrated = raw_temp * gain + offset
18  int process_telemetry(TelemetryPacket *pkt, int gain, int offset) {
20      int scaled = pkt->raw_temp * gain;       // 远程断点将精准停在这一行
21      pkt->calibrated = scaled + offset;
22      g_sent_count++;
23      return pkt->calibrated;
24  }

// ④ main() 支持两种运行模式：
//    - ./gateway_x86_strip daemon（第 29 ~ 45 行）：每秒循环上报 1 次（共 30 次），供 --attach 在线附着
//    - ./gateway_x86_strip       （第 48 ~ 58 行）：连续处理 {20, 28, 36} 三帧后退出，供从头启动调试
```

---

## 二、实战一：靶机跑 `strip` 瘦身版，Host 远程源码级调试与 RSP 揭秘

先确认 `lab-vm` 靶机正常运行（注意 `GDB : 127.0.0.1:1234` 表示容器本地 `127.0.0.1:1234` 已转发到靶机的 `1234` 端口；若未运行请先执行 `lab-vm up`）：

```bash
lab-vm status
```

本节需要 **两个终端窗口**（终端 A 登录靶机，终端 B 留在 Host 开发容器）。

### 2.1 第一步：靶机启动 `gdbserver`，Host 执行 `target remote`

在 **终端 A（登录 `lab-vm` 靶机）** 中启动 `gdbserver`，注意我们运行的是 **彻底剥离了符号的 `gateway_x86_strip`**：

```bash
# 终端 A：进入靶机并拉起无符号程序，监听 1234 端口
lab-vm ssh
cd /mnt/lab/labs/03-gdb/08-remote-gdbserver-and-arm64
gdbserver :1234 ./gateway_x86_strip
```

靶机立刻打印两行并暂停等待 Host 接入：

```text
Process /mnt/lab/labs/03-gdb/08-remote-gdbserver-and-arm64/gateway_x86_strip created; pid = 6174
Listening on port 1234
```

切到 **终端 B（Host 开发容器）**，用本地 **带完整调试符号的 `gateway_x86`** 启动 GDB 并连接 `127.0.0.1:1234`：

```bash
# 终端 B（Host 容器）
cd /home/debug-learning-lab/labs/03-gdb/08-remote-gdbserver-and-arm64
gdb -q ./gateway_x86
```

```text
(gdb) target remote 127.0.0.1:1234
Remote debugging using 127.0.0.1:1234
Reading /lib64/ld-linux-x86-64.so.2 from remote target...
warning: File transfers from remote targets can be slow. Use "set sysroot" to access files locally instead.
...
0x00007ffff7fe4b70 in ?? () from target:/lib64/ld-linux-x86-64.so.2
```

逐项读懂连接成功瞬间的三处重要输出：
1. **终端 A 同步打出 `Remote debugging from host 10.0.2.2, port ...`**：`10.0.2.2` 是 QEMU 用户态网络里宿主机的网关地址，代表 TCP 调试通道已握手成功；
2. **`0x00007ffff7fe4b70 in ?? () from target:/lib64/ld-linux-x86-64.so.2`**：为什么刚连上停在动态加载器 `ld.so` 里面而不是 `main()`？因为靶机上的 `gdbserver` 已经把进程创建出来了，并停在用户态第一条指令处等你设断点——**因此远程连接后绝不是敲 `run`，而是设好断点后敲 `continue`！**
3. **`Reading ... from remote target` 与 `target:` 前缀**：因为还没配置本地 `sysroot`，Host GDB 正通过网络直接从靶机拉取动态链接器和 `libc.so.6` 以核对共享库符号（第 4.3 节会讲如何用 `set sysroot` 省掉这步网络传输）。

> **扩展贴士**：如果在某些场景下你确实希望从 Host GDB 端多次重启（`run`）靶机程序或动态切换要跑的程序，可以在靶机改用多进程模式 `gdbserver --multi :1234` 启动，并在 Host 端改用 `target extended-remote 127.0.0.1:1234` 连接。

### 2.2 第二步：源码级断点单步 + 亲眼看一次 RSP 协议报文

尽管靶机跑的是没有任何符号的 `gateway_x86_strip`，我们在 **终端 B（Host GDB）** 里照样可以按函数名设断点、看结构体、单步执行，并且临时打开 **`set debug remote 1`** 偷看一眼两端在网线里到底发了什么：

```text
(gdb) break process_telemetry
Breakpoint 1 at 0x5555555551fb: file gateway_agent.c, line 20.

(gdb) continue
Breakpoint 1, process_telemetry (pkt=0x7fffffffeae0, gain=2, offset=-5) at gateway_agent.c:20
20	    int scaled = pkt->raw_temp * gain;

(gdb) print *pkt
$1 = {sensor_id = 1, raw_temp = 20, calibrated = 0}

(gdb) next
21	    pkt->calibrated = scaled + offset;
(gdb) next
22	    g_sent_count++;

(gdb) set debug remote 1
(gdb) print pkt->calibrated
[remote] Sending packet: $m7fffffffeae8,4#31
[remote] Packet received: 23000000
$2 = 35
(gdb) set debug remote 0
```

停下来细看刚才抓到的这两行 **RSP（Remote Serial Protocol）原始报文**，整个远程调试的黑盒瞬间变成透明玻璃：

```mermaid
sequenceDiagram
    participant HGDB as Host GDB（拿着 DWARF 符号）
    participant GSRV as 靶机 gdbserver（拿着 ptrace）

    Note over HGDB: 查本地 DWARF：calibrated 在 pkt(+8)，占 4 字节
    HGDB->>GSRV: 发送 $m7fffffffeae8,4#31（读 0x7fffffffeae8 起 4 字节）
    Note over GSRV: ptrace 读取靶机进程内存
    GSRV-->>HGDB: 返回 23000000（原始小端十六进制字节）
    Note over HGDB: 按小端 int 解析 0x00000023 = 35，打印 $2 = 35
```

- **`$m7fffffffeae8,4#31`**：`$` 开头，`m` 代表 **读内存（memory read）**；Host GDB 查本地调试信息算出 `pkt` 首地址 `0x7fffffffeae0` 加上 `calibrated` 偏移 `+8` 等于 `7fffffffeae8`，请求读取 `,4` 个字节，`#31` 是两字节校验和（同理，设软件断点发的是 `$Z0,地址,长度` 报文，读寄存器发的是 `$g` 报文）；
- **`23000000`**：靶机 `gdbserver` 根本不知道什么叫 `TelemetryPacket`，只管把那 4 个字节 `0x23 0x00 0x00 0x00` 原样发回来；Host GDB 按小端序拼成 `0x00000023`，换算成十进制打印出 **`$2 = 35`**（正好是 `20 * 2 - 5 = 35`）！

删掉断点放行程序跑完：

```text
(gdb) delete
(gdb) continue
[Inferior 1 (process 6174) exited normally]
(gdb) quit
```

切回 **终端 A（靶机）**，可以看到靶机终端打印出了 3 帧计算结果，同时 `gdbserver` 显示 `Child exited with status 0` 自动退出。

---

## 三、实战二：`gdbserver --attach` 在线附着与无损热调

如果目标设备上的守护进程已经在后台跑了很久，不想重启它，只想临时远程挂上去看调用栈、查状态甚至动态调个参数，就用 **`gdbserver --attach :1234 <PID>`**。

### 3.1 靶机后台启动服务并用 `--attach` 挂接

在 **终端 A（`lab-vm` 靶机）** 中把剥离版程序以 `daemon` 模式放到后台运行，再用 `gdbserver --attach` 附着上去：

```bash
# 终端 A（lab-vm 靶机内）
./gateway_x86_strip daemon > /tmp/daemon.log 2>&1 &
DPID=$!
sleep 1
cat /tmp/daemon.log

# 附着到正在运行的守护进程并监听 1234 端口
gdbserver --attach :1234 "$DPID"
```

靶机输出：

```text
[daemon] pid=6181 started (gain=2, offset=-5)
[daemon] seq=1 id=101 raw=25 gain=2 -> calibrated=45 (total=1)
Attached; pid = 6181
Listening on port 1234
```

### 3.2 Host 远程查看调用栈、在线修改 `g_gain` 并安全 `detach`

在 **终端 B（Host 容器）** 中连接上去，检查现场后把全局增益 `g_gain` 从 `2` 动态改成 `3`，然后用 **`detach`** 无损放行：

```bash
# 终端 B（Host 容器）
gdb -q ./gateway_x86
```

```text
(gdb) target remote 127.0.0.1:1234
...
0x000072f2b2c00503 in clock_nanosleep () from target:/lib/x86_64-linux-gnu/libc.so.6

(gdb) bt
#0  0x000072f2b2c00503 in clock_nanosleep () from target:/lib/x86_64-linux-gnu/libc.so.6
#1  0x000072f2b2c04e53 in nanosleep () from target:/lib/x86_64-linux-gnu/libc.so.6
#2  0x000072f2b2c04d8a in sleep () from target:/lib/x86_64-linux-gnu/libc.so.6
#3  0x00005fdcb227036a in main (argc=2, argv=0x7ffc941f3c88) at gateway_agent.c:42

(gdb) print g_sent_count
$1 = 1
(gdb) print g_gain
$2 = 2

(gdb) set var g_gain = 3
(gdb) detach
Ending remote debugging.
[Inferior 1 (process 6181) detached]
(gdb) quit
```

切回 **终端 A（`lab-vm` 靶机）**，你会看到 `gdbserver` 打印 `Detaching from process 6181` 并自动退出，而后台守护进程毫发无损继续运行！查看靶机上的 `/tmp/daemon.log`：

```bash
# 终端 A（lab-vm 靶机内）：查看热调生效后的日志，随后清理演示进程
sleep 2
cat /tmp/daemon.log
kill -TERM "$DPID"
rm -f /tmp/daemon.log
exit
```

输出：

```text
[daemon] pid=6181 started (gain=2, offset=-5)
[daemon] seq=1 id=101 raw=25 gain=2 -> calibrated=45 (total=1)
[daemon] seq=2 id=102 raw=25 gain=3 -> calibrated=70 (total=2)
[daemon] seq=3 id=103 raw=25 gain=3 -> calibrated=70 (total=3)
```

从 `seq=2` 开始，`gain` 已经实时变成了 `3`，输出值从 `45` 变成了 `25 * 3 - 5 = 70`！

> **远程附着切记用 `detach`**：附着线上进程后，如果直接敲 `kill` 或在未 `detach` 时强杀 `gdbserver`，可能会导致被附着进程异常终止；敲 `detach` 才会通知 `gdbserver` 干净卸载所有断点并恢复原进程自由运行。

---

## 四、实战三：ARM64 跨架构调试（`gdb-multiarch` 与 `set sysroot`）

前面两节 Host 和 `lab-vm` 都是 `x86-64` 架构。现在切换到嵌入式开发最常见的场景：**Host 是 `x86-64` 电脑，目标板是 `ARM64`（如泰山派 RK3566、树莓派 4/5、车载 SoC）**。

### 4.1 为什么不能用普通 `gdb` 打开 ARM64 程序？

直接在 Host 容器里拿默认的 `gdb` 打开刚才交叉编译出来的 `gateway_arm64`，看看会发生什么：

```bash
gdb -q -batch -ex "show architecture" -ex "disassemble /s process_telemetry" ./gateway_arm64
```

节选输出：

```text
The target architecture is set to "auto" (currently "i386").
Dump of assembler code for function process_telemetry:
19	{
   0x00000994 <+0>:	incl   0x7e0d100(%ebx)
   0x0000099a <+6>:	add    %bh,%cl
   ...
24	}
   0x000009f4 <+96>:	rolb   $0x5f,(%ebx)
   0x000009f7 <+99>:	(bad)
```

原因一目了然：系统默认 `gdb` 只编译了 x86 架构解码器，不认识 `ARM aarch64` 的 ELF 文件，于是错误回退成了 `i386`，硬把 4 字节定长的 ARM64 机器码按变长 x86 指令胡乱拆解，满屏乱码甚至出现 `(bad)`！

跨架构调试必须使用内置了全架构解码器的 **`gdb-multiarch`**：

```bash
gdb-multiarch -q ./gateway_arm64
```

```text
(gdb) show architecture
The target architecture is set to "auto" (currently "aarch64").

(gdb) disassemble /s process_telemetry
Dump of assembler code for function process_telemetry:
gateway_agent.c:
19	{
   0x0000000000000994 <+0>:	sub	sp, sp, #0x20
   0x0000000000000998 <+4>:	str	x0, [sp, #8]
   0x000000000000099c <+8>:	str	w1, [sp, #4]
   0x00000000000009a0 <+12>:	str	w2, [sp]
20	    int scaled = pkt->raw_temp * gain;
   0x00000000000009a4 <+16>:	ldr	x0, [sp, #8]
   0x00000000000009a8 <+20>:	ldr	w0, [x0, #4]
   0x00000000000009ac <+24>:	ldr	w1, [sp, #4]
   0x00000000000009b0 <+28>:	mul	w0, w1, w0
   0x00000000000009b4 <+32>:	str	w0, [sp, #28]
...
23	    return pkt->calibrated;
   0x00000000000009e8 <+84>:	ldr	x0, [sp, #8]
   0x00000000000009ec <+88>:	ldr	w0, [x0, #8]
24	}
   0x00000000000009f0 <+92>:	add	sp, sp, #0x20
   0x00000000000009f4 <+96>:	ret
```

### 4.2 一张表打通 `x86-64` 与 `ARM64` 底层调试差异

结合实验 07 学过的调用约定，把上面这段清爽的 ARM64 汇编和 `x86-64` 做一次完整对照：

| 调试要素 | Linux `x86-64`（System V ABI） | Linux `ARM64 / aarch64`（AAPCS64） |
|---|---|---|
| 指令长度 | 变长（1 ~ 15 字节） | **固定 4 字节**（注意上面偏移依次是 `+0, +4, +8, +12`） |
| 整数 / 指针传参寄存器 | 前 6 个：`RDI, RSI, RDX, RCX, R8, R9` | 前 8 个：**`X0 ~ X7`**（64 位） / **`W0 ~ W7`**（低 32 位） |
| 整数返回值寄存器 | `RAX` / `EAX` | **`X0` / `W0`** |
| 当前指令指针 | `RIP`（或通用别名 `$pc`） | **`PC`**（同样可用 `$pc`） |
| 栈顶与帧指针 | `RSP` / `RBP` | **`SP`** / **`X29 (FP)`** |
| 调用指令与返回地址 | `call` 直接将返回地址压入栈内存 | `bl` 将返回地址存入 **链接寄存器 `X30 (LR)`** |
| 软件断点陷阱指令 | 1 字节 `int3`（`0xcc`） | 4 字节 **`brk #0`** |

对照这张表再回头看刚才 `process_telemetry(TelemetryPacket *pkt, int gain, int offset)` 的开头 4 条 ARM64 指令，一眼就能读懂：
- `<+0> sub sp, sp, #0x20`：栈顶 `sp` 向下开辟 32 字节栈空间；
- `<+4> str x0, [sp, #8]`：第 1 参数 `pkt` 是 64 位指针，通过 **`x0`** 传入并保存到栈；
- `<+8> str w1, [sp, #4]` 与 `<+12> str w2, [sp]`：第 2、3 参数 `gain`、`offset` 是 32 位 `int`，分别通过 **`w1`**、**`w2`** 传入；
- `<+88> ldr w0, [x0, #8]` + `<+96> ret`：把 `pkt->calibrated`（偏移 `+8`）读进返回值寄存器 **`w0`** 后返回。

### 4.3 彻底搞懂 `set sysroot` 与 `set solib-search-path`

还记得第 2.1 节连接靶机时 GDB 弹出的那句提示吗？
`warning: File transfers from remote targets can be slow. Use "set sysroot" to access files locally instead.`

在跨架构远程调试真实 ARM64 开发板（或离线分析 ARM64 Core Dump）时，**`set sysroot`** 更是必配项：

```mermaid
flowchart TD
    BOARD["ARM64 开发板（如 RK3566，IP 192.168.1.50）"] -->|"运行 /lib/libc.so.6 与 strip 程序"| GSRV["板端 gdbserver :1234"]
    GSRV <-->|"仅传极小的寄存器与断点 RSP 报文"| MULTI["Host 端 gdb-multiarch"]
    SYS["Host 本地交叉编译库目录（如 /usr/aarch64-linux-gnu 或 SDK sysroot）"] -->|"set sysroot：本地秒读匹配的 ARM64 libc.so.6"| MULTI
    SOLIB["项目自编第三方 ARM64 动态库目录"] -->|"set solib-search-path：补充搜索自定义 .so"| MULTI

    style BOARD fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style GSRV fill:#fef3c7,stroke:#d97706,color:#78350f
    style MULTI fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style SYS fill:#dcfce7,stroke:#16a34a,color:#14532d
    style SOLIB fill:#f3e8ff,stroke:#9333ea,color:#581c87
```

这两条配置各自解决什么问题：

1. **`set sysroot <本地目标根文件系统路径>`**：
   当板端程序加载 `/lib/ld-linux-aarch64.so.1` 和 `/lib/libc.so.6` 时，GDB 不再误去读宿主机 `/` 下的 x86 库，也不用通过慢速网络/串口从板子上把几 MB 的动态库拉过来，而是直接去 `<sysroot>/lib/...` 秒级读取本地匹配的 ARM64 系统库（在本容器里即 `/usr/aarch64-linux-gnu`；在泰山派 Buildroot/Yocto SDK 里则是 SDK 里的 `sysroot` 目录）。
2. **`set solib-search-path <目录1>:<目录2>`**：
   如果你自己还交叉编译了业务动态库（如 `libcodec.so`，并没有放进系统 `sysroot` 目录里），用这条命令告诉 GDB 去哪里找它们的带符号版本。

在 `gdb-multiarch` 中验证 `set sysroot`：

```text
(gdb) set sysroot /usr/aarch64-linux-gnu
(gdb) show sysroot
The current system root is "/usr/aarch64-linux-gnu".
(gdb) quit
```

以后你在调试真实的泰山派 RK3566 等 ARM64 开发板时，只需把下面 5 行保存为项目里的 `arm64-remote.gdb`，一条命令 `gdb-multiarch -q -x arm64-remote.gdb ./gateway_arm64` 即可直接开调：

```gdb
# 真实 ARM64 开发板远程调试启动模板（按实际环境替换路径与开发板 IP）
set pagination off
set print pretty on
set sysroot /usr/aarch64-linux-gnu
# set solib-search-path ./build_arm64/lib
target remote 192.168.1.50:1234
```

---

## 五、高频命令速查、常见排错与动手练习

### 5.1 本节高频命令速查

| 命令 | 执行端 | 作用 |
|---|---|---|
| `gdbserver :1234 ./app_strip [args]` | 靶机 / 开发板 | 从头拉起程序并监听 `1234` 端口等待远程 GDB 连接 |
| `gdbserver --attach :1234 <PID>` | 靶机 / 开发板 | 在线附着到靶机上正在运行的进程 |
| `gdbserver --multi :1234` | 靶机 / 开发板 | 多进程服务模式（配合 Host `target extended-remote` 支持多次 `run`） |
| `target remote <IP>:<端口>` | Host GDB | 连接到远端 `gdbserver`（连上后用 `continue` 而不是 `run`） |
| `set debug remote 1` / `0` | Host GDB | 开启 / 关闭底层 RSP 协议收发报文日志 |
| `gdb-multiarch ./app_arm64` | Host 容器 | 使用多架构 GDB 调试 ARM64 等非本机架构程序 |
| `show architecture` | Host GDB | 确认当前 GDB 识别的目标 CPU 架构（如 `aarch64`） |
| `set sysroot <目录>` | Host GDB | 指定目标板根文件系统镜像目录，本地高速加载匹配系统库符号 |
| `set solib-search-path <目录>` | Host GDB | 指定自定义第三方动态库的本地符号搜索路径 |

### 5.2 远程与跨架构调试常见报错排查

| 现象 / 报错 | 原因 | 解决方式 |
|---|---|---|
| `Connection refused` 或刚连上就 `Connection reset by peer` | 靶机尚未启动 `gdbserver`，或端口已被旧 `gdbserver` 占用 | 登录靶机检查 `ps aux \| grep gdbserver`，启动后再连 |
| `The "remote" target does not support "run"` | `target remote` 模式下进程已由 `gdbserver` 创建就绪 | 设好断点后直接敲 **`continue`**（或改用 `--multi` + `target extended-remote`） |
| 断点行号错位、变量值明显荒谬 | Host 上的带符号程序与靶机运行的 `strip` 程序不是同一次编译产物 | 重新执行 `make`，确保两端二进制来自同一次构建（核对 `readelf -n` Build ID） |
| 反汇编出现 `(bad)` 或满屏错误指令 | 用了默认 x86 `gdb` 打开 ARM64 程序 | 改用 **`gdb-multiarch`** 并检查 `show architecture` |

### 5.3 动手练习

1. **观察软件断点的 RSP `$Z0` 报文**：按第 2 节连上靶机 `gdbserver` 后，先执行 `set debug remote 1`，再执行 `break process_telemetry` 和 `continue`，观察 Host GDB 是在哪个时刻把 `$Z0,5555555551fb,1`（请求在目标地址写入 1 字节断点）发给 `gdbserver` 的——印证实验 01 学过的“恢复运行前才真正插入断点”！
2. **体验 `--multi` + `target extended-remote` 远程多次重跑**：在靶机运行 `gdbserver --multi :1234`，在 Host 启动 `gdb -q ./gateway_x86`，依次执行：
   - `target extended-remote 127.0.0.1:1234`
   - `set remote exec-file /mnt/lab/labs/03-gdb/08-remote-gdbserver-and-arm64/gateway_x86_strip`
   - `break process_telemetry` → **`run`**（体验在 `extended-remote` 下直接用 `run` 反复重跑远程程序！练完在 Host 输入 `monitor exit` 关闭远端 `gdbserver`）。
3. **对比 ARM64 在 `-O0` 与 `-O2` 下的汇编**：手动执行 `aarch64-linux-gnu-gcc -Wall -Wextra -g -O2 gateway_agent.c -o gateway_arm64_o2`，用 `gdb-multiarch` 查看 `disassemble /s process_telemetry`，看看 `-O2` 下 ARM64 是否也像实验 07 的 x86-64 一样完全省掉了 `sub sp` 栈帧读写，直接用 `x0`、`w1`、`w2` 算完返回 `w0`（练完删除 `gateway_arm64_o2`）。
4. **核对跨架构二进制的 Build ID 配对**：分别用 `readelf -n gateway_arm64` 与 `readelf -n gateway_arm64_strip` 检查两者的 Build ID 是否完全一致。

---

## 模块完结

恭喜你完整走完了 **模块 03 · GDB 源码级与远程调试** 的全部 8 个实验！从单步断点、`int3` 陷阱、调用栈帧、裸内存小端序、条件断点与硬件观察点、跨机 Core Dump 事后破案、多线程 AB-BA 死锁、`-O2` 汇编寄存器排障，一直打通到 `gdbserver` 双端 RSP 远程调试与 ARM64 跨架构配置，你已经具备了一套完整的 Linux C / 嵌入式系统级调试基本功。

返回模块首页：[03 - GDB 源码级与远程调试](../README.md)
