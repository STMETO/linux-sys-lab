# 实验 04：动态加载器搜索路径、`RPATH` / `RUNPATH` 与 `SONAME` 版本管理

> **目标**：从“编译链接成功、运行却报找不到 `.so`”这一经典现场出发，按“找哪个名字（`SONAME`） → 去哪里找（`ld.so` 搜索规则） → 如何跨机部署（`$ORIGIN`） → 如何排障修复（四件套） → 与 GOT / PLT 串联”的顺序，彻底打通 Linux 动态库的定位与版本管理机制。
>
> **预计耗时**：50 ~ 75 分钟（含构建对照、版本切换、路径透视与 `patchelf` 实操）
>
> **前置实验**：[实验 03：亲手打造动态库 `.so`](../03-shared-lib-and-pic/)

---

## 一、先找准坐标：本实验到底在解决什么问题？

先用一张表把本模块前三个实验串起来，看清本节所处的位置：

| 学习阶段 | 核心问题 |
|---|---|
| [实验 01：ELF 文件解剖](../01-elf-anatomy/) | 程序和动态库内部按什么结构组织、如何加载到内存 |
| [实验 02：符号表与重定位](../02-symbols-and-relocation/) | 跨文件调用时，指令中的跳转地址是怎么算出来的 |
| [实验 03：动态库与 GOT / PLT](../03-shared-lib-and-pic/) | 动态库加载到任意内存地址后，如何靠 PIC / GOT / PLT 正常访问变量和函数 |
| **本实验（实验 04）** | **动态库文件本身在磁盘上怎么被找到？多个版本并存时怎么决定加载哪一个？** |

前面一直在研究“动态库进内存之后”的事情，而本实验专门回答动态库进内存之前的两个前置问题：

1. **找什么名字？** —— 由 `DT_SONAME` 与 `DT_NEEDED` 决定。
2. **去哪些目录找？** —— 由 `ld.so` 搜索规则、`RPATH` / `RUNPATH` 与 `$ORIGIN` 决定。

下面先动手把实验工程编出来，用一个必然报错的程序引出整条主线。

---

## 二、为什么编译成功了，运行却失败了？

进入本实验目录并执行构建：

```bash
cd /home/debug-learning-lab/labs/02-elf-and-linking/04-loader-rpath-and-soname
make
```

[Makefile](Makefile) 会在当前目录下生成一套贴近真实发布的 `deploy/` 目录（包含 4 个对照程序与多个版本的 `libcodec` 动态库，源码见 [codec.h](codec.h)、[codec_v1_0.c](codec_v1_0.c)、[main.c](main.c)）：

```text
deploy/
├── bin/
│   ├── app_broken          # 只传 -L 和 -l，未写运行期路径（复现启动失败）
│   ├── app_runpath         # 写入现代默认 DT_RUNPATH = [$ORIGIN/../lib]
│   ├── app_rpath           # 写入旧式 DT_RPATH   = [$ORIGIN/../lib]
│   └── app_v2              # 链接 ABI v2 大版本的程序（依赖 libcodec.so.2）
├── lib/
│   ├── libcodec.so.1.0.0   # v1.0.0 真实库文件
│   ├── libcodec.so.1 -> libcodec.so.1.0.0
│   ├── libcodec.so   -> libcodec.so.1
│   ├── libcodec.so.1.1.0   # 预编译的兼容升级版 v1.1.0（暂未切换软链接）
│   ├── libcodec.so.2.0.0   # 破坏性大版本 v2.0.0
│   └── libcodec.so.2 -> libcodec.so.2.0.0
└── alt_lib/
    └── libcodec.so.1       # 备用测试库（打印 1.0.0-ALT，用于对比优先级）
```

看看刚才构建 `app_broken` 时执行的那一条命令：

```bash
gcc -Wall -Wextra -g -O0 main.c -Ldeploy/lib -lcodec -o deploy/bin/app_broken
```

- `-Ldeploy/lib` 告诉编译器去 `deploy/lib` 目录找库；
- `-lcodec` 告诉编译器链接 `libcodec.so`（或 `libcodec.a`）。

编译 **0 警告、0 报错**，顺利生成了 `deploy/bin/app_broken`。可当你真正运行它时：

```bash
./deploy/bin/app_broken
```

却直接报错退出：

```text
./deploy/bin/app_broken: error while loading shared libraries: libcodec.so.1: cannot open shared object file: No such file or directory
```

这里立刻浮现出两个非常自然的疑问：
1. 明明编译时已经传了 `-Ldeploy/lib`，为什么运行时还是找不到？
2. 明明链接时用的是 `-lcodec`（对应 `libcodec.so`），为什么报错找的却是 `libcodec.so.1`？

我们先回答第一个疑问，再紧接着回答第二个疑问。

### 2.1 构建期和运行期是两套独立机制

之所以 `-Ldeploy/lib` 在运行时“失效”，是因为 **构建阶段和运行阶段分别由两个完全不同的程序负责**：

| 对比项 | 构建阶段 | 运行阶段 |
|---|---|---|
| 负责程序 | 静态链接器 `ld` | 用户态动态加载器 `ld.so` |
| 工作时机 | 执行 `gcc` / `make` 生成可执行文件时 | 执行 `./deploy/bin/app_broken` 启动进程时 |
| 核心任务 | 检查符号是否存在、记录依赖库名 | 在磁盘上搜索 `.so`、映射到内存并做重定位 |
| 是否使用 `-L` | **是** | **否**（`-L` 不会被写进最终可执行文件） |

