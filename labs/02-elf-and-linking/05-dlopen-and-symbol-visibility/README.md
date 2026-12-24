# 实验 05：运行时插件加载（`dlopen` / `dlsym`）与符号可见性控制（`-fvisibility=hidden`）

> **目标**：彻底搞懂三件事——① 程序如何在运行过程中按需加载 `.so` 并通过函数指针调用其中的函数；② 如何让动态库内部函数能跨 `.c` 文件共享、同时不对外部导出；③ 为什么隐藏内部符号能直接减少动态库内部的 GOT / PLT 间接访问开销。
>
> **预计耗时**：55 ~ 75 分钟（含插件动态切换、符号探测与反汇编实测）
>
> **前置实验**：[实验 03：亲手打造动态库 `.so`](../03-shared-lib-and-pic/)、[实验 04：动态加载器搜索路径与 `SONAME`](../04-loader-rpath-and-soname/)

---

## 一、为什么需要 `dlopen`？它和延迟绑定有什么区别？

### 1.1 从一个嵌入式实际需求说起

假设你在开发一款嵌入式 Linux 摄像头应用，需要支持不同厂商提供的三个图像处理算法库：

| 动态库 | 功能 |
|---|---|
| `libbeauty.so` | 图像美颜 |
| `libdenoise.so` | 图像降噪 |
| `libdetect.so` | 目标检测 |

按之前实验的方法编译主程序：

```bash
gcc main.c -lbeauty -ldenoise -ldetect -o app
```

只要主程序引用了这三个库中的函数，`app` 的动态段里就会记下三条 `DT_NEEDED`。程序启动时，动态加载器 `ld.so` 必须在进入 `main()` 之前把它们全部找齐并映射进内存：

```mermaid
flowchart TD
    A["执行 ./app"] --> B["动态加载器 ld.so"]
    B --> C["加载 libbeauty.so"]
    B --> D["加载 libdenoise.so"]
    B --> E["加载 libdetect.so"]
    C --> F["完成必要重定位"]
    D --> F
    E --> F
    F --> G["进入 main()"]

    style A fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style B fill:#fef3c7,stroke:#d97706,color:#78350f
    style G fill:#dcfce7,stroke:#16a34a,color:#14532d
```

现在问题来了：如果某个客户只购买了美颜功能，开发板上根本没装 `libdenoise.so` 和 `libdetect.so`。即便你的代码压根不会走降噪和检测分支，程序也会因为缺少必要依赖而 **连 `main()` 都进不去、直接启动失败**。

能不能先让主程序正常启动进入 `main()`，等用户或配置文件选定了哪个功能，再在运行过程中去加载对应的 `.so`？这就是 **`dlopen()` 运行时动态加载**：

```mermaid
flowchart TD
    A["执行 ./app"] --> B["直接进入 main()"]
    B --> C{"根据配置或命令选择功能"}
    C -->|"美颜"| D["dlopen(libbeauty.so)"]
    C -->|"降噪"| E["dlopen(libdenoise.so)"]
    C -->|"目标检测"| F["dlopen(libdetect.so)"]
    D --> G["获取函数地址并调用"]
    E --> G
    F --> G

    style B fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C fill:#fef3c7,stroke:#d97706,color:#78350f
    style G fill:#dcfce7,stroke:#16a34a,color:#14532d
```

此时编译主程序完全不需要 `-lbeauty` 等参数；未来新增算法插件，只要接口兼容，主程序甚至不用重新编译。

### 1.2 关键辨析：延迟绑定（Lazy Binding）vs 运行时加载（`dlopen`）

刚学完实验 03 的 PLT / GOT 延迟绑定，初学者很容易混淆：**“延迟绑定不也是第一次调用函数时才去查吗？那为什么还需要 `dlopen`？”**

两者的本质区别在于 **延迟的对象完全不同**：

| 对比维度 | 延迟绑定（实验 03） | 运行时加载 `dlopen`（本实验） |
|---|---|---|
| **延迟的对象** | 外部函数**地址的解析** | 整个动态库**文件的加载** |
| **进入 `main()` 之前** | 动态库已经映射到内存 | 插件可以尚未加载 |
| **动态库缺失时** | 必要依赖缺失直接启动失败 | `dlopen` 返回 `NULL`，程序可自行处理 |
| **调用方式** | 普通函数调用（经 PLT / GOT） | 通常通过函数指针间接调用 |
| **谁控制加载时机** | 动态加载器 `ld.so` 自动完成 | 程序员在代码中按需决定 |

