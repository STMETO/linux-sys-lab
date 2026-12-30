# 实验 02：生命周期灾难 —— UAF、作用域悬垂指针、Double-Free 与隔离区机制

> **目标**：看清堆内存释放后为什么普通分配器会立即复用旧地址导致静默数据篡改；掌握 ASan 的 **隔离区（Quarantine）延迟复用** 与 **`fd` / `f8` / `f5` 生命周期毒化机制**；学会精读 `heap-use-after-free` 的三段调用栈，一次打通 `double-free`、`bad-free`、`stack-use-after-scope` 与 `stack-use-after-return` 五类生命周期故障排障。
>
> **预计耗时**：40 ~ 55 分钟
>
> **前置实验**：[实验 01：为什么越界没崩溃？ASan 影子内存原理与堆/栈/全局越界排障](../01-asan-shadow-and-overflow/)

---

## 一、小背景与实验代码速览

### 1.1 先把普通版跑一遍：明明 `is_admin = 0`，怎么自动变成了 `1`？

实验 01 解决的是 **空间边界错误**（下标超出了数组左右边界）。而在真实 C 工程里，还有一类更隐蔽的 **时间生命周期错误**：访问的偏移完全在合法范围内，但那块内存 **已经被 `free()` 释放，或者已经离开了它的栈生命周期**——此时残留的旧指针称为 **悬垂指针（Dangling Pointer）**。

先把本实验不带 ASan 的普通程序 `lifetime_raw` 编译出来，依次跑 `uaf`、`scope`、`return` 三个场景：

```bash
cd /home/debug-learning-lab/labs/04-memory/02-uaf-scope-and-double-free
make
./lifetime_raw uaf
./lifetime_raw scope
./lifetime_raw return
```

运行输出：

```text
[uaf] sess=0x5dd329baa2a0, job=0x5dd329baa2a0
[uaf] dangling sess->is_admin = 1 (exit without crash!)
[scope] saved_ptr[0] = 11 (exit without crash!)
[return] dangling[0] = 100 (exit without crash!)
```

仔细看前两行输出，这就是线上最危险的 **Use-After-Free（UAF，释放后使用）** 现场：

1. 程序先给普通用户申请了 `UserSession *sess`（设 `is_admin = 0`），随后关闭会话调用了 `free(sess)`，但忘了把 `sess` 置为 `NULL`；
2. 紧接着程序申请了另一个同样 8 字节的结构体 `BgJob *job`，并设置 `job->priority = 1`；
3. 看打印出来的两个指针地址：**`sess` 和 `job` 竟然一模一样（都是 `0x5dd329baa2a0`）！** 当后续代码误用旧指针读取 `sess->is_admin` 时，直接把 `job->priority` 的 `1` 读了出来——普通用户凭空变成了管理员，全程零崩溃、退出码 `0`！

### 1.2 先看懂实验代码的 5 个故障场景与关键行号

[Makefile](Makefile) 同样编译了普通版 `lifetime_raw` 和开启 `-O1 -fsanitize=address -fno-omit-frame-pointer` 的 `lifetime_asan`。快速浏览 [lifetime_demo.c](lifetime_demo.c) 的 5 个函数与关键行号：

```c
// 两个大小同为 8 字节的结构体：偏移 +4 处分别是 is_admin 和 priority
 5  typedef struct { int user_id; int is_admin; } UserSession;
10  typedef struct { int job_id;  int priority; } BgJob;

// 辅助释放函数：第 19 行调用 free(s)
16  static void close_session(UserSession *s) { free(s); }

// ① 场景 uaf（第 24 ~ 44 行）：第 26 行 malloc -> 第 31 行 close_session 释放
//    -> 第 34 行申请新对象 job -> 第 41 行仍通过旧指针读取 sess->is_admin！
24  static void demo_uaf(void) { ... }

// ② 场景 double（第 48 ~ 57 行）：第 55 行 close_session 已释放，第 56 行又重复 free(sess)
48  static void demo_double_free(void) { ... }

// ③ 场景 badfree（第 60 ~ 74 行）：第 70 行 malloc(32)，第 72 行指针偏移 buf + 8 后传给第 63 行 free()
68  static void demo_invalid_free(void) { ... }

// ④ 场景 scope（第 78 ~ 89 行）：if 大括号内定义 local_cfg[4]（第 83 行），出大括号后在第 88 行读取
78  static void demo_use_after_scope(int flag) {
80      const int *saved_ptr = NULL;
82      if (flag > 0) {
83          int local_cfg[4] = {11, 22, 33, 44};
84          saved_ptr = local_cfg;
85      }   // <-- 离开大括号，local_cfg 生命周期结束
88      printf("[scope] saved_ptr[0] = %d ...\n", saved_ptr[0]);
89  }

// ⑤ 场景 return（第 93 ~ 108 行）：子函数第 95 行局部数组 frame_cfg[4] 地址逃逸，返回后在第 107 行读取
93  static void leak_frame_addr(const int **out_ptr) {
95      int frame_cfg[4] = {100, 200, 300, 400};
96      *out_ptr = frame_cfg;
97  }
```