```mermaid
flowchart TD
    subgraph BUILD["构建阶段：静态链接器 ld"]
        B1["gcc main.c -Ldeploy/lib -lcodec"]
        B2["ld 按 -L 找到 libcodec.so"]
        B3["检查 codec_encode 符号并读取库名"]
        B4["生成可执行文件 app_broken"]
        B1 --> B2 --> B3 --> B4
    end

    subgraph RUN["运行阶段：动态加载器 ld.so"]
        R1["执行 ./deploy/bin/app_broken"]
        R2["ld.so 读取 app_broken 记录的依赖名"]
        R3["按运行期规则搜索动态库"]
        R4["找到并加载"]
        R5["找不到，启动失败"]
        R1 --> R2 --> R3
        R3 --> R4
        R3 --> R5
    end

    B4 --> R1

    style B4 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style R4 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style R5 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

### 2.2 可执行文件内部到底记录了什么？

用 `readelf -d` 查看 `app_broken` 的 `.dynamic` 动态段：

```bash
readelf -d deploy/bin/app_broken | grep -E "NEEDED|RPATH|RUNPATH"
```

真实输出：

```text
 0x0000000000000001 (NEEDED)             Shared library: [libcodec.so.1]
 0x0000000000000001 (NEEDED)             Shared library: [libc.so.6]
```

这里的 `NEEDED`（ELF 标签 `DT_NEEDED`）相当于可执行文件里保存的一份纯文件名依赖清单（以下结构体仅用于概念类比）：

```c
/* 概念类比：app_broken 动态段里的依赖记录 */
struct app_dynamic_info {
    const char *needed[] = { "libcodec.so.1", "libc.so.6" };
    const char *search_path = NULL;   /* 没有保存 deploy/lib 目录！ */
};
```

现在一切就清晰了：`app_broken` 里只记着“我需要 `libcodec.so.1`”，完全没记 `deploy/lib` 这个目录。

于是马上轮到刚才的第二个疑问：**编译时链接的是 `libcodec.so`，为什么 `DT_NEEDED` 里记的却是 `libcodec.so.1`？**

---

## 三、`SONAME` 到底是什么？为什么一个动态库有三个名字？

执行 `ls -l deploy/lib` 查看 v1.0.0 对应的三个条目：

```bash
ls -l deploy/lib/libcodec.so deploy/lib/libcodec.so.1 deploy/lib/libcodec.so.1.0.0
```

真实输出：

```text
lrwxrwxrwx 1 root root    13 ... deploy/lib/libcodec.so -> libcodec.so.1
lrwxrwxrwx 1 root root    17 ... deploy/lib/libcodec.so.1 -> libcodec.so.1.0.0
-rwxr-xr-x 1 root root 16408 ... deploy/lib/libcodec.so.1.0.0
```

表面看有三个文件，实际上 **磁盘上只有一份真正的动态库二进制（`libcodec.so.1.0.0`）**，另外两个都是软链接，分别服务于构建期和运行期：

```mermaid
flowchart TD
    LD["构建阶段 ld（-lcodec）"] --> LNK["libcodec.so（编译链接名）"]
    LNK -->|"软链接"| SON["libcodec.so.1（运行时版本名）"]
    LDSO["运行阶段 ld.so"] --> SON
    SON -->|"软链接"| REAL["libcodec.so.1.0.0（真实 ELF 文件）"]

    style LNK fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style SON fill:#fef3c7,stroke:#d97706,color:#78350f
    style REAL fill:#dcfce7,stroke:#16a34a,color:#14532d
```

| 文件名 | 角色名称 | 类型 | 给谁使用 |
|---|---|---|---|
| `libcodec.so` | **链接名（Linker Name）** | 软链接 | 只在构建期给 `gcc -lcodec` 使用 |
| `libcodec.so.1` | **版本名（SONAME 对应文件名）** | 软链接 | 运行期给动态加载器 `ld.so` 查找使用 |
| `libcodec.so.1.0.0` | **真实名（Real Name）** | 真实 ELF 文件 | 真正存放机器码，按 `主.次.修订` 区分版本 |

> 这也解释了为什么在 Ubuntu 上跑程序只需要装 `zlib1g` 运行包（包含 `.so.1` 和 `.so.1.x.y`），而编译代码时却必须装 `zlib1g-dev` 开发包——只有 `-dev` 包才提供头文件以及仅供链接器使用的 `.so` 软链接。

### 3.1 区分两个容易混淆的概念：`DT_SONAME` 字符串 vs 磁盘软链接

回头看 `Makefile` 编译 `libcodec.so.1.0.0` 的命令：

```bash
gcc -Wall -Wextra -g -O0 -fPIC -shared -Wl,-soname,libcodec.so.1 codec_v1_0.c -o deploy/lib/libcodec.so.1.0.0
```

关键就在 **`-Wl,-soname,libcodec.so.1`**。它的作用是在生成的 ELF 文件内部刻入一条 `DT_SONAME` 字符串记录。用 `readelf -d` 可以直接看到：

```bash
readelf -d deploy/lib/libcodec.so.1.0.0 | grep SONAME
```

真实输出：

```text
 0x000000000000000e (SONAME)             Library soname: [libcodec.so.1]