**延迟绑定**：

```mermaid
flowchart LR
    A1["程序启动"] --> A2["加载 .so 到内存"] --> A3["进入 main()"] --> A4["首次调用函数"] --> A5["解析地址并回填 GOT"]

    style A2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style A5 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

**运行时加载（`dlopen`）**：

```mermaid
flowchart LR
    B1["程序启动"] --> B2["进入 main()"] --> B3["dlopen 加载 .so"] --> B4["dlsym 获取函数地址"] --> B5["函数指针调用"]

    style B3 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style B5 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

一句话记住：**延迟绑定解决“函数地址什么时候确定”，`dlopen` 解决“动态库什么时候加载”，而且两者可以同时使用。**

---

## 二、没链接动态库，为什么只靠名字就能调用里面的函数？

这是整个插件机制最核心的原理。仔细想一下：**CPU 执行一个函数，底层到底只需要知道什么？**

只需要两样东西：**① 函数的入口虚拟地址；② 按照约定好的参数类型与调用约定传参。**

只要你在运行时拿到了插件函数在当前进程中的真实虚拟地址（比如 `0x7f12345611ab`），把它放进一个签名匹配的 C **函数指针** 里，就可以直接调用：

```c
/* 只要知道签名和入口地址，编译器完全不需要在链接期见过这个插件 */
typedef int (*plugin_process_fn)(const char *input, char *out, size_t out_size);

plugin_process_fn process = /* 运行时通过 dlsym 拿到的真实地址 */;
process("Hello SysLab", output, sizeof(output));
```

这和你在 Linux 驱动里写的回调函数指针（`ops->open()`、`ops->read()`、`ops->write()`）完全是同一种思想，区别只在于这里的函数地址不是静态填表，而是运行时让 `dlsym()` 从动态符号表 `.dynsym` 中查出来的：

```mermaid
flowchart LR
    A["dlsym(handle, plugin_process)"] --> B["查询动态符号表 .dynsym"]
    B --> C["找到符号偏移 + 库加载基址"]
    C --> D["返回运行时入口地址"]
    D --> E["赋给函数指针 process"]
    E --> F["process(input, out, size)"]

    style B fill:#fef3c7,stroke:#d97706,color:#78350f
    style E fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style F fill:#dcfce7,stroke:#16a34a,color:#14532d
```

> **极其关键的提醒**：`dlsym()` 只按字符串名字查找地址，**完全不会检查函数参数个数、参数类型和返回值类型！** 如果插件实现的是 `int add(int, int)`，宿主却强转成 `double (*)(double, double)` 去调用，`dlsym` 不会报错，运行结果却会彻底错乱。这就是为什么宿主程序与所有插件必须提前共享一份统一的接口头文件 [plugin_api.h](plugin_api.h)。

---

## 三、动手跑起插件系统：四个核心 API 与常见坑

### 3.1 认识 `<dlfcn.h>` 里的四个核心函数

结合宿主程序 [host.c](host.c)，只需要掌握四个函数即可驾驭运行时动态加载：

| 函数 | 作用与关键注意点 |
|---|---|
| `dlopen(path, flags)` | 找到并映射 `.so`（及其依赖库），执行重定位和初始化，返回一个管理句柄 `void *handle`（**注意：`handle` 是加载器管理凭证，不能直接当成库的加载基址使用**） |
| `dlsym(handle, "name")` | 按符号名查找运行时地址（查找范围不仅包含该插件自身的 `.dynsym`，**还会包括该插件所依赖的其他动态库**） |
| `dlerror()` | 读取并清空最近一次 `dl*` 错误描述字符串；无错误时返回 `NULL` |
| `dlclose(handle)` | 减少该 `.so` 的引用计数，满足卸载条件时由加载器卸载。**警告：`dlclose` 之后切勿继续调用之前取出的函数指针**（就像驱动卸载后不能继续调悬空回调一样） |

先看 [host.c](host.c) 中最核心的封装与主流程：

```c
/* 严谨的符号查找：先清空历史错误 -> dlsym 查询 -> 检查 dlerror() */
static void *lookup_symbol(void *handle, const char *sym_name)
{
    dlerror();                                  /* ① 清空可能残留的历史错误 */
    void *sym = dlsym(handle, sym_name);        /* ② 查询符号运行时地址 */
    const char *err = dlerror();                /* ③ 通过 dlerror() 判断查询是否出错 */
    if (err != NULL) {
        fprintf(stderr, "[host] dlsym(\"%s\") failed: %s\n", sym_name, err);
        return NULL;
    }
    return sym;
}
```