---

## 二、底层原理：为什么普通 `free` 会掩盖问题，而 ASan 能抓现行？

### 2.1 堆隔离区（Quarantine）+ `fd` 影子毒化

在默认 glibc 分配器（`ptmalloc`）里，为了追求速度与 CPU 缓存局部性，刚 `free()` 的小内存块会直接放进当前线程的空闲缓存链表（如 `tcache`），下一次申请同尺寸内存时 **立刻原址复用**。一旦复用，这块内存又变回了合法状态，不仅不会崩溃，还会引发新旧对象互相踩数据的灵异故障。

开启 ASan 后，`__interceptor_free` 彻底改变了释放流程：

```mermaid
flowchart TD
    subgraph GLIBC["普通 malloc / free（立即复用，掩盖 UAF）"]
        G1["free(sess)"] --> G2["直接放回 tcache 空闲链表"]
        G2 --> G3["下次 malloc(8) 立刻拿到同一地址！新旧指针混用同一块内存"]
    end

    subgraph ASAN["ASan 分配器（隔离区延迟复用 + fd 毒化）"]
        A1["free(sess)"] --> A2["将 sess 的影子字节从 00 毒化为 fd"]
        A2 --> A3["放进 Quarantine 隔离队列暂不复用（下次 malloc 分配全新地址）"]
        A3 --> A4["旧指针一旦读写 fd 区域，插桩指令当场报警拦截！"]
    end

    style G1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style G3 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
    style A1 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style A2 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style A3 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style A4 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

- **影子字节改写为 `fd`**：8 字节的 `UserSession` 原本在影子内存里记为 `00`（合法），`free()` 的一瞬间被改成 **`fd`（`Freed heap region`）**；
- **Quarantine 隔离队列**：被释放的块不会马上归还给空闲池，而是先进先出地关进一块隔离区（默认总容量约 **256 MB**），强制后续的 `malloc(sizeof(BgJob))` 分配另一块全新地址。
- **客观边界**：隔离区容量不是无限的。如果在 `free(sess)` 之后程序又连续释放了超过 256 MB 的其他堆块，最老的 `sess` 最终会被挤出隔离区重新参与分配（排查超长跨度 UAF 时可通过 `ASAN_OPTIONS=quarantine_size_mb=512` 调大隔离区）。

### 2.2 栈生命周期毒化：`f8`（出局部块）与 `f5`（假栈 Fake Stack）

栈变量没有调用 `free()`，ASan 怎么知道它什么时候过期？分两种情况：

| 栈悬垂类型                           | 触发时机                                                     | 影子毒化字节     | 默认是否开启及原因                                                                                                                                                                                                               |
| ------------------------------------ | ------------------------------------------------------------ | ---------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **`stack-use-after-scope`**  | 指针逃逸出 `if` / `for` / `{}` 局部代码块              | **`f8`** | **默认开启**：编译器只需在跨过 `}` 时插入一条把影子字节写成 `f8` 的指令，开销极小                                                                                                                                      |
| **`stack-use-after-return`** | 子函数 `return` 返回后，父函数继续读写子函数的局部变量地址 | **`f5`** | **运行期默认关闭**：真实硬件栈在返回后马上要给其他函数用，不能随便毒化；ASan 必须把可能逃逸的栈帧改分配到一块独立的 **Fake Stack（假栈）** 上再标 `f5`，需传 `ASAN_OPTIONS=detect_stack_use_after_return=1` 启用 |

---

## 三、堆生命周期故障实战：UAF、Double-Free 与 Invalid-Free

### 3.1 `heap-use-after-free` 输出逐行拆解

运行 ASan 版本的 `uaf` 场景：

```bash
./lifetime_asan uaf
```

核心输出如下：

```text
=================================================================
==2046575==ERROR: AddressSanitizer: heap-use-after-free on address 0x502000000014 at pc 0x5c185e5069f1 bp 0x7ffc944691e0 sp 0x7ffc944691d0
READ of size 4 at 0x502000000014 thread T0
    #0 0x5c185e5069f0 in demo_uaf .../lifetime_demo.c:41
    #1 0x5c185e506a9d in main .../lifetime_demo.c:115