```

**务必分清两者的区别**：
- **`DT_SONAME`** 是刻在真实库 `libcodec.so.1.0.0` **文件内部** 的一个字符串标签；
- 磁盘上的 **`libcodec.so.1`** 是按照这个名字手工（或由 `ldconfig`）创建出来的 **软链接**。

### 3.2 链接应用程序时，`ld` 怎么把 `SONAME` 变成 `NEEDED`？

当你执行 `gcc main.c -Ldeploy/lib -lcodec` 时，静态链接器 `ld` 走的是下面这条链路：

```mermaid
flowchart TD
    A["-lcodec"] --> B["在 -L 目录找到 libcodec.so"]
    B --> C["沿软链接找到真实文件 libcodec.so.1.0.0"]
    C --> D["读取动态库内部的 DT_SONAME"]
    D --> E["得到字符串 libcodec.so.1"]
    E --> F["写入可执行文件的 DT_NEEDED"]

    style D fill:#fef3c7,stroke:#d97706,color:#78350f
    style F fill:#dcfce7,stroke:#16a34a,color:#14532d
```

这就彻底解释了刚才的疑惑：

- 动态库内部写着 `DT_SONAME = libcodec.so.1`；
- `ld` 链接完就把这个名字抄进了可执行文件的 `DT_NEEDED = libcodec.so.1`；
- 因此 **构建期找 `.so`，运行期只认 `.so.1`**。

你可以立刻做个小实验验证：把开发期链接名 `deploy/lib/libcodec.so` 删掉，程序运行完全不受影响（我们借用已配好路径的 `app_runpath` 来跑，路径原理马上在第五节讲）：

```bash
rm -f deploy/lib/libcodec.so
./deploy/bin/app_runpath
# 验证完顺手恢复链接名，方便后续重新编译
ln -sfn libcodec.so.1 deploy/lib/libcodec.so
```

真实输出：

```text
[v1 app] library : 1.0.0 (from deploy/lib)
[v1 app] encode(7) = 71
```

---

## 四、为什么要搞三层版本管理？—— 免重编升级与大版本共存

多建两层软链接并不是多此一举，它专门解决动态库在实际工程里的两个升级难题。

### 4.1 兼容小版本升级（`1.0.0` → `1.1.0`）：免重新链接升级

假设我们在 [codec_v1_1.c](codec_v1_1.c) 中修复了算法 Bug，把 `x * 10 + 1` 改成了 `x * 10 + 2`，但函数签名、参数类型和结构体布局（即 **ABI，应用程序二进制接口**）保持完全兼容，因此编译 `libcodec.so.1.1.0` 时继续声明相同的 `-Wl,-soname,libcodec.so.1`。

现在只需把磁盘上的 `libcodec.so.1` 软链接改指向新版文件，**`app_runpath` 一行不改、完全不需要重新编译**：

```mermaid
flowchart TD
    subgraph BEFORE["升级之前"]
        A1["app_runpath"] --> S1["libcodec.so.1"] --> R1["libcodec.so.1.0.0"]
    end

    subgraph AFTER["升级之后"]
        A2["app_runpath"] --> S2["libcodec.so.1"] --> R2["libcodec.so.1.1.0"]
    end

    style R1 fill:#f1f5f9,stroke:#64748b,color:#1e293b
    style R2 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

动手验证：

```bash
ln -sfn libcodec.so.1.1.0 deploy/lib/libcodec.so.1
./deploy/bin/app_runpath
```

真实输出：

```text
[v1 app] library : 1.1.0 (upgraded in deploy/lib)
[v1 app] encode(7) = 72
```

> **重要提醒**：修改软链接后，**已经正在运行中的旧进程依然继续使用原先映射到内存中的旧版 `.so`**，并不会在运行中途自动替换代码；只有 **新启动（或重启后）的进程** 才会加载新版 `1.1.0`。因此更准确的说法是 **免重新链接升级**（或免重编升级）。
>
> 另外，Linux 的 `ldconfig -n deploy/lib` 也能自动扫描目录下所有 `.so` 的 `DT_SONAME` 并把 `libcodec.so.1` 指向较新的 `1.1.0`（可自行删掉 `libcodec.so.1` 后尝试运行验证）。

### 4.2 破坏性大版本升级（`1.x` → `2.0.0`）：靠主版本号实现和平共存

如果业务演化必须改坏函数接口呢？看看 [codec_v2.h](codec_v2.h) 的变化：

```c
/* 旧版本 v1（libcodec.so.1） */
int codec_encode(int x);

/* 新版本 v2（libcodec.so.2）：增加了第二个参数 key！ */
int codec_encode(int x, int key);
```

结合 [实验 02](../02-symbols-and-relocation/) 学过的 x86-64 Linux 调用约定，老程序 `app_runpath` 调用 `codec_encode(7)` 时只准备了 1 个参数：

| 寄存器 | 旧程序 `app_runpath` 提供的参数 | 新函数 `v2` 期望读取的参数 |
|---|---|---|
| `%edi` | `7` | `x` |
| `%esi` | **未传入（残留垃圾值）** | `key` |

最危险的是：在 C 语言里，这两个函数的符号名都叫 `codec_encode`，动态加载器只按符号名匹配，**完全察觉不到参数个数变了**。如果让老程序加载了新版库，就会静默读入垃圾寄存器值甚至直接崩溃——这就是 **ABI 不兼容**。

因此，一旦发生破坏性 ABI 变更，库作者 **必须提升 `SONAME` 的主版本号**：

```bash
gcc -fPIC -shared -Wl,-soname,libcodec.so.2 codec_v2_0.c -o deploy/lib/libcodec.so.2.0.0
```

这样一来，新旧两个大版本就能在同一个 `deploy/lib/` 目录下和平共存，老程序找 `libcodec.so.1`，新程序找 `libcodec.so.2`，互不干扰：