为什么要调两次 `dlerror()`，而不是只判断 `if (sym == NULL)`？因为按 POSIX 规范，某些特殊符号解析出来的合法值本身可能是 `NULL`，仅靠返回值是否为空无法严谨区分“查不到”和“符号值本身为空”；而在实际调用函数指针之前，我们在 `main()` 里也顺手检查 `get_name == NULL || process == NULL`，做到双重稳妥。

### 3.2 看懂 `dlopen` 的两组标志位：`RTLD_NOW` / `RTLD_LAZY` 与 `RTLD_LOCAL` / `RTLD_GLOBAL`

`host.c` 中调用的是：

```c
void *handle = dlopen(plugin_path, RTLD_NOW | RTLD_LOCAL);
```

这两组标志位分别控制两个正交维度：

1. **什么时候解析插件内的未定义符号？**
   - `RTLD_NOW`：在 `dlopen()` 加载阶段就尝试完成必要符号解析，如果插件缺少依赖函数立刻返回失败。**推荐插件使用**，尽早暴露问题。
   - `RTLD_LAZY`：对允许延迟绑定的函数引用，推迟到首次实际调用时再解析；如果缺符号，加载阶段不会报错，运行到那一行时才会出错。
2. **插件导出的符号是否暴露给后续加载的其他库？**
   - `RTLD_LOCAL`（默认）：加载 `A.so` 后，其符号不加入全局查找范围，后续加载的 `B.so`（若未显式依赖 `A.so`）通常看不到 `A.so` 的符号。
   - `RTLD_GLOBAL`：将 `A.so` 导出的符号放进全局符号范围，供后续加载的其他库解析引用。

> **不要误解 `RTLD_LOCAL`**：它控制的是“后续其他库能否在全局范围查到我”，**并不会删除 `A.so` 自身的导出符号**。拿着 `A.so` 的 `handle` 调用 `dlsym(handle, "导出符号名")`，依然可以正常查到；而且它也无法保证插件之间彻底隔离（例如共享依赖库或全局状态依然可能互相影响）。

### 3.3 编译并实测：不重编宿主动态切换插件

进入本实验目录并编译（本容器为 glibc 2.35，自 glibc 2.34 起 `libdl` 已并入 `libc.so.6`，[Makefile](Makefile) 仍保留 `-ldl` 以兼容旧发行版及老版嵌入式工具链）：

```bash
cd /home/debug-learning-lab/labs/02-elf-and-linking/05-dlopen-and-symbol-visibility
make
```

生成目录如下：

```text
build/
├── host                              # 宿主程序（不链接任何插件）
└── plugins/
    ├── libplugin_upper_default.so    # 插件 1（默认可见性编译，对照组 A）
    ├── libplugin_upper_hidden.so     # 插件 1（加 -fvisibility=hidden 编译，对照组 B）
    └── libplugin_reverse.so          # 插件 2（字符串反转插件）
```

先验证 `build/host` 的 `DT_NEEDED` 中确实没有任何插件：

```bash
readelf -d ./build/host | grep NEEDED
```

真实输出：

```text
 0x0000000000000001 (NEEDED)             Shared library: [libc.so.6]
```

再分别加载两个完全不同的插件，并测试传入不存在路径时的优雅错误处理：

```bash
./build/host ./build/plugins/libplugin_upper_hidden.so "Hello SysLab"
./build/host ./build/plugins/libplugin_reverse.so "Hello SysLab"
./build/host ./build/plugins/not_exist.so "Hello"
```

真实输出：

```text
[host] loaded plugin : ./build/plugins/libplugin_upper_hidden.so
[host] plugin name   : upper-plugin (v1)
[host] input         : Hello SysLab
[host] output        : HELLO SYSLAB (letters=11)
[host] unloaded plugin

[host] loaded plugin : ./build/plugins/libplugin_reverse.so
[host] plugin name   : reverse-plugin (v1)
[host] input         : Hello SysLab
[host] output        : baLsyS olleH
[host] unloaded plugin

[host] dlopen("./build/plugins/not_exist.so") failed: ./build/plugins/not_exist.so: cannot open shared object file: No such file or directory
```

---

## 四、换个视角：为什么需要符号可见性控制（`-fvisibility=hidden`）？

现在从“插件使用者”切换到 **“动态库 / 插件开发者”** 的视角。

看看插件 1 的多文件结构——它由 [plugin_upper.c](plugin_upper.c) 和 [plugin_helper.c](plugin_helper.c) 两个源文件一起编译而成：