0x502000000014 is located 4 bytes inside of 8-byte region [0x502000000010,0x502000000018)
freed by thread T0 here:
    #0 0x74eb97787537 in __interceptor_free ...
    #1 0x5c185e5064c2 in close_session .../lifetime_demo.c:19
    #2 0x5c185e5068fe in demo_uaf .../lifetime_demo.c:31

previously allocated by thread T0 here:
    #0 0x74eb97787887 in __interceptor_malloc ...
    #1 0x5c185e50689f in demo_uaf .../lifetime_demo.c:26

SUMMARY: AddressSanitizer: heap-use-after-free .../lifetime_demo.c:41 in demo_uaf
Shadow bytes around the buggy address:
=>0x0a047fff8000: fa fa[fd]fa fa fa 00 fa fa fa fa fa fa fa fa fa
```

逐行拆解上面每一条语句的含义：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `==2046575==ERROR: AddressSanitizer: heap-use-after-free on address 0x502000000014 at pc ... bp ... sp ...` | `==2046575==` 是当前进程 PID；错误定性为 **堆释放后使用（`heap-use-after-free`）**；出错内存地址为 `0x502000000014`，后面顺带给出了出错瞬间 CPU 的指令指针 `pc`、栈帧基址 `bp` 与栈顶 `sp` |
| `READ of size 4 at 0x502000000014 thread T0` | **第 1 段（案发动作）**：主线程 `T0` 试图从地址 `0x502000000014` **读取 4 个字节**（正好对应 `int` 类型的 `sess->is_admin`） |
| `#0 ... in demo_uaf .../lifetime_demo.c:41` / `#1 ... in main ...:115` | 案发调用栈：由 `main` 第 115 行调进 `demo_uaf`，具体在 **第 41 行**（`printf(..., sess->is_admin)`）踩了雷 |
| `0x502000000014 is located 4 bytes inside of 8-byte region [0x502000000010,0x502000000018)` | 定位受害堆块：这块堆内存长 8 字节，区间 `[...10, ...18)`（`...10 ~ ...13` 是 `user_id`，`...14 ~ ...17` 是 `is_admin`）。注意措辞是 **`4 bytes inside`**（在块内部偏移 4 字节，不是越界，而是访问了已死内存） |
| `freed by thread T0 here:` + `#0 __interceptor_free` → `#1 close_session:19` → `#2 demo_uaf:31` | **第 2 段（释放现场）**：`__interceptor_free` 表示被 ASan 接管的 `free()`；这块内存早在 `demo_uaf` 第 31 行调用 `close_session`（第 19 行）时就已经被 `T0` 释放掉了 |
| `previously allocated by thread T0 here:` + `#0 __interceptor_malloc` → `#1 demo_uaf:26` | **第 3 段（诞生现场）**：追溯到这块内存最初是在 `demo_uaf` 第 26 行经 ASan 接管的 `__interceptor_malloc` 分配出来的 |
| `SUMMARY: AddressSanitizer: heap-use-after-free .../lifetime_demo.c:41 in demo_uaf` | 一行总结摘要，方便日志检索或 CI 自动化脚本抓取关键错误 |
| `=>0x0a047fff8000: fa fa[fd]fa fa fa 00 fa ...` | 影子内存地图：`=>` 标出出错行；左起 `fa fa` 是 16 字节左红区；方括号框住的 **`[fd]`** 是处于隔离区已释放的 8 字节 `sess`；再往右隔 3 个 `fa` 红区后出现的 **`00`** 正是第 34 行紧接着申请的 8 字节新对象 `BgJob *job`（证明 ASan 没有把旧地址复用给 `job`！） |