```mermaid
flowchart TD
    V1["旧程序 app_runpath（NEEDED: libcodec.so.1）"] --> S1["libcodec.so.1"] --> R1["libcodec.so.1.1.0（1 个参数）"]
    V2["新程序 app_v2（NEEDED: libcodec.so.2）"] --> S2["libcodec.so.2"] --> R2["libcodec.so.2.0.0（2 个参数）"]

    style R1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style R2 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

实测同时运行新旧两代程序：

```bash
readelf -d ./deploy/bin/app_v2 | grep NEEDED
./deploy/bin/app_runpath
./deploy/bin/app_v2
```

真实输出：

```text
 0x0000000000000001 (NEEDED)             Shared library: [libcodec.so.2]
 0x0000000000000001 (NEEDED)             Shared library: [libc.so.6]

[v1 app] library : 1.1.0 (upgraded in deploy/lib)
[v1 app] encode(7) = 72
[v2 app] library : 2.0.0 (ABI v2 in deploy/lib)
[v2 app] encode(7, 9) = 79
```

（演示完小版本升级后，先把软链接切回 `1.0.0`，便于后面实验对照清晰：`ln -sfn libcodec.so.1.0.0 deploy/lib/libcodec.so.1`。）

---

## 五、动态加载器究竟去哪里找动态库？—— 5 级搜索顺序

现在“找什么名字”已经彻底明白（`DT_NEEDED = libcodec.so.1`），接下来专注解决第二个问题：**`ld.so` 到底按什么顺序、去磁盘上的哪些目录寻找 `libcodec.so.1`？**

对于普通 glibc 程序，当 `DT_NEEDED` 里的库名不包含斜杠 `/` 时，`ld.so` 严格按下面 **5 级顺序** 从上往下查找，只要在某一级命中就立即加载并停止搜索：

```mermaid
flowchart TD
    START["需要 libcodec.so.1"] --> S1["1. DT_RPATH（仅当不存在 DT_RUNPATH 时生效）"]
    S1 -->|"未找到或不适用"| S2["2. LD_LIBRARY_PATH（非 setuid/setgid 安全模式）"]
    S2 -->|"未找到"| S3["3. DT_RUNPATH"]
    S3 -->|"未找到"| S4["4. /etc/ld.so.cache 二进制缓存"]
    S4 -->|"未找到"| S5["5. 系统默认目录 /lib、/usr/lib 等"]
    S5 -->|"未找到"| FAIL["启动失败：cannot open shared object file"]

    S1 -->|"找到"| OK["找到并加载"]
    S2 -->|"找到"| OK
    S3 -->|"找到"| OK
    S4 -->|"找到"| OK
    S5 -->|"找到"| OK

    style S1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S3 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style OK fill:#dcfce7,stroke:#16a34a,color:#14532d
    style FAIL fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

逐级看清这 5 个位置的作用：

### 5.1 内嵌在 ELF 里的 `DT_RPATH` 与 `DT_RUNPATH`

它们都是通过链接参数 `-Wl,-rpath,<目录>` 直接写进可执行文件 `.dynamic` 节的搜索路径，相当于让程序自己随身携带一份“找库说明书”。一定要和 `-L` 彻底区分开：

| 参数 | 生效阶段 | 作用 |
|---|---|---|
| `-L<目录>` | 构建期 | 告诉 `ld` 去哪里找库（**不写入 ELF**） |
| `-Wl,-rpath,<目录>` | 写入 ELF，运行期生效 | 告诉 `ld.so` 启动时去哪里找库 |

（至于为什么分 `DT_RPATH` 和 `DT_RUNPATH` 两套标签，马上在第六节展开对比。）

### 5.2 环境变量 `LD_LIBRARY_PATH`

可以临时为某一次运行指定额外的库目录。现在立刻用它救活第 2 节报错的 `app_broken`：

```bash
LD_LIBRARY_PATH=./deploy/lib ./deploy/bin/app_broken
```

真实输出：

```text
[v1 app] library : 1.0.0 (from deploy/lib)
[v1 app] encode(7) = 71
```

这种方式非常适合临时测试和排障，但不建议写死进全局环境变量（容易污染其他程序）。另外，对于 `setuid` / `setgid` 特权程序，Linux 安全执行模式会自动忽略 `LD_LIBRARY_PATH`，防止普通用户劫持系统库提权。

### 5.3 系统缓存 `/etc/ld.so.cache` 与 `ldconfig`

你平时写 `printf()` 从来没配过路径，程序却总能找到 `libc.so.6`，靠的就是 `/etc/ld.so.cache`。你可以把它理解为一张由 `ldconfig` 生成的“库名 → 真实路径”快速索引表：

```bash
ldconfig -p | grep "libc\.so\.6"
```

真实输出：

```text
	libc.so.6 (libc6,x86-64, OS ABI: Linux 3.2.0) => /lib/x86_64-linux-gnu/libc.so.6
	libc.so.6 (libc6, OS ABI: Linux 3.2.0) => /lib32/libc.so.6
```

如果把自定义库放进系统目录并在 `/etc/ld.so.conf.d/*.conf` 登记了目录，**必须运行 `sudo ldconfig`** 刷新这份缓存，否则 `ld.so` 依然找不到。

### 5.4 系统默认目录（以及一个经典误区）

最后一道兜底是系统默认库目录（如 `/lib/x86_64-linux-gnu`、`/usr/lib/x86_64-linux-gnu`、`/lib`、`/usr/lib`）。

> **经典误区**：和 Windows 会优先查 `.exe` 同目录不同，**Linux 默认既不会搜索可执行文件所在目录，也不会搜索当前终端工作目录 `.`**。哪怕你把 `libcodec.so.1` 直接和 `app_broken` 放在同一个文件夹里，不配置上述 5 级路径照样会报找不到库。