- `plugin_name()`、`plugin_process()`：计划对外公开的正式接口；
- `to_upper_ascii()`：只在 `plugin_upper.c` 内部用，已加上 `static`；
- `helper_count_letters()`：定义在 `plugin_helper.c`，需要被 `plugin_upper.c` **跨文件调用**；
- `g_helper_calls`：`plugin_helper.c` 里的内部统计变量。

### 4.1 痛点现场：默认可见性把内部实现全暴露了

先查看不加可见性选项编出的对照组 A（`libplugin_upper_default.so`）导出了哪些动态符号：

```bash
nm -D --defined-only ./build/plugins/libplugin_upper_default.so
```

真实输出：

```text
000000000000404c B g_helper_calls
00000000000012e1 T helper_count_letters
00000000000011ba T plugin_name
00000000000011cb T plugin_process
```

用宿主的 `--probe` 开关尝试从外部通过 `dlsym()` 直接调用内部函数：

```bash
./build/host --probe ./build/plugins/libplugin_upper_default.so "Hello SysLab"
```

真实输出：

```text
[host] loaded plugin : ./build/plugins/libplugin_upper_default.so
[host] plugin name   : upper-plugin (v1)
[host] input         : Hello SysLab
[host] output        : HELLO SYSLAB (letters=11)
[host] [LEAKED!] helper_count_letters("Hello SysLab") = 11
[host] unloaded plugin
```

哪怕我们只想公开 `plugin_name` 和 `plugin_process`，外部依然能通过 `dlsym` 把 `helper_count_letters` 调出来，甚至可以拿到 `g_helper_calls` 的地址直接改写。

**全部加上 `static` 不就行了吗？**
不行！`g_helper_calls` 如果只在本文件使用确实可以加 `static`，但 `helper_count_letters()` 一旦加上 `static`，就会被限制在 `plugin_helper.c` 单个翻译单元内，`plugin_upper.c` 链接时会直接报 `undefined reference`。

于是我们需要一种介于 `static` 和公开导出之间的中间层：**允许同一个 `.so` 内跨 `.c` 文件链接，但禁止向 `.so` 外部按符号名导出** —— 这就是 **`hidden` 可见性**。

### 4.2 标准“白名单”写法与三层作用域对照

工程上推荐采用 **“默认全隐藏 + 公开 API 白名单放行”** 两步法：

1. **在头文件 [plugin_api.h](plugin_api.h) 中用宏标记白名单接口**：
   ```c
   #define SYSLAB_API __attribute__((visibility("default")))

   SYSLAB_API const char *plugin_name(void);
   SYSLAB_API int plugin_process(const char *input, char *out, size_t out_size);
   ```
2. **在 [Makefile](Makefile) 编译 `.so` 时全局开启 `-fvisibility=hidden`**：
   ```bash
   gcc -Wall -Wextra -g -O0 -fPIC -fvisibility=hidden -shared plugin_upper.c plugin_helper.c -o build/plugins/libplugin_upper_hidden.so
   ```

最终这个插件内部四种符号的可见边界非常清晰：

```mermaid
flowchart TD
    EXT["外部主程序（dlsym）"]

    subgraph SO["libplugin_upper_hidden.so"]
        PUB["plugin_process（DEFAULT 公开）"]
        ST["to_upper_ascii（static 文件私有）"]
        H1["helper_count_letters（HIDDEN 库内共享）"]
        H2["g_helper_calls（HIDDEN 库内私有）"]
        PUB --> ST
        PUB --> H1
        H1 --> H2
    end

    EXT -->|"允许按名查找"| PUB
    EXT -.->|"无法按名查到该定义"| H1
    EXT -.->|"无法按名查到该定义"| H2

    style PUB fill:#dcfce7,stroke:#16a34a,color:#14532d
    style H1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style H2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style ST fill:#f1f5f9,stroke:#64748b,color:#1e293b
```

| 声明方式 | 当前 `.c` 文件使用 | 同 `.so` 跨 `.c` 文件使用 | 外部按符号名查找该定义 | 概念定位 |
|---|---|---|---|---|
| `static` | 可以 | 不能 | 不能 | 文件级私有 |
| `hidden` 全局符号 | 可以 | **可以** | **不能** | 动态库级私有 |
| 显式导出的 `default` 符号 | 可以 | 可以 | **可以** | 动态库公开接口 |