把报告里的三条调用栈按时间顺序反过来串起来，就是这块内存从生到死的完整时间线：

```mermaid
flowchart LR
    S3["③ previously allocated by（第 26 行 malloc 诞生）"] --> S2["② freed by（第 31 行调 close_session 第 19 行释放）"]
    S2 --> S1["① READ of size 4（第 41 行误读已释放的 is_admin 字段）"]

    style S3 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style S2 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S1 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

### 3.2 `double-free` 与 `bad-free` 输出逐行拆解

接着运行 `double`（双重释放）与 `badfree`（非法释放）两种 `free()` 误用场景：

```bash
./lifetime_asan double
./lifetime_asan badfree
```

#### ① 双重释放（`./lifetime_asan double`）

核心输出：

```text
=================================================================
==2046308==ERROR: AddressSanitizer: attempting double-free on 0x502000000010 in thread T0:
    #0 0x797674aa3537 in __interceptor_free ...
    #1 0x568a7d0b64ef in demo_double_free .../lifetime_demo.c:56
    #2 0x568a7d0b6ab4 in main .../lifetime_demo.c:117

0x502000000010 is located 0 bytes inside of 8-byte region [0x502000000010,0x502000000018)
freed by thread T0 here:
    #0 0x797674aa3537 in __interceptor_free ...
    #1 0x568a7d0b64c2 in close_session .../lifetime_demo.c:19
    #2 0x568a7d0b64e7 in demo_double_free .../lifetime_demo.c:55

previously allocated by thread T0 here:
    #0 0x797674aa3887 in __interceptor_malloc ...
    #1 0x568a7d0b64d7 in demo_double_free .../lifetime_demo.c:50

SUMMARY: AddressSanitizer: double-free ... in __interceptor_free
```

逐行解读：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `==2046308==ERROR: ... attempting double-free on 0x502000000010 in thread T0:` | 检测到主线程 `T0` 试图对地址 `0x502000000010` 进行 **第二次释放（`double-free`）**（ASan 检查其状态发现已处于已释放/隔离状态） |
| `#0 __interceptor_free` → `#1 demo_double_free:56` → `#2 main:117` | **第二次（多余的）`free()` 发生点**：在 `demo_double_free` 第 56 行 |
| `0x502000000010 is located 0 bytes inside of 8-byte region [0x...10, 0x...18)` | 传入的是这块 8 字节堆块的首地址（偏移 `0` 字节） |
| `freed by thread T0 here:` → `#1 close_session:19` → `#2 demo_double_free:55` | **第一次（合法的）`free()` 发生点**：第 55 行调用的 `close_session` 内部第 19 行早就把它释放过了 |
| `previously allocated by thread T0 here:` → `#1 demo_double_free:50` | 这块内存最初是在第 50 行 `malloc` 分配的 |
| `SUMMARY: AddressSanitizer: double-free ...` | 总结错误类型为 `double-free`（注：释放阶段出错，通常不再额外附带影子地图） |

#### ② 非法释放（`./lifetime_asan badfree`）

核心输出：

```text
=================================================================
==2046313==ERROR: AddressSanitizer: attempting free on address which was not malloc()-ed: 0x503000000048 in thread T0
    #0 0x7a665e503537 in __interceptor_free ...
    #1 0x5d23706544ff in release_payload .../lifetime_demo.c:63
    #2 0x5d237065451d in demo_invalid_free .../lifetime_demo.c:73
    #3 0x5d2370654abb in main .../lifetime_demo.c:119

0x503000000048 is located 8 bytes inside of 32-byte region [0x503000000040,0x503000000060)
allocated by thread T0 here:
    #0 0x7a665e503887 in __interceptor_malloc ...
    #1 0x5d237065450f in demo_invalid_free .../lifetime_demo.c:70

SUMMARY: AddressSanitizer: bad-free ... in __interceptor_free
```