---

## 六、`DT_RPATH` 与 `DT_RUNPATH` 为什么要搞两套？

在现代 Linux（例如 Ubuntu 22.04）上，同样传 `-Wl,-rpath,...`，链接器默认启用 `--enable-new-dtags`，写入的是现代的 **`DT_RUNPATH`**；只有显式加上 `--disable-new-dtags` 才会写入旧式 **`DT_RPATH`**。

先用 `readelf -d` 确认本实验两个对照程序内部刻下的标签差异：

```bash
readelf -d ./deploy/bin/app_runpath | grep -E "NEEDED|RPATH|RUNPATH"
readelf -d ./deploy/bin/app_rpath   | grep -E "NEEDED|RPATH|RUNPATH"
```

真实输出：

```text
# app_runpath（默认 --enable-new-dtags -> DT_RUNPATH）
 0x0000000000000001 (NEEDED)             Shared library: [libcodec.so.1]
 0x0000000000000001 (NEEDED)             Shared library: [libc.so.6]
 0x000000000000001d (RUNPATH)            Library runpath: [$ORIGIN/../lib]

# app_rpath（加了 --disable-new-dtags -> 旧式 DT_RPATH）
 0x0000000000000001 (NEEDED)             Shared library: [libcodec.so.1]
 0x0000000000000001 (NEEDED)             Shared library: [libc.so.6]
 0x000000000000000f (RPATH)              Library rpath: [$ORIGIN/../lib]
```

两者在工程中存在 **两个核心区别**：优先级与传递性。

### 6.1 区别一：相对 `LD_LIBRARY_PATH` 的优先级相反

还记得 `deploy/alt_lib/libcodec.so.1` 吗？它模拟“你临时编了一份测试版动态库，想在不替换正式库的情况下让程序先试用”。现在把 `LD_LIBRARY_PATH` 指向 `./deploy/alt_lib`，分别运行两个程序：

```bash
LD_LIBRARY_PATH=./deploy/alt_lib ./deploy/bin/app_runpath
LD_LIBRARY_PATH=./deploy/alt_lib ./deploy/bin/app_rpath
```

真实输出：

```text
# app_runpath（DT_RUNPATH 低于环境变量）-> 成功加载 alt_lib 测试版！
[v1 app] library : 1.0.0-ALT (from deploy/alt_lib via LD_LIBRARY_PATH)
[v1 app] encode(7) = 700

# app_rpath（DT_RPATH 高于环境变量）-> 覆盖失败，依然加载 deploy/lib 正式版！
[v1 app] library : 1.0.0 (from deploy/lib)
[v1 app] encode(7) = 71
```

回顾本实验三个对照程序的设计目的：

| 程序 | 内嵌配置 | 同时设置 `LD_LIBRARY_PATH=./deploy/alt_lib` 时 |
|---|---|---|
| `app_broken` | 无 | 只能靠环境变量找到库 |
| `app_runpath` | `DT_RUNPATH` | **环境变量优先** → 加载测试版 `1.0.0-ALT`（推荐日常工程使用，方便调试） |
| `app_rpath` | `DT_RPATH` | **内嵌路径优先** → 依然加载正式版 `1.0.0`（环境变量压不住它） |

> 补充规则：如果同一个 ELF 同时存在 `DT_RPATH` 和 `DT_RUNPATH`，glibc 会直接忽略 `DT_RPATH`。

### 6.2 区别二：对间接依赖（`app → libA.so → libB.so`）的路径传递性

这是在大型多库工程和嵌入式 SDK 里最容易踩中的深坑。假设 `deploy/lib/` 下有两个库，依赖关系如下：

```mermaid
flowchart TD
    APP["app"] -->|"直接依赖"| LIBA["libA.so"]
    LIBA -->|"直接依赖"| LIBB["libB.so"]
    APP -.->|"间接依赖"| LIBB

    style APP fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style LIBA fill:#fef3c7,stroke:#d97706,color:#78350f
    style LIBB fill:#dcfce7,stroke:#16a34a,color:#14532d
```

现在假设 **只给 `app` 配置了内嵌路径**，而 `libA.so` 自己没有配任何路径，且系统其他位置都没有这两个库。两种标签的表现截然不同：

**情况一：`app` 使用旧式 `DT_RPATH`（向下传递，启动成功）**

```mermaid
flowchart TD
    R1["app（RPATH = /opt/app/lib）"] --> R2["寻找 libA.so"]
    R2 --> R3["成功找到 libA.so"]
    R3 --> R4["继续寻找 libA.so 依赖的 libB.so"]
    R4 --> R5["继承 app 的 RPATH"]
    R5 --> R6["成功找到 libB.so"]

    style R1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style R6 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

**情况二：`app` 使用现代 `DT_RUNPATH`（不传递，启动失败）**

```mermaid
flowchart TD
    U1["app（RUNPATH = /opt/app/lib）"] --> U2["寻找 libA.so"]
    U2 --> U3["成功找到 libA.so"]
    U3 --> U4["libA.so 需要 libB.so"]
    U4 --> U5["libA.so 没有自己的 RUNPATH（不继承 app 的）"]
    U5 --> U6["其他搜索路径也找不到 libB.so"]
    U6 --> U7["程序启动失败"]

    style U1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style U3 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style U7 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

记住一句话就再也不会踩坑：**`DT_RUNPATH` 只管当前 ELF 文件自己的直接依赖** —— `app` 负责告诉加载器去哪里找 `libA.so`，`libA.so` 自己负责告诉加载器去哪里找 `libB.so`。