> **严谨提示**：隐藏符号的主要作用是 **收紧对外 ABI 接口边界、避免多库同名符号冲突与优化内部调用**；它用于控制符号解析，不能当作防止恶意代码读写进程内存的安全隔离沙箱。

### 4.3 为什么 `hidden` 既能跨 `.c` 链接，又不会进 `.dynsym`？

回到 [实验 02](../02-symbols-and-relocation/) 学过的 ELF 符号表字段，重点看 `Bind`（绑定属性）与 `Vis`（可见性）两列：

| 定义方式（在 `.o` 目标文件中） | `Bind` | `Vis` |
|---|---|---|
| `static` 函数 / 变量 | `LOCAL` | `DEFAULT` |
| 普通未隐藏全局符号 | `GLOBAL` | `DEFAULT` |
| `-fvisibility=hidden` 隐藏全局符号 | **`GLOBAL`** | **`HIDDEN`** |

秘密全在 **`GLOBAL + HIDDEN`** 这个组合里：

```mermaid
flowchart TD
    O1["plugin_upper.o（引用 helper_count_letters）"] --> LD["静态链接器 ld"]
    O2["plugin_helper.o（定义：Bind=GLOBAL, Vis=HIDDEN）"] --> LD
    LD --> SO["libplugin_upper_hidden.so"]
    SO --> SYM[".symtab（转为 LOCAL，保留以便调试）"]
    SO --> DYN[".dynsym（不导出该函数与变量）"]

    style O2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style SO fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style DYN fill:#dcfce7,stroke:#16a34a,color:#14532d
```

- 在 `.o` 阶段，因为 `Bind` 依然是 **`GLOBAL`**，`ld` 合并多个 `.o` 时可以顺利完成跨文件链接；
- 打包进 `.so` 后，`ld` 看到 `Vis = HIDDEN`，便将其从运行时动态符号表 `.dynsym` 中剔除，只在调试符号表 `.symtab` 中转为 `LOCAL` 保留。

立刻用 `nm -D`、`--probe` 和 `readelf -sW` 验证对照组 B：

```bash
nm -D --defined-only ./build/plugins/libplugin_upper_hidden.so
./build/host --probe ./build/plugins/libplugin_upper_hidden.so "Hello SysLab"
```

真实输出：

```text
# nm -D 只剩两个白名单公开 API！
000000000000119a T plugin_name
00000000000011ab T plugin_process

# --probe 探测内部函数被拦截，无法通过 dlsym 查到：
[host] loaded plugin : ./build/plugins/libplugin_upper_hidden.so
[host] plugin name   : upper-plugin (v1)
[host] input         : Hello SysLab
[host] output        : HELLO SYSLAB (letters=11)
[host] dlsym("helper_count_letters") failed: ./build/plugins/libplugin_upper_hidden.so: undefined symbol: helper_count_letters
[host] [HIDDEN]  helper_count_letters is hidden from external dlsym()
[host] unloaded plugin
```

用 `readelf -sW ./build/plugins/libplugin_upper_hidden.so | grep -E "Symbol table|helper_count_letters|g_helper_calls"` 还可以看到它们在 `.dynsym` 中查无此人，但在 `.symtab` 中仍保留为 `LOCAL` 方便 GDB 调试。

---

## 五、为什么 `hidden` 能优化动态库内部的 GOT 和 PLT？

这一节把符号可见性和 [实验 03](../03-shared-lib-and-pic/) 的 GOT / PLT 彻底焊在一起。要理解为什么 `hidden` 能带来底层代码优化，先问一个最直击本质的问题：

> **`plugin_process()`、`helper_count_letters()` 和 `g_helper_calls` 明明都在同一个 `.so` 内部，为什么默认编译时访问自己家的变量和函数，竟然也要绕道 GOT 和 PLT？**

### 5.1 根因回顾：默认 ELF 规则下的符号抢占

假设主程序（或先加载的其他库）里也定义了同名的 `g_helper_calls` 或 `helper_count_letters()`，并参与了动态符号解析。此时整个进程里就会同时存在两份同名定义：

```mermaid
flowchart TD
    subgraph MAIN["主程序（或其他先加载的模块）"]
        M1["同名全局变量 g_helper_calls"]
        M2["同名函数 helper_count_letters()"]
    end

    subgraph SO["动态库 libplugin_upper_default.so"]
        S1["本库 g_helper_calls"]
        S2["本库 helper_count_letters()"]
        S3["plugin_process()"]
    end

    S3 -.->|"可能被主程序抢占"| M2
    S3 -.->|"也可能调用自己"| S2

    style M1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style M2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S2 fill:#fef3c7,stroke:#d97706,color:#78350f
```