逐行解读：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `attempting free on address which was not malloc()-ed: 0x503000000048` | 试图 `free()` 一个 **不是 `malloc` 直接返回首地址** 的指针 `0x503000000048`（传栈地址或全局变量地址也会报这句） |
| `#0 __interceptor_free` → `#1 release_payload:63` → `#2 demo_invalid_free:73` | 定位到是在第 73 行调用 `release_payload`、进而于第 63 行执行了非法 `free(ptr)` |
| `0x503000000048 is located 8 bytes inside of 32-byte region [0x...40, 0x...60)` | 一针见血指出原因：真正 `malloc(32)` 分配的首地址是 `0x...40`，而传入的 `0x...48` 落在块内部偏移 **8 字节** 处（对应第 72 行 `buf + 8`） |
| `allocated by thread T0 here:` → `#1 demo_invalid_free:70` | 原 32 字节堆块是在第 70 行申请的（修复方法就是把原首地址 `buf` 而不是偏移指针 `payload` 传给 `free()`） |
| `SUMMARY: AddressSanitizer: bad-free ...` | 总结错误类型为 `bad-free` |

---

## 四、栈悬垂指针实战：`use-after-scope` 与 `use-after-return`

除了堆上的 `free()`，C 语言还常把局部栈变量的地址赋给外部指针继续使用。两种栈悬垂指针的触发边界对比如下：

```mermaid
flowchart TD
    STK["把局部栈变量地址赋给外部指针"] --> C1["离开 if / for / {} 局部块（函数尚未返回）"]
    STK --> C2["子函数已经 return 返回（整个栈帧销毁）"]

    C1 --> R1["stack-use-after-scope（影子标 f8，默认直接抓获）"]
    C2 --> R2["stack-use-after-return（影子标 f5，需开启 detect_stack_use_after_return=1）"]

    style STK fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style C1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style C2 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style R1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style R2 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

### 4.1 离开局部 `{}` 作用域（`./lifetime_asan scope`）输出逐行拆解

直接运行 `scope` 模式（GCC 开启 `-fsanitize=address` 时默认已启用该检查）：

```bash
./lifetime_asan scope
```

核心输出：

```text
=================================================================
==2048072==ERROR: AddressSanitizer: stack-use-after-scope on address 0x7ffe7213ef70 at pc 0x5d36ae96d6f2 bp 0x7ffe7213ef40 sp 0x7ffe7213ef30
READ of size 4 at 0x7ffe7213ef70 thread T0
    #0 0x5d36ae96d6f1 in demo_use_after_scope .../lifetime_demo.c:88
    #1 0x5d36ae96dac7 in main .../lifetime_demo.c:121

Address 0x7ffe7213ef70 is located in stack of thread T0 at offset 32 in frame
    #0 0x5d36ae96d52f in demo_use_after_scope .../lifetime_demo.c:79

  This frame has 1 object(s):
    [32, 48) 'local_cfg' (line 83) <== Memory access at offset 32 is inside this variable
SUMMARY: AddressSanitizer: stack-use-after-scope .../lifetime_demo.c:88 in demo_use_after_scope
Shadow bytes around the buggy address:
=>0x10004e41fde0: 00 00 00 00 00 00 00 00 00 00 f1 f1 f1 f1[f8]f8
  0x10004e41fdf0: f3 f3 00 00 00 00 00 00 00 00 00 00 00 00 00 00
```

逐行解读这份报告：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `ERROR: AddressSanitizer: stack-use-after-scope on address 0x7ffe7213ef70` | 错误定性为 **离开作用域后使用栈内存（`stack-use-after-scope`）**；地址 `0x7ffe...` 位于主线程的正常硬件栈上 |
| `READ of size 4 at 0x7ffe7213ef70 thread T0` + `#0 demo_use_after_scope:88` | 案发动作：在 `demo_use_after_scope` 第 88 行（`saved_ptr[0]`）试图读取 4 字节 |
| `Address ... is located in stack of thread T0 at offset 32 in frame` + `#0 demo_use_after_scope:79` | 该地址位于 `demo_use_after_scope`（函数体起始于第 79 行）当前栈帧内偏移 `32` 字节处 |
| `[32, 48) 'local_cfg' (line 83) <== Memory access at offset 32 is inside this variable` | 锁定受害变量是第 83 行定义的 16 字节数组 `'local_cfg'`。注意与实验 01 对比：越界报告写的是 `overflows this variable`，而这里写的是 **`is inside this variable`**（偏移 `32` 明明在 `[32, 48)` 合法范围内部，却因为已出 `if` 大括号被拦下！） |
| `=>0x10004e41fde0: ... f1 f1 f1 f1[f8]f8` + 下一行 `f3 f3 ...` | 逐字节核对影子地图：`f1 f1 f1 f1` 是 32 字节栈左红区（偏移 `0 ~ 31`）；原本代表 16 字节 `local_cfg` 的两个 `00 00`，在跨过第 85 行 `}` 的瞬间被毒化成了 **`[f8]f8`（`Stack use after scope`）**；紧接着的 `f3 f3` 是 16 字节栈右红区 |