因此，规范的多库工程配置非常清爽：

| 文件 | 推荐配置的 `DT_RUNPATH` | 含义 |
|---|---|---|
| `bin/app` | `$ORIGIN/../lib` | 到程序自身所在 `bin/` 的上一级 `lib/` 找 `libA.so` |
| `lib/libA.so` | `$ORIGIN` | 到 `libA.so` 自己所在的同目录 `lib/` 找 `libB.so` |
| `lib/libB.so` | 若无私有依赖可不配 | — |

---

## 七、`$ORIGIN` 相对路径部署：把程序搬到任意目录都能跑

### 7.1 为什么不能写死绝对路径？

如果在自己开发机上编译时写死了绝对路径：

```bash
gcc main.c -Ldeploy/lib -lcodec -Wl,-rpath,/home/debug-learning-lab/.../deploy/lib -o deploy/bin/app
```

本机能跑，可一旦把整个 `deploy/` 拷到 `/opt/myapp/`，或者交叉编译后放到嵌入式开发板（如 RK3566 / QEMU 靶机）的文件系统里，开发板上根本没有 `/home/debug-learning-lab/...`，程序立刻启动失败。

解决方案就是 ELF 动态加载器内置的特殊占位符 **`$ORIGIN`**，它在运行时会被 `ld.so` 自动展开为 **当前这个 ELF 文件所在的真实目录**。只要整个发布包内部 `bin/` 与 `lib/` 的相对结构不变（且架构与系统 ABI 匹配），拷到任何路径都能开箱即跑：

| 搬迁后的程序位置 | `$ORIGIN` 展开结果 | `$ORIGIN/../lib` 最终搜索目录 |
|---|---|---|
| `/home/debug-learning-lab/.../deploy/bin/app_runpath` | `/home/debug-learning-lab/.../deploy/bin` | `/home/debug-learning-lab/.../deploy/lib` |
| `/opt/myapp/bin/app_runpath` | `/opt/myapp/bin` | `/opt/myapp/lib` |
| `/tmp/moved_deploy/bin/app_runpath` | `/tmp/moved_deploy/bin` | `/tmp/moved_deploy/lib` |

立刻把整个 `deploy/` 复制到 `/tmp/moved_deploy` 做搬家实测（不设任何环境变量）：

```bash
cp -a deploy /tmp/moved_deploy
/tmp/moved_deploy/bin/app_runpath
rm -rf /tmp/moved_deploy
```

真实输出：

```text
[v1 app] library : 1.0.0 (from deploy/lib)
[v1 app] encode(7) = 71
```

### 7.2 易混点辨析：`.`（当前目录）vs `$ORIGIN`

假设你当前终端位于 `/home/user`（`pwd` 输出 `/home/user`），然后用绝对路径执行 `/opt/myapp/bin/app`：

| 写法 | 实际指向的目录 | 说明 |
|---|---|---|
| `.` | `/home/user` | 当前终端的工作目录（随 `cd` 变化，非常不可靠） |
| `$ORIGIN` | `/opt/myapp/bin` | **当前 ELF 文件自身所在的目录**，与你在哪敲命令无关 |
| `$ORIGIN/../lib` | `/opt/myapp/lib` | 始终稳稳指向与 `bin/` 平级的 `lib/` |

如果 `$ORIGIN` 写在动态库 `libA.so` 内部，它代表的就是 **`libA.so` 自己所在的目录**（这正是第 6.2 节给 `libA.so` 配 `$ORIGIN` 就能找到同目录 `libB.so` 的原因）。

### 7.3 为什么 Makefile 里要写两个美元符号 `'$$ORIGIN/../lib'`？

在终端里手敲只需一个 `$` 并用单引号包住：`'$ORIGIN/../lib'`；但写进 `Makefile` 规则里必须写成 **`'$$ORIGIN/../lib'`**，因为它要穿过 Make 和 Shell 两层解析才能原封不动进入 ELF：

```mermaid
flowchart LR
    S1["Makefile 原文：'$$ORIGIN/../lib'"] -->|"Make 展开：$$ → $"| S2["Shell 收到：'$ORIGIN/../lib'"]
    S2 -->|"单引号阻止变量展开"| S3["ld 收到：$ORIGIN/../lib"]
    S3 -->|"写入 ELF"| S4["RUNPATH = [$ORIGIN/../lib]"]

    style S1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S3 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style S4 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

> 验收标准：每次配完路径后，执行 `readelf -d <程序> | grep PATH`，必须原样看到 `[$ORIGIN/...]`。如果变成了 `[RIGIN/...]` 说明漏了 Make 的双 `$$`；如果变成了 `[/../lib]` 说明用了双引号被 Shell 展开成空变量了。

---

## 八、实际工作中怎么排查和修复？—— 用四个问题记住四个工具

不需要死记硬背一大堆参数，日常排查动态库问题，先记住下面四个问题对应的四个工具就足够应对绝大多数现场：

| 工具命令 | 回答的问题 |
|---|---|
| **`readelf -d`** | **我需要什么？**（查 `NEEDED`、`SONAME`、`RPATH` / `RUNPATH`） |
| **`ldd`** | **最终找到了什么？**（查每个依赖映射到哪份 `.so` 或 `not found`） |
| **`LD_DEBUG=libs`** | **我是怎么找到的？**（透视 `ld.so` 逐级搜索路径与命中来源） |
| **`patchelf`** | **没有源码时怎么修改它？**（原地修正第三方二进制的 `RUNPATH`） |

### 8.1 `readelf -d`：静态查看程序想要什么

```bash
readelf -d deploy/bin/app_runpath | grep -E "NEEDED|RPATH|RUNPATH"
readelf -d deploy/lib/libcodec.so.1.0.0 | grep SONAME
```

它只静态读取 ELF 结构，不运行任何代码，是最安全、最直接的第一步体检工具。

### 8.2 `ldd`：快速查看最终解析到了哪里

```bash
ldd ./deploy/bin/app_broken
```

输出中缺失的库会明确标出 `libcodec.so.1 => not found`。

> **安全提醒**：面对来源不明的可疑二进制文件，优先用 `readelf -d` 做静态检查，避免随手运行 `ldd`（某些环境下 `ldd` 会调用动态加载器解析程序）。

### 8.3 `LD_DEBUG=libs`：透视 `ld.so` 的完整搜索过程

当你明明更新了动态库、程序行为却没变（多半是系统里存在多份同名库加载错了版本），或者想亲眼确认 `RPATH` 与 `RUNPATH` 谁先命中时，直接上 `LD_DEBUG=libs`（这里过滤掉 CPU 硬件特性子目录噪音，只看主搜索路径）：

```bash
# 对照 A：app_runpath + LD_LIBRARY_PATH -> 第一步就命中 alt_lib
LD_DEBUG=libs LD_LIBRARY_PATH=./deploy/alt_lib ./deploy/bin/app_runpath 2>&1 \
  | grep -E "find library=libcodec|trying file=.*libcodec|calling init:.*libcodec|\(LD_LIBRARY_PATH\)|\(RUNPATH|\(RPATH" \
  | grep -vE "glibc-hwcaps|/tls/|/x86_64/"