在默认 ELF 动态链接规则下，**主程序中的同名符号可以抢占动态库内部的默认可见定义（Symbol Interposition）**。因此编译动态库时，编译器和链接器根本无法提前断定：
- `helper_count_letters()` 运行时究竟该跳去自己库，还是跳去主程序？
- `g_helper_calls` 运行时究竟该读写自己库的数据段，还是读写主程序的数据段？

> **纠偏提醒**：GOT 的作用是保存动态解析后的最终地址，**它并不保证动态库一定访问自己的全局变量**——恰恰因为运行时的目标存在不确定性，才需要 GOT 和 PLT 留出一层运行时中转。

### 5.2 `hidden` 为什么能省去 GOT？（变量访问实测）

来看 `helper_count_letters()` 中执行 `g_helper_calls++` 的汇编对照：

```bash
objdump -d ./build/plugins/libplugin_upper_default.so | sed -n '/<helper_count_letters>:/,+12p'
objdump -d ./build/plugins/libplugin_upper_hidden.so  | sed -n '/<helper_count_letters>:/,+12p'
```

**情况一：未隐藏（默认可见性）** —— 用 C 伪代码理解，相当于 `int *ptr = GOT[g_helper_calls]; (*ptr)++;`，必须先从 `.got` 取指针再解引用：

```mermaid
flowchart LR
    A["执行 g_helper_calls++"] --> B["查 .got 槽位 0x3fe0"] --> C["取得变量最终地址"] --> D["解引用读写变量"]

    style B fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

真实汇编（`libplugin_upper_default.so`）：

```text
    12f8:	48 8b 05 e1 2c 00 00 	mov    0x2ce1(%rip),%rax        # 从 .got[0x3fe0] 取指针
    12ff:	8b 00                	mov    (%rax),%eax              # 解引用读出数值
    1301:	8d 50 01             	lea    0x1(%rax),%edx
    1304:	48 8b 05 d5 2c 00 00 	mov    0x2cd5(%rip),%rax        # 再查一次 .got[0x3fe0]
    130b:	89 10                	mov    %edx,(%rax)              # 解引用写回
```

**情况二：使用 `-fvisibility=hidden` 隐藏后** —— 明确禁止外部抢占，确定一定访问本库内的 `g_helper_calls`，在当前 x86-64 环境下直接用 `RIP` 相对寻址读写：

```mermaid
flowchart LR
    A["执行 g_helper_calls++"] --> B["直接 RIP 相对寻址 0x4044"] --> C["直接读写变量"]

    style B fill:#dcfce7,stroke:#16a34a,color:#14532d
```

真实汇编（`libplugin_upper_hidden.so`）：

```text
    12d8:	8b 05 66 2d 00 00    	mov    0x2d66(%rip),%eax        # 直接读 0x4044 <g_helper_calls>
    12de:	83 c0 01             	add    $0x1,%eax
    12e1:	89 05 5d 2d 00 00    	mov    %eax,0x2d5d(%rip)        # 直接写回 0x4044 <g_helper_calls>
```

> **自然追问：动态库每次加载到内存的基址都不固定，隐藏之后为什么还能直接访问？**
> 回到实验 03 的 PIC 原理：假设库内某条指令下一行偏移是 `0x1000`，`g_helper_calls` 偏移是 `0x3000`，两者的相对距离恒为 `0x2000`：
>
> | 加载基址 | 下一条指令地址 | 变量地址 | 相对距离 |
> |---:|---:|---:|---:|
> | `0x10000` | `0x11000` | `0x13000` | **`0x2000`** |
> | `0x50000` | `0x51000` | `0x53000` | **`0x2000`** |
> | `0x80000` | `0x81000` | `0x83000` | **`0x2000`** |
>
> 绝对地址在变，但 **同一个 `.so` 内部的相对距离永远不变**，因此直接 `RIP` 相对寻址 **依然是完全合格的 PIC 位置无关代码**。

### 5.3 `hidden` 为什么能省去 PLT？（函数调用实测）

函数调用是完全相同的道理。直接同屏对比 `plugin_process()` 里的 `call` 指令：

```bash
objdump -d ./build/plugins/libplugin_upper_default.so | grep -E "call.*(helper_count_letters|to_upper_ascii|snprintf)"
objdump -d ./build/plugins/libplugin_upper_hidden.so  | grep -E "call.*(helper_count_letters|to_upper_ascii|snprintf)"
```

真实输出：

```text
# 未隐藏（libplugin_upper_default.so）：helper_count_letters 被迫经由 @plt 间接调用
    1224:	e8 70 ff ff ff       	call   1199 <to_upper_ascii>
    128b:	e8 30 fe ff ff       	call   10c0 <helper_count_letters@plt>
    12c6:	e8 e5 fd ff ff       	call   10b0 <snprintf@plt>