### 4.2 函数返回后使用栈内存（`detect_stack_use_after_return=1`）输出逐行拆解

先用默认参数跑一次 `return` 模式，再带上环境变量跑一次做对照：

```bash
# 1. 默认运行：未开启 Fake Stack，漏检！
./lifetime_asan return

# 2. 开启 detect_stack_use_after_return=1：启用假栈与 f5 毒化，当场抓获！
ASAN_OPTIONS=detect_stack_use_after_return=1 ./lifetime_asan return
```

第 1 条命令静默打印了 `[return] dangling[0] = 100 (exit without crash!)`；第 2 条命令的完整核心输出如下：

```text
=================================================================
==2048074==ERROR: AddressSanitizer: stack-use-after-return on address 0x7b5414246060 at pc 0x5eb3f084c862 bp 0x7ffcc09372b0 sp 0x7ffcc09372a0
READ of size 4 at 0x7b5414246060 thread T0
    #0 0x5eb3f084c861 in demo_use_after_return .../lifetime_demo.c:107
    #1 0x5eb3f084ca91 in main .../lifetime_demo.c:123

Address 0x7b5414246060 is located in stack of thread T0 at offset 32 in frame
    #0 0x5eb3f084c318 in leak_frame_addr .../lifetime_demo.c:94

  This frame has 1 object(s):
    [32, 48) 'frame_cfg' (line 95) <== Memory access at offset 32 is inside this variable
SUMMARY: AddressSanitizer: stack-use-after-return .../lifetime_demo.c:107 in demo_use_after_return
Shadow bytes around the buggy address:
=>0x0f6b02840c00: f1 f1 f1 f1 00 f3 f3 f3 f5 f5 f5 f5[f5]f5 f5 f5
```

逐行解读这份跨函数报告（重点留意它和第 4.1 节的三个不同之处）：

| 报告中的原始语句 | 逐行含义解读 |
|---|---|
| `ERROR: AddressSanitizer: stack-use-after-return on address 0x7b5414246060 ... sp 0x7ffcc09372a0` | 错误定性为 **函数返回后使用栈内存（`stack-use-after-return`）**。仔细对比两个地址：当前线程硬件栈顶 `sp` 在 `0x7ffc...`，而出错地址却在 `0x7b54...`——这是因为开启该选项后，ASan 把该局部变量挪到了独立分配的 **Fake Stack（假栈）** 内存池里 |
| `READ of size 4 ...` + `#0 demo_use_after_return:107` | 案发动作发生在 **父函数 `demo_use_after_return` 第 107 行**（`dangling[0]`） |
| `Address ... is located in stack of thread T0 at offset 32 in frame` + `#0 leak_frame_addr:94` | **跨函数指认已销毁的栈帧**：注意这里的函数名已经变成了子函数 **`leak_frame_addr`（第 94 行）**——尽管它早就 `return` 退出了，ASan 依然记得这块假栈内存原本属于它的栈帧 |
| `[32, 48) 'frame_cfg' (line 95) <== Memory access at offset 32 is inside this variable` | 精准锁定受害对象是子函数第 95 行定义的 16 字节局部数组 `'frame_cfg'`，且第 107 行读取的偏移 `32` 正是 `frame_cfg[0]` |
| `=>0x0f6b02840c00: f1 f1 f1 f1 00 f3 f3 f3 f5 f5 f5 f5[f5]f5 f5 f5` | 影子地图对照：左侧 `f1 f1 f1 f1 00 f3 f3 f3` 是旁边仍在使用的另一个假栈槽位（64 字节）；右侧 **`f5 f5 f5 f5[f5]f5 f5 f5`** 是 `leak_frame_addr` 返回后被整块毒化成 **`f5`（`Stack after return`）** 的 64 字节废弃假栈帧，第 5 个字节 `[f5]` 正好对应偏移 `32 ~ 39` 的 `frame_cfg[0..1]`！ |