# 对照 B：app_rpath + LD_LIBRARY_PATH -> 第一步先查 RPATH，直接命中 deploy/lib
LD_DEBUG=libs LD_LIBRARY_PATH=./deploy/alt_lib ./deploy/bin/app_rpath 2>&1 \
  | grep -E "find library=libcodec|trying file=.*libcodec|calling init:.*libcodec|\(LD_LIBRARY_PATH\)|\(RUNPATH|\(RPATH" \
  | grep -vE "glibc-hwcaps|/tls/|/x86_64/"
```

真实输出：

```text
# 对照 A（app_runpath）
   1309564:	find library=libcodec.so.1 [0]; searching
   1309564:	  trying file=./deploy/alt_lib/libcodec.so.1
   1309564:	calling init: ./deploy/alt_lib/libcodec.so.1

# 对照 B（app_rpath）
   1309567:	find library=libcodec.so.1 [0]; searching
   1309567:	  trying file=/home/debug-learning-lab/labs/02-elf-and-linking/04-loader-rpath-and-soname/deploy/bin/../lib/libcodec.so.1
   1309567:	 search path=/home/debug-learning-lab/labs/02-elf-and-linking/04-loader-rpath-and-soname/deploy/bin/../lib		(RPATH from file ./deploy/bin/app_rpath)
   1309567:	calling init: /home/debug-learning-lab/labs/02-elf-and-linking/04-loader-rpath-and-soname/deploy/bin/../lib/libcodec.so.1
```

日志里连 `$ORIGIN/../lib` 展开后的真实绝对路径和命中原因 `(RPATH from file ...)` 都打印得一清二楚。

### 8.4 `patchelf`：拿到闭源程序、没有源码时的救火利器

假设芯片厂商给了你一个闭源程序（类似我们的 `app_broken`，没配 `RUNPATH` 或写死了厂商构建机的绝对路径），无法重新编译。先备份，再用 `patchelf` 原地写入 `$ORIGIN/../lib`：

```bash
cp deploy/bin/app_broken deploy/bin/app_patched
patchelf --set-rpath '$ORIGIN/../lib' deploy/bin/app_patched
readelf -d deploy/bin/app_patched | grep -E "NEEDED|RPATH|RUNPATH"
./deploy/bin/app_patched
```

真实输出：

```text
 0x000000000000001d (RUNPATH)            Library runpath: [$ORIGIN/../lib]
 0x0000000000000001 (NEEDED)             Shared library: [libcodec.so.1]
 0x0000000000000001 (NEEDED)             Shared library: [libc.so.6]

[v1 app] library : 1.0.0 (from deploy/lib)
[v1 app] encode(7) = 71
```

无需重新编译，`app_broken` 立刻原地复活。`patchelf --set-rpath` 默认写入现代 `DT_RUNPATH`（如需旧式 `DT_RPATH` 可追加 `--force-rpath`；清空写坏的路径可用 `--remove-rpath`）。

---

## 九、把本节与实验 03（GOT / PLT）彻底串成一条线

到这里，你已经把 **动态链接的完整生命周期** 全部打通了。从写完 `main.c` 到真正跑进 `libcodec.so` 的 `codec_encode()`，正好分为三个紧扣的阶段：

```mermaid
flowchart TD
    subgraph S1["第一阶段：编译与链接（构建期）"]
        A1["main.c 编译为 main.o"] --> A2["ld 根据 -L 和 -l 找到 libcodec.so"]
        A2 --> A3["读取动态库内部的 DT_SONAME"]
        A3 --> A4["生成 app，刻入 NEEDED 与 RUNPATH"]
    end

    subgraph S2["第二阶段：程序启动（进入 main 之前）"]
        B1["内核根据 PT_INTERP 启动用户态 ld.so"] --> B2["读取 app 的 DT_NEEDED"]
        B2 --> B3["按 5 级搜索规则找到 libcodec.so.1"]
        B3 --> B4["将动态库映射到进程虚拟地址空间"]
        B4 --> B5["完成数据重定位（.rela.dyn）与初始化"]
    end

    subgraph S3["第三阶段：函数调用（延迟绑定模式）"]
        C1["进入 main()，调用 codec_encode@plt"] --> C2["首次调用触发 _dl_runtime_resolve 解析地址"]
        C2 --> C3["把真实函数地址回填进 .got.plt 槽位"]
        C3 --> C4["跳转执行 libcodec.so 中的 codec_encode()"]
    end

    A4 --> B1
    B5 --> C1

    style A4 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style B3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style B4 fill:#fef3c7,stroke:#d97706,color:#78350f
    style C3 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 9.1 一个极其重要的辨析：延迟绑定 ≠ 延迟加载动态库！