# 隐藏后（libplugin_upper_hidden.so）：helper_count_letters 变为直接相对调用，跳过 PLT！
    1204:	e8 70 ff ff ff       	call   1179 <to_upper_ascii>
    126b:	e8 51 00 00 00       	call   12c1 <helper_count_letters>
    12a6:	e8 f5 fd ff ff       	call   10a0 <snprintf@plt>
```

```mermaid
flowchart LR
    subgraph A["未隐藏（典型默认配置）"]
        A1["plugin_process()"] --> A2["helper_count_letters@plt"] --> A3[".got.plt"] --> A4["实际函数地址"]
    end

    subgraph B["使用 hidden 隐藏后"]
        B1["plugin_process()"] -->|"库内直接相对调用"| B2["helper_count_letters()"]
    end

    style A2 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style A3 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style B2 fill:#dcfce7,stroke:#16a34a,color:#14532d
```

注意观察最后一行：**`call 10a0 <snprintf@plt>` 依然存在**。因为 `snprintf` 定义在外部 `libc.so.6` 里，隐藏插件自身的内部符号只能减少 **本库内部符号** 的 GOT / PLT 开销与动态重定位条目（`readelf -rW` 可见 `g_helper_calls` 的 `R_X86_64_GLOB_DAT` 和 `helper_count_letters` 的 `R_X86_64_JUMP_SLOT` 均已消失），并不会消除对外部依赖库的 PLT。（说明：上述反汇编对应本实验的典型 x86-64 编译配置，具体指令形态也会受编译优化和链接选项影响。）

### 5.4 `static` 与 `hidden` 的优化原理一样吗？

**完全一样！** 两者都能让编译器和链接器确认“内部引用不会被外部同名符号抢占”，从而直接相对寻址/调用；唯一区别在于是否允许同 `.so` 内跨 `.c` 文件链接：

| 特性 | `static` | `hidden` |
|---|---|---|
| 防止外部符号抢占 | 是 | 是 |
| 可直接相对寻址 / 相对调用 | 是 | 是 |
| 同一动态库内跨 `.c` 文件引用 | **不能** | **可以** |

用一张因果图彻底锁死这一节的核心逻辑：**GOT 和 PLT 在这里存在的原因是“最终目标存在不确定性”；`hidden` 消除了这种不确定性，间接层便自然省去。**

```mermaid
flowchart TD
    A["默认可见的全局符号"] --> B["可能被外部同名符号抢占"] --> C["最终访问目标不确定"] --> D["通常需要 GOT / PLT 间接访问"]
    E["hidden 隐藏符号"] --> F["禁止外部同名符号抢占"] --> G["确定使用本库内部定义（相对距离固定）"] --> H["可直接相对寻址与相对调用"]

    style D fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style H fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

## 六、把插件框架与前序知识串成全景图（附三个实战避坑点）

一个规范的 Linux / 嵌入式插件系统，整体架构就是下面这张图：