## 五、防范铁律、选项速查与动手练习

### 5.1 预防生命周期故障的三条工程习惯与常用选项

1. **明确所有权，释放后立即置空**：谁负责 `free(p)` 就在下一行紧跟 `p = NULL;`（对 `NULL` 解引用会立刻触发硬件 `SIGSEGV`，对 `NULL` 再次 `free(NULL)` 在 C 标准中是安全空操作，不会 double-free）；若跨函数释放，尽量传入二级指针 `close_session(&sess)` 由内部置空。
2. **保存原始分配首地址**：需要解析协议头偏移指针时，单独用游标变量 `char *cursor = buf + 8;`，永远保留 `buf` 原值专供 `free(buf)` 使用。
3. **局部栈地址绝不向上逃逸**：不要返回局部数组指针，也不要把局部结构体地址塞进全局链表或异步回调队列。

| 运行期 `ASAN_OPTIONS` 项                          | 示例                                                   | 作用                                                                              |
| --------------------------------------------------- | ------------------------------------------------------ | --------------------------------------------------------------------------------- |
| `detect_stack_use_after_return=1`                 | `ASAN_OPTIONS=detect_stack_use_after_return=1 ./app` | 开启 Fake Stack 捕获函数返回后的栈悬垂指针（影子字节 `f5`）                     |
| `quarantine_size_mb=512`                          | `ASAN_OPTIONS=quarantine_size_mb=512 ./app`          | 调大已释放堆块的全局隔离队列上限（默认 256 MB，配合线程本地隔离缓存延长保留时间） |
| `malloc_fill_byte=0xaa` / `free_fill_byte=0x55` | `ASAN_OPTIONS=free_fill_byte=0x55 ./app`             | 在分配或释放时自动填充特定字节，辅助暴露依赖旧残留数据的逻辑                      |

### 5.2 动手练习

1. **打印 ASan 启动时的影子内存虚拟地址空间总表**：执行 `ASAN_OPTIONS=verbosity=1 ./lifetime_asan uaf`，观察报告开头打印出来的 `HighMem`、`HighShadow`、`ShadowGap`、`LowShadow`、`LowMem` 虚拟地址区间表，核对刚才 UAF 报错里的堆地址与影子地址分别落在这张表的哪一段。
2. **测试释放栈变量地址触发 `bad-free`**：在 `demo_invalid_free` 中临时定义一个局部变量 `int x = 10;` 并调用 `release_payload(&x);`，运行 `./lifetime_asan badfree`，观察报告第二段如何指出你试图 `free` 一块位于线程栈上的局部变量！
3. **多参数组合 `ASAN_OPTIONS`**：用冒号连接多个配置项运行 `ASAN_OPTIONS=detect_stack_use_after_return=1:log_path=/tmp/uaf.log ./lifetime_asan return`，查看生成的日志文件（练完删除 `/tmp/uaf.log.*`）。
4. **动手修复 `demo_uaf` 与 `demo_double_free`**：尝试把 `close_session(UserSession *s)` 改造成二级指针版本 `close_session(UserSession **ps)`（内部 `free(*ps); *ps = NULL;`），体会为什么置 `NULL` 能让 `demo_double_free` 安全无害、让 `demo_uaf` 在解引用第一现场立刻暴露空指针（练完用 `git checkout` 或手动恢复原实验代码）。

---

## 下一步

前两节我们抓住了“越界踩内存”和“死了还乱用”。但如果一块堆内存申请完用得好好的，**既没越界、也没重复释放，只是干脆忘了调用 `free()`**（慢性内存泄漏），或者代码里藏着 **有符号整数溢出、移位超宽、空指针算术** 这类让编译器在不同优化等级下悄悄删代码的 **未定义行为（Undefined Behavior）**，该怎么自动揪出来？

下一节 **实验 03 · 内存泄漏追踪 LSan、未定义行为 UBSan 与构建系统集成** 将带你把 Sanitizers 家族补齐，并集成进日常 Makefile / CMake 工程。

返回模块首页：[04 - 内存故障与并发安全专题](../README.md)