结合上图，请务必记牢下面这张发生时机对照表：

| 操作 | 发生时间 |
|---|---|
| 寻找 `DT_NEEDED` 对应的动态库文件 | **程序启动时（进入 `main()` 之前）** |
| 将动态库映射到进程虚拟地址空间 | **程序启动时（进入 `main()` 之前）** |
| 数据重定位（`.rela.dyn`）与库初始化 | **程序启动时（进入 `main()` 之前）** |
| 延迟绑定的外部函数地址解析（`.rela.plt`） | **该函数第 1 次被调用时** |
| 后续再次调用该函数 | 直接通过已更新的 `.got.plt` 槽位跳转 |

对于普通的 `DT_NEEDED` 依赖，即使开启了延迟绑定（`-z lazy`），**寻找并映射 `.so` 文件的动作依然发生在进入 `main()` 之前**；被延迟的仅仅是外部函数地址的符号解析。这就是为什么哪怕你的代码里 `if (0) codec_encode(7);` 压根不会执行到它，只要 `libcodec.so.1` 在 `DT_NEEDED` 里且磁盘上找不到，程序连 `main()` 第一行都进不去。

### 9.2 核心要点浓缩（六句话）

| 知识点 | 掌握优先级 |
|---|---|
| `-L` 与运行期搜索路径的区别；`DT_NEEDED` 与 `DT_SONAME` 的关系；三层文件名作用；`$ORIGIN` 相对路径部署；`readelf` / `ldd` / `LD_DEBUG` | **核心必会** |
| `RPATH` 与 `RUNPATH` 优先级差异；`RUNPATH` 非传递性；ABI 兼容与版本升级；Makefile 双 `$$` 转义；`patchelf` 原地修复；`ldconfig` 缓存维护 | **工程常用** |
| `/etc/ld.so.cache` 二进制格式、`glibc-hwcaps` 子目录探测、glibc 加载器源码实现 | **按需了解** |

把整篇实验收拢成六句话，读完确认每句都能自己解释清楚即可：

1. `-L` 只负责构建期 `ld` 找库，运行期由 `ld.so` 按规则重新找库。
2. 动态库用 `DT_SONAME` 声明版本名，程序用 `DT_NEEDED` 记下这个依赖名。
3. `libxxx.so` 给编译链接用，`libxxx.so.1` 给运行期找库用，`libxxx.so.1.0.0` 是真实文件。
4. 常规搜索优先级为：`DT_RPATH` → `LD_LIBRARY_PATH` → `DT_RUNPATH` → `/etc/ld.so.cache` → 系统默认目录（不包含 `.`）。
5. `DT_RUNPATH` 只负责当前 ELF 的直接依赖，`DT_RPATH` 会向下传递给间接依赖。
6. `$ORIGIN` 代表当前 ELF 文件自身所在目录，是跨机与嵌入式相对路径部署的基石。

### 9.3 动手练习

1. **验证 `$ORIGIN` 转义失误**：临时把 `Makefile` 中 `app_runpath` 的 `'$$ORIGIN/../lib'` 改成 `"$ORIGIN/../lib"`，重编后用 `readelf -d deploy/bin/app_runpath | grep RUNPATH` 观察写坏的结果，然后改回原样。
2. **验证无 `SONAME` 的后果**：在 `/tmp` 中编一个不加 `-Wl,-soname` 的库（`gcc -fPIC -shared codec_v1_0.c -o /tmp/libnosoname.so.1.0.0`）并链接到临时程序，用 `readelf -d` 观察 `DT_NEEDED` 被记录成了什么。
3. **用 `patchelf --force-rpath` 切换标签**：对 `deploy/bin/app_patched` 执行 `patchelf --force-rpath --set-rpath '$ORIGIN/../lib' deploy/bin/app_patched`，用 `readelf -d` 确认 `RUNPATH` 变为 `RPATH`，再用 `LD_LIBRARY_PATH=./deploy/alt_lib ./deploy/bin/app_patched` 验证环境变量是否立刻失效。
4. **探索更多 `LD_DEBUG` 维度**：执行 `LD_DEBUG=help /bin/true`，看看除了 `libs` 之外，`symbols`、`bindings`、`files` 各自用来排查哪类问题。

---

## 下一步

刚才我们强调过：对于普通的 `DT_NEEDED` 依赖，动态库必须在进入 `main()` 之前就找到并映射好。那如果我们真的想要 **“程序跑起来之后，根据配置文件或用户指令再按需加载某个 `.so` 插件”**，并且作为库作者希望 **隐藏内部辅助函数、只对外公开少数几个 API**，该怎么做？

下一节 **实验 05 · 运行时插件加载（`dlopen` / `dlsym`）与符号可见性控制（`-fvisibility=hidden`）** 将展开实战。

返回模块首页：[02 - ELF、符号与动态链接排障](../README.md)