```mermaid
flowchart TD
    APP["主程序 host"] --> DL["dlopen 加载插件"]
    DL --> DS["dlsym 查询公开接口地址"]
    DS --> FP["通过函数指针调用"]

    subgraph SO["插件 .so（编译开启 -fvisibility=hidden）"]
        PUB["公开 API（visibility default）"]
        HID["跨文件内部函数（visibility hidden）"]
        ST["单文件内部函数（static）"]
        VAR["内部全局变量（hidden 或 static）"]
        PUB --> HID
        PUB --> ST
        HID --> VAR
    end

    FP --> PUB
    HID --> LIBC["外部 libc 函数（如 snprintf，仍可能经 PLT）"]

    style PUB fill:#dcfce7,stroke:#16a34a,color:#14532d
    style HID fill:#fef3c7,stroke:#d97706,color:#78350f
    style VAR fill:#fef3c7,stroke:#d97706,color:#78350f
    style ST fill:#f1f5f9,stroke:#64748b,color:#1e293b
    style LIBC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

实际落地时，顺手记住三个高频避坑点：

1. **C++ 写插件必须加 `extern "C"`**：防止 [实验 02](../02-symbols-and-relocation/) 的 Name Mangling 把 `plugin_process` 改编成 `_Z14plugin_processPKcPcm`，导致宿主 `dlsym(handle, "plugin_process")` 查找失败。
2. **`dlopen(path, flags)` 路径带 `/` 与不带 `/` 的区别**：呼应 [实验 04](../04-loader-rpath-and-soname/)——传入带 `/` 的路径（如 `./build/plugins/xxx.so`）直接按该路径打开；传入不带 `/` 的裸文件名（如 `"libfoo.so"`）时，`ld.so` 会按实验 04 的搜索规则（`RPATH` / `LD_LIBRARY_PATH` / `RUNPATH` / 缓存 / 系统目录）去查找。
3. **插件需要反调宿主函数时**：普通可执行文件默认不把自己的全局函数导出到 `.dynsym`，编译宿主时需加上 **`-rdynamic`**（或更整洁地把宿主回调指针封装成结构体传给插件初始化函数）。

---

## 七、核心浓缩与动手练习

### 7.1 四句话收束全篇

1. `dlopen` 负责按需加载动态库，`dlsym` 负责查符号拿入口地址，最后通过 **函数指针** 完成调用。
2. **延迟绑定** 推迟的是“函数地址的解析”，**`dlopen`** 推迟的是“整个动态库的加载”。
3. `static` 解决文件级私有，`hidden` 解决 **同库跨文件共享、对外不导出** 的库级私有。
4. 隐藏符号消除了外部符号抢占的可能，让本库内部引用在保持 PIC 的同时直接相对寻址与相对调用，省去多余的 GOT / PLT 开销。

### 7.2 动手练习

1. **查看 `.o` 中的 `GLOBAL HIDDEN`**：执行 `gcc -fPIC -fvisibility=hidden -c plugin_helper.c -o /tmp/helper.o && readelf -sW /tmp/helper.o | grep helper`，确认 `Bind=GLOBAL`、`Vis=HIDDEN`，再与 `libplugin_upper_hidden.so` 的 `.symtab` 和 `.dynsym` 对照（验证完删除 `/tmp/helper.o`）。
2. **透视 `dlopen` 的初始化与卸载时机**：执行 `LD_DEBUG=libs ./build/host ./build/plugins/libplugin_reverse.so "SysLab" 2>&1 | grep -E "calling init|calling fini|libplugin"`，观察插件在 `dlopen()` 时触发 `init`、在 `dlclose()` 时触发 `fini`。
3. **实测 `RTLD_NOW` 与 `RTLD_LAZY` 的差别**：在 `/tmp/ghost.c` 中写入带运行时条件的未定义外部函数引用（注意：**不要写成 `if (0)`**，因为即便在 `-O0` 下 GCC 也会优化删掉恒假分支导致不生成重定位记录）：
   ```c
   extern void ghost_fn(void);
   void trigger(int enable) {
       if (enable) {
           ghost_fn();
       }
   }
   ```
   用 `gcc -O0 -fPIC -shared /tmp/ghost.c -o /tmp/libghost.so` 编译后，分别用 `RTLD_NOW` 和 `RTLD_LAZY` 调用 `dlopen("/tmp/libghost.so", ...)`，观察前者在 `dlopen` 时立刻报 `undefined symbol: ghost_fn`，而后者加载成功（仅当实际以 `enable=1` 触发调用时才会失败）。
4. **体验 `-rdynamic` 插件反调宿主**：在 `host.c` 新增一个全局函数 `void host_log(const char *msg)` 并让插件调用它；先不加 `-rdynamic` 编译 `host`，观察 `dlopen(..., RTLD_NOW)` 报 `undefined symbol: host_log`，加上 `-rdynamic` 重编 `host` 后再次运行验证成功。

---

## 下一步

到这里，我们已经把 ELF 从磁盘结构、符号重定位、动态库加载到插件机制与可见性控制全部打通。但在生产环境和嵌入式固件发布时，交付出去的可执行程序和 `.so` 往往会通过 `strip` **剥离调试信息与 `.symtab`** 来减小体积——如果线上崩溃只留下一串十六进制地址，怎么在不影响发布包体积的前提下，把崩溃地址精准反查回源码行号？

下一节 **实验 06 · 调试信息分离（`objcopy` / `strip`）、`Build ID` 与 `addr2line` 崩溃定位** 将作为本模块的收官实战。

返回模块首页：[02 - ELF、符号与动态链接排障](../README.md)
