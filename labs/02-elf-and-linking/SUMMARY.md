# 模块 02 知识总览与核心概念词典 —— ELF、符号与动态链接全图谱

> **用途**：按 **实验 01 → 实验 06 的学习顺序** 与 **概念由浅入深的依赖顺序**，系统梳理本模块出现过的所有核心名称、底层结构、编译链接参数与工具，方便通读串线与随时翻查。
>
> **返回模块首页**：[02 - ELF、符号与动态链接排障](README.md)

---

## 全模块知识全景图

这六个实验其实只讲了一件事：**一份 C 代码如何从磁盘上的 ELF 文件，一步步变成内存里运行的进程，并在动态加载与线上崩溃时被精准掌控。**

```mermaid
flowchart TD
    S1["01 · ELF 文件骨架：Header、Section(.text/.rodata/.data/.bss)、Segment、PIE"] --> S2["02 · 静态链接：.symtab、static/强弱符号、.rela.text、S+A-P、extern C"]
    S2 --> S3["03 · 动态库机制：-fPIC/-shared、符号抢占、GOT/PLT、延迟绑定、Full RELRO"]
    S3 --> S4["04 · 加载定位与版本：DT_NEEDED/SONAME、5 级搜索顺序、RPATH/RUNPATH、$ORIGIN、patchelf"]
    S4 --> S5["05 · 运行时插件与可见性：dlopen/dlsym、.dynsym、-fvisibility=hidden 消除库内 GOT/PLT"]
    S5 --> S6["06 · 发布与崩溃还原：strip/objcopy 分离 DWARF、Build ID、PIE 换算、addr2line/objdump/GDB"]

    style S1 fill:#dcfce7,stroke:#16a34a,color:#14532d
    style S2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S3 fill:#fef3c7,stroke:#d97706,color:#78350f
    style S4 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style S5 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S6 fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

---

## 一、ELF 文件结构与内存加载（对应 [实验 01](01-elf-anatomy/)）

这一部分建立对 Linux 二进制文件的最底层认知：磁盘上怎么分块，加载进内存时怎么映射。

### 1.1 `ELF`（Executable and Linkable Format）与三大文件类型
- **是什么**：Linux 上通用的二进制文件组织规范，不只是可执行程序，常见构建产物几乎都是 ELF 格式。
- **三大核心类型**（位于 ELF Header 的 `e_type` 字段）：
  - **`ET_REL`（可重定位目标文件）**：如 `main.o`、内核模块 `.ko`，地址尚未定死，等待链接。
  - **`ET_EXEC`（传统固定地址可执行文件）**：如 `-no-pie` 编出的程序，加载基址固定（常见 `0x400000`）。
  - **`ET_DYN`（共享对象文件）**：既包括动态库 `.so`，也包括现代默认的 **PIE 可执行文件**，支持加载到任意虚拟基址。

### 1.2 `ELF Header`（ELF 文件头，`Elf64_Ehdr`）
- **是什么**：位于 ELF 文件最开头（偏移 0）的“总目录结构体”。
- **关键字段**：
  - **`Magic`（`7f 45 4c 46`）**：前 4 字节魔数（`0x7f 'E' 'L' 'F'`），内核和工具靠它识别 ELF 文件。
  - **`e_machine`**：目标 CPU 架构（如 x86-64、AArch64）。
  - **`e_entry`**：程序入口虚拟地址（通常是 `_start`，而非直接跳 `main`）。
  - **`e_phoff` / `e_shoff`**：程序头表与节头表在文件中的偏移位置。

### 1.3 `Section`（节）与 `Section Header Table`（节头表）
- **是什么**：**面向编译器与链接器（构建视角）** 的精细分区，按数据用途归类；节头表记录每个节的名字、类型、虚拟地址、文件偏移和大小（用 `readelf -SW` 查看）。
- **四大基础内容节**：
  - **`.text`**：存放 CPU 可执行的机器指令（只读可执行 `AX`）。
  - **`.rodata`**：存放只读数据（`Read-Only Data`），如字符串字面量、部分 `const` 全局常量（只读 `A`）。
  - **`.data`**：存放 **有非零初值** 的全局变量与 `static` 局部变量（可读写 `WA`，真正在磁盘上占空间）。
  - **`.bss`**：为 **未初始化或初始化为 0** 的全局/静态变量预留空间（类型是 **`NOBITS`**，只记大小、**不在磁盘上占空间**，这就是 16 KB 程序能装下 1 MiB 零数组的原因；对比 `.text`/`.data` 的类型是 **`PROGBITS`**）。

### 1.4 `Segment`（段）与 `Program Header Table`（程序头表）
- **是什么**：**面向操作系统内核与加载器（运行视角）** 的内存映射视图；程序头表把权限相同的多个 Section 合并成少量按页对齐的 Segment（用 `readelf -lW` 查看；`.o` 文件不运行所以没有程序头表）。
- **常见段类型**：
  - **`PT_LOAD`**：真正需要 `mmap` 映射进进程虚拟地址空间的段（典型分为只读数据段 `R`、代码段 `R-X`、可写数据段 `RW-`）。
  - **`PT_INTERP`**：记录用户态动态加载器路径（如 `/lib64/ld-linux-x86-64.so.2`）。
  - **`PT_GNU_RELRO`**：指示重定位完成后需要被设为只读保护的内存区域（见第三部分 RELRO）。

### 1.5 `p_filesz` 与 `p_memsz`
- **是什么**：`PT_LOAD` 程序头里的两个大小字段。
- **核心关系**：`p_filesz` 是从磁盘文件拷贝多少字节到内存，`p_memsz` 是在虚拟内存里总共分配多少字节；**当 `p_memsz > p_filesz` 时，多出来的那一段就是 `.bss`，由内核在加载时统一清零**。

### 1.6 三种容易混淆的地址坐标系
- **`File Offset`（磁盘文件偏移）**：某段数据距离 ELF 文件开头第 0 字节的位置。
- **`ELF Virtual Address`（链接时 ELF 虚拟地址）**：链接阶段分配的虚拟地址（`readelf`、`objdump`、`addr2line` 使用它）。
- **`Runtime Address`（运行时地址）**：程序实际加载到进程内存后的虚拟地址（对 PIE 或 `.so`，等于 `加载偏移量 + ELF 虚拟地址`）。

### 1.7 `PIE`（Position Independent Executable）与 `ASLR`
- **是什么**：`PIE` 是位置无关可执行文件（现代 Ubuntu GCC 默认开启，类型为 `ET_DYN`）；`ASLR`（地址空间布局随机化）是内核安全机制，每次启动随机决定 PIE、`.so`、堆、栈的加载基址，大幅提高内存漏洞利用难度。
- **对照**：实验中为了固定地址方便看反汇编，有时会显式传 **`-no-pie`** 关闭 PIE。

---

## 二、符号表、静态重定位与链接排障（对应 [实验 02](02-symbols-and-relocation/)）

这一部分解释多个 `.o` 如何拼成一个可执行程序：链接器怎么找函数定义、怎么把占位零字节改成真实跳转偏移。

### 2.1 `Symbol`（符号）、`.symtab` 与 `.strtab`
- **是什么**：函数名与全局变量名在 ELF 中的统一抽象称为 **符号**。`.symtab`（普通符号表）按结构体数组记录每个符号的地址、大小、类型与绑定属性；真正的名字字符串存在 `.strtab`（字符串表）中，`.symtab` 只存索引。
- **关键属性与 `nm` 单字母**：
  - **`Ndx = UND`（`nm` 显示 `U`）**：未定义符号（“欠条”——本 `.o` 用到了它，但定义在别处）。
  - **已定义符号**：`T`/`t`（`.text` 函数）、`D`/`d`（`.data` 变量）、`B`/`b`（`.bss` 变量）、`R`/`r`（`.rodata` 只读数据）；**大写表示全局（`GLOBAL`），小写表示局部（`LOCAL`）**。
  - **`Bind`**：符号绑定属性，常见 `LOCAL`（仅当前 `.o`）、`GLOBAL`（跨 `.o` 参与链接）、`WEAK`（弱符号，见下）。

### 2.2 `static` 的链接期真相
- **是什么**：在函数或全局变量前加 `static`，编译器会在 `.symtab` 里把它的 `Bind` 设为 **`LOCAL`**（`nm` 显示小写字母）。
- **作用**：链接器不会把 `LOCAL` 符号暴露给其他 `.o` 文件，从而实现 **文件级私有**，彻底避免不同 `.c` 文件里同名内部辅助函数冲突。

### 2.3 强符号 vs 弱符号（`WEAK`）与两大经典链接报错
- **强符号 / 弱符号**：普通已定义函数和已初始化全局变量是 **强符号**；用 `__attribute__((weak))` 声明的是 **弱符号**（`nm` 显示 `W`）。链接时强符号自动覆盖同名弱符号，常用于嵌入式/驱动框架提供“默认钩子函数、允许用户重写”。
- **`undefined reference`**：存在未定义符号 `U`（欠条），但所有参与链接的 `.o` / `.a` / `.so` 里都找不到对应定义（或静态库链接顺序写反了）。
- **`multiple definition`**：多个目标文件同时定义了同名的 **强符号**，链接器无法裁决。

### 2.4 静态重定位与 `.rela.text`（`Elf64_Rela`）
- **是什么**：编译单个 `.c` 为 `.o` 时，编译器不知道外部函数/变量的最终地址，便先在机器码中填入占位零（如 `e8 00 00 00 00`），同时在 **重定位表 `.rela.text`** 里登记一条 `Elf64_Rela` 施工单，等链接器 `ld` 确定所有符号最终地址后再回来填坑。
- **`Elf64_Rela` 三字段**：
  - `r_offset`：需要修补的字节在 `.text` 中的起始偏移（例如 `e8` 在 `0x12`，待修补的 4 字节偏移从 `0x13` 开始）。
  - `r_info`：高 32 位是 `.symtab` 符号索引，低 32 位是重定位类型（如 `R_X86_64_PLT32`、`R_X86_64_PC32`）。
  - `r_addend`：附加修正值 `A`（见下）。

### 2.5 相对寻址与重定位公式 `S + A - P`
- **公式**：对于 x86-64 的 32 位 PC 相对重定位，写入的偏移量为 `结果 = S + A - P`（`S` 为目标符号最终地址，`A` 为 `r_addend`，`P` 为被修改字段起始地址）。
- **为什么 `call` 指令的 `r_addend` 总是 `-4`？**：CPU 执行相对跳转 `call` 时以 **下一条指令地址（`P + 4`）** 为基准，而链接器公式以 **被修改字段起点 `P`** 为基准，两者正好相差 4 字节，因此必须加 `-4` 修正（`S + (-4) - P = S - (P + 4)`）。

### 2.6 `Name Mangling`（C++ 名称改编）与 `extern "C"`
- **是什么**：为了支持函数重载、命名空间和类成员函数，C++ 编译器会把函数签名编码进符号名（如 `compute(int)` 变成 `_Z7computei`，可用 `c++filt` 还原），而 C 编译器保留原始名 `compute`。
- **解决**：C 与 C++ 混编时，在头文件中用 `extern "C"` 告诉 C++ 编译器按 C 规则生成未改编符号名。

---

## 三、共享库、位置无关代码与 GOT / PLT（对应 [实验 03](03-shared-lib-and-pic/)）

这一部分打通动态库进内存后的执行机制：如何在只读代码页共享的前提下，正确访问位置不固定的数据与函数。

### 3.1 静态库 `.a` vs 动态库 `.so` 与虚拟内存页表共享
- **`.a`（静态库）**：`ar` 打包的多个 `.o` 归档，链接时直接把用到的代码拷进可执行文件；不同可执行程序各自存一份副本，物理内存无法共享，库升级需全量重链。
- **`.so`（动态库）**：独立 ELF 共享对象（`ET_DYN`）。内核把它的 **代码段（`R-X`）在物理内存只存 1 份**，通过页表映射到不同进程的任意虚拟基址；而 **数据段与 GOT（`RW-`）采用私有映射 + 写时复制（`COW`）**，各进程独立隔离。

### 3.2 `-fPIC`（位置无关代码）、`-shared` 与 `RIP` 相对寻址
- **`-fPIC`**：编译阶段参数，生成位置无关代码（Position Independent Code），让同一份机器码加载到任何虚拟基址都无需修改 `.text` 指令本身。
- **`-shared`**：链接阶段参数，将 `.o` 打包成动态库 `.so`。
- **关键纠偏**：**`-fPIC` 不等于“所有访问都必须走 GOT”**。对于库内 `static` 或 `hidden` 变量，利用 `RIP + 固定库内偏移` 直接相对寻址就已经完全位置无关，无需经过 GOT。

### 3.3 `Symbol Interposition`（符号抢占）
- **是什么**：在默认 ELF 动态链接规则下，共享库中默认可见（`DEFAULT`）的全局符号，允许被主程序或更早加载的其他动态库用同名符号覆盖抢占。
- **直接后果**：编译 `.so` 时无法断定默认可见的全局符号最终落在本库还是主程序里，不能写死库内偏移——这正是 `make fail-nopic` 中 `R_X86_64_PC32 against symbol 'g_scale'` 被链接器拒绝的真正原因，也是 GOT 存在的核心理由。

### 3.4 `GOT`（Global Offset Table，`.got`）与“独立双 GOT”
- **是什么**：位于每个 ELF 模块自身可写数据区的一张 **指针数组**。模块代码用固定 `RIP` 相对偏移找到自己的 `.got` 槽位，运行时由 `ld.so` 把目标符号的真实地址填进槽位，指令再解引用取值。
- **典型重定位类型**：编译期 `.o` 中常见 `R_X86_64_REX_GOTPCRELX`，链接进 `.so` 后变为 `.rela.dyn` 里的 **`R_X86_64_GLOB_DAT`**。
- **关键澄清**：**进程中并非只有一张全局 GOT**——主程序和每一个加载进来的 `.so` 都各自拥有独立的 GOT。

### 3.5 用户态动态链接器 `ld.so` 与动态重定位
- **是什么**：`ld.so`（如 `/lib64/ld-linux-x86-64.so.2`）不是内核代码，而是 **用户态程序**。`execve()` 时内核读 `PT_INTERP` 先加载 `ld.so` 并移交控制权，由它加载所有依赖 `.so`、按 `.rela.dyn` / `.rela.plt` 填写 GOT 槽位，最后才跳入程序入口进入 `main()`。
- **对比静态重定位**：静态重定位由 `ld` 在构建期改写 `.text`；动态重定位由 `ld.so` 在加载或运行期 **只改写可写内存页中的 GOT 槽位，绝不改 `.text`**。

### 3.6 `PLT`（Procedure Linkage Table）、`.got.plt` 与延迟绑定
- **`PLT`（`.plt` / `.plt.sec`）**：位于代码段的一小段一小段“函数调用跳板指令”；主程序调用外部函数时先 `call foo@plt`，再由跳板间接跳转到 `.got.plt` 槽位保存的地址（对应 `.rela.plt` 的 **`R_X86_64_JUMP_SLOT`**）。
- **`Lazy Binding`（延迟绑定，`-Wl,-z,lazy`）**：启动时不急于解析外部函数地址，`.got.plt` 初值指向初次解析桩；**第 1 次调用时**压入 `.rela.plt` 索引并调用 `_dl_runtime_resolve` 查找真实地址回填 `.got.plt`；**第 2 次起**直接跳转目标函数，不再经过 `ld.so`。
- **`-fno-plt`**：GCC 可选参数，跳过 PLT 跳板直接通过 GOT 槽位调用外部函数（需配合立即绑定）。

### 3.7 `RELRO`（Relocation Read-Only）：Partial vs Full
- **背景**：延迟绑定要求 `.got.plt` 在整个运行期保持可写，存在被内存写漏洞篡改（GOT 劫持）的风险。
- **三个选项组合**：
  - `-z relro`（**Partial RELRO**）：保护 `.got` 在启动重定位后变为只读，但 `.got.plt` 仍在保护区外保持可写。
  - `-z now`：写入 `BIND_NOW` / `NOW` 标记，强制进入 `main()` 前一次性解析完所有函数槽位（立即绑定）。
  - **`-Wl,-z,relro,-z,now`（Full RELRO）**：启动前全部解析完毕，并将合并后的完整 GOT 全部纳入 `GNU_RELRO` 锁定为只读。

---

## 四、动态加载器搜索路径与 `SONAME` 版本管理（对应 [实验 04](04-loader-rpath-and-soname/)）

这一部分解决“动态库在磁盘上怎么找到、多版本并存时加载哪一个”的部署与排障问题。

### 4.1 构建期 `-L` / `-l` vs 运行期 `ld.so`
- **构建期（`ld`）**：`-L<目录>` 只告诉静态链接器构建时去哪找库，**绝不会写入最终可执行文件**；`-lcodec` 负责在 `-L` 目录找链接名 `libcodec.so`。
- **运行期（`ld.so`）**：不知道你编译时传过什么 `-L`，只看可执行文件 `.dynamic` 节里的 `DT_NEEDED`，再按运行期搜索顺序寻找。

### 4.2 `.dynamic` 节与 `DT_NEEDED`
- **是什么**：动态链接相关的元数据总表（用 `readelf -d` 查看）。其中 **`DT_NEEDED`** 列出程序启动前必须加载的共享库名称（仅含裸文件名，不含目录路径，如 `[libcodec.so.1]`）。

### 4.3 `SONAME`（`DT_SONAME`）与三层文件名体系
- **`DT_SONAME`**：编译动态库时通过 `-Wl,-soname,libcodec.so.1` 刻入 `.so` 文件内部的版本名字符串；当主程序链接该库时，`ld` 会把这个字符串抄进主程序的 `DT_NEEDED`。
- **三层文件名各自职责**：
  - **链接名（Linker Name，`libcodec.so`）**：软链接，仅供构建期 `gcc -lcodec` 使用（运行期不需要，这也是 Ubuntu `-dev` 开发包才提供 `.so` 的原因）。
  - **版本名（`SONAME` 对应文件，`libcodec.so.1`）**：软链接，仅带主版本号，供运行期 `ld.so` 查找。
  - **真实名（Real Name，`libcodec.so.1.0.0`）**：实际存放机器码的 ELF 文件，按 `主.次.修订` 编号。

### 4.4 `ABI`（应用程序二进制接口）、免重新链接升级与大版本共存
- **是什么**：二进制层面的调用契约，包括函数参数个数与寄存器传递方式、结构体内存布局、返回类型等。
- **小版本升级（ABI 兼容，`1.0.0 → 1.1.0`）**：保持 `DT_SONAME` 为 `libcodec.so.1`，切换软链接即可实现 **免重新链接升级**（注：正在运行的旧进程仍用内存里旧版，新启动进程加载新版）。
- **大版本升级（ABI 破坏，`1.x → 2.0.0`）**：如参数个数改变，C 符号名不变但调用会读脏寄存器，必须升级主版本号为 `libcodec.so.2`，实现新旧两代库在同目录和平共存。

### 4.5 `ld.so` 的 5 级搜索顺序、`DT_RPATH` 与 `DT_RUNPATH`
- **普通 glibc 程序的 5 级搜索顺序**（不含 `/` 的库名，命中即停）：
  1. **`DT_RPATH`**（旧式内嵌路径，仅当 ELF 不存在 `DT_RUNPATH` 时生效）
  2. **`LD_LIBRARY_PATH`**（环境变量，临时调试利器；`setuid`/`setgid` 特权程序会安全忽略）
  3. **`DT_RUNPATH`**（现代默认内嵌路径，由 `ld` 默认 `--enable-new-dtags` 写入）
  4. **`/etc/ld.so.cache`**（由 `ldconfig` 扫描 `/etc/ld.so.conf.d/*.conf` 生成的二进制索引缓存）
  5. **系统默认目录**（`/lib/x86_64-linux-gnu`、`/usr/lib/x86_64-linux-gnu`、`/lib`、`/usr/lib` 等；**注意：默认不包含程序所在目录和当前工作目录 `.`**）
- **`DT_RPATH` vs `DT_RUNPATH` 两大核心差异**：
  - **优先级**：`DT_RPATH` 高于 `LD_LIBRARY_PATH`（环境变量压不住）；`DT_RUNPATH` 低于 `LD_LIBRARY_PATH`（方便调试覆盖）。
  - **传递性**：`DT_RPATH` 会传递给间接依赖（`app → libA → libB`）；`DT_RUNPATH` **只负责当前 ELF 的直接依赖，不传递**，因此 `libA.so` 自己也应配置 `RUNPATH = $ORIGIN`。

### 4.6 `$ORIGIN` 与双重转义
- **是什么**：动态加载器内置占位符，运行时展开为 **当前 ELF 文件自身所在的真实目录**（与终端当前工作目录 `.` 无关；写在 `.so` 中时指该 `.so` 自身目录），配合 `$ORIGIN/../lib` 实现跨机与嵌入式开发板任意搬迁。
- **转义规则**：终端手敲用单引号 `'$ORIGIN/../lib'` 防 Shell 展开；写在 `Makefile` 里须用 `'$$ORIGIN/../lib'`（`$$` 过 Make、单引号过 Shell）。

### 4.7 `LD_DEBUG=libs` 与 `patchelf`
- **`LD_DEBUG=libs`**：打开动态加载器内置搜索日志，透视它尝试过的每个路径与最终命中来源。
- **`patchelf`**：无源码时原地修改闭源 ELF 的依赖路径（如 `patchelf --set-rpath '$ORIGIN/../lib'` 默认写 `DT_RUNPATH`，加 `--force-rpath` 写 `DT_RPATH`）。

---

## 五、运行时插件加载与符号可见性控制（对应 [实验 05](05-dlopen-and-symbol-visibility/)）

这一部分从“启动前加载库”跨越到“运行中按需加载插件”以及“库作者如何收紧接口与优化内部调用”。

### 5.1 运行时动态加载（`dlopen`）vs 延迟绑定（`Lazy Binding`）
- **延迟绑定** 推迟的是 **函数地址解析**（进入 `main()` 前 `.so` 已强制映射，缺库直接启动失败）；
- **`dlopen`** 推迟的是 **整个动态库的加载**（可执行文件 `DT_NEEDED` 中无插件，进入 `main()` 后按需加载，缺库可优雅降级，且可随时扩展新插件而不重编宿主）。

### 5.2 `<dlfcn.h>` 四大核心 API 与标志位
- **`dlopen(path, flags)`**：按需映射 `.so` 并返回管理句柄 `handle`（不能直接当加载基址用）；带 `/` 按路径直接打开，不带 `/` 走 `ld.so` 搜索规则。
  - `RTLD_NOW` vs `RTLD_LAZY`：加载时立刻解析所有符号（推荐插件使用，早发现缺符号） vs 首次调用时解析。
  - `RTLD_LOCAL` vs `RTLD_GLOBAL`：是否把符号暴露给后续加载的其他库；注意 `RTLD_LOCAL` 并不删除自身导出符号，拿 `handle` 仍能 `dlsym` 查到。
- **`dlsym(handle, "name")`**：查 `.dynsym`（含该库的依赖库）返回运行时地址，赋给匹配的 **函数指针** 调用；**`dlsym` 不检查参数与返回值类型**，因此宿主与插件必须共享统一接口头文件。
- **`dlerror()`**：返回并清空最近一次错误；规范用法是先 `dlerror()` 清空旧错 → `dlsym()` → 再查 `dlerror() != NULL`。
- **`dlclose(handle)`**：减少引用计数，归零满足条件时卸载；**卸载后绝不可再调用之前取出的函数指针**。

### 5.3 `.dynsym`（动态符号表）vs `.symtab`
- **`.dynsym`**：专供运行期 `ld.so` 与 `dlsym` 查找的最小公开符号子集（用 `nm -D` 或 `readelf --dyn-syms` 查看）。
- **`.symtab`**：面向构建与调试的完整符号表（包含 `LOCAL` 内部符号），运行期不需要。

### 5.4 `Symbol Visibility`（符号可见性）：`-fvisibility=hidden` 与白名单宏
- **要解决的问题**：`static` 只能单 `.c` 文件私有，无法在同一个 `.so` 内跨 `.c` 文件共享；默认全局又会意外泄漏进 `.dynsym`。
- **白名单标准写法**：编译 `.so` 全局加 **`-fvisibility=hidden`**（默认全隐藏），仅在公开 API 声明上贴 **`__attribute__((visibility("default")))`**。
- **底层机制**：隐藏全局符号在 `.o` 中是 **`Bind = GLOBAL, Vis = HIDDEN`**（所以同库多个 `.o` 能跨文件链接）；打包进 `.so` 后转为 `.symtab` 中的 `LOCAL` 并 **彻底从 `.dynsym` 剔除**。
- **附带性能红利**：隐藏后禁止了外部符号抢占，库内访问自己的隐藏变量与函数不再存在目标不确定性，从而 **直接省去库内多余的 GOT 与 PLT 间接层**（变为直接 `RIP` 相对寻址与直接相对 `call`，且依然是 PIC；外部 `libc` 函数仍走 PLT）。
- **定位边界**：隐藏符号用于收紧 ABI 接口、防符号冲突和优化内部调用，不是安全隔离沙箱。

### 5.5 `-rdynamic`（`--export-dynamic`）
- **是什么**：编译可执行宿主程序时的链接选项，把宿主的普通全局符号也导出到 `.dynsym`，供 `dlopen` 加载的插件反过来回调宿主函数（更整洁的工程替代方案是将回调表结构体传给插件初始化函数）。

---

## 六、调试信息分离与无符号崩溃定位（对应 [实验 06](06-debuginfo-strip-and-addr2line/)）

这一部分串起全模块知识，解决“设备端瘦身发布 + 线上崩溃离线还原源码行与现场”的实战需求。

### 6.1 `DWARF`（`.debug_*` 调试节）
- **是什么**：编译加 `-g` 生成的标准调试格式（如 `.debug_line` 记录地址↔行号映射，`.debug_info` 记录局部变量名、数据类型、结构体成员与内联关系）。
- **核心认知**：CPU 正常执行指令根本不需要函数名和源码行号，因此发布时可剥离。

### 6.2 `strip` 与 `objcopy --only-keep-debug`（分离调试信息）
- **`strip --strip-debug`**：只删除 `.debug_*`，保留 `.symtab`（可看到函数名，看不到行号）。
- **`strip --strip-all`（默认 `strip`）**：同时删除 `.debug_*` 和 `.symtab`，仅保留动态链接所需的 `.dynsym`；**不修改 `.text` 机器指令和 ELF 虚拟地址布局**。
- **`objcopy --only-keep-debug`**：从完整版提取独立 `.debug` 文件离线归档；其中 `.text` 节被置为 **`NOBITS`**（只留地址框架不存机器码，因此不可直接运行，也不能直接用于 `objdump -dS`）。

### 6.3 `Build ID` 与 `.gnu_debuglink`
- **`Build ID`（`.note.gnu.build-id`）**：链接阶段生成的构建产物标识，同一次构建分离出的发布版与 `.debug` 文件拥有完全一致的 `Build ID`；符号服务器常按 `.build-id/前2位/剩余位.debug` 归档，供 GDB 自动精准匹配。
- **`.gnu_debuglink`**：通过 `objcopy --add-gnu-debuglink` 写入发布版，记录配套 `.debug` 文件名与 **CRC32 校验和**，不匹配时 GDB 会立刻发出 `CRC mismatch` 警告。
- **工程铁律**：发布程序、`.debug` 文件与对应源码必须来自同一次构建并同步归档。

### 6.4 崩溃现场采集与三地址区分
- **三地址区分**：非法内存地址（`si_addr`，如空指针 `0x0`）告诉你“访问了哪块非法内存”；**故障指令地址（x86-64 `RIP` / ARM64 `PC`）** 才告诉你“哪条代码指令出的错”；加载偏移量（`load base`）用于 PIE 地址换算。
- **获取方式**：通过 `sigaction(SIGSEGV, ...)` 配合 `SA_SIGINFO` 读取 `siginfo_t`、`ucontext_t`、`dladdr()` 与 `backtrace()`，或在系统层开启 **`core dump`** 完整落盘崩溃瞬间内存与寄存器现场。

### 6.5 PIE 虚拟地址换算与调用帧减 1
- **PIE / `.so` 换算公式**：`ELF 虚拟地址 = 运行时指令地址 - 加载偏移量`（查 `/proc/<pid>/maps` 时注意减文件偏移为 `0` 的映射基址，不可直接减 `r-xp` 代码段起始地址）。
- **调用帧减 1 规律**：崩溃顶帧 `RIP`/`PC` 直接查询；普通调用者的 **原始返回地址** 指向 `call` 的下一条指令，通常减 1 字节使其落回 `call` 指令覆盖范围即可精准命中调用行（已被 GDB 等调试器修正过的地址无需重复减 1）。

### 6.6 离线还原三件套：`addr2line`、`objdump -dS` 与 `GDB`
- **`addr2line -e <debug> -f -p -i -C <addr>`**：把 ELF 虚拟地址秒查回函数名、源码文件与行号（`-C` demangle，`-i` 展开内联调用链）。
- **`objdump -dS <full_elf>`**：源码与汇编交错显示，把一行复杂 C 代码拆到具体出错的那一条机器指令（需对保留 `.text` 与调试信息的完整版使用）。
- **`GDB`（`symbol-file` / `debug-file-directory` / `core-file`）**：外挂 `.debug` 恢复符号与源码行，配合 `core dump` 还原崩溃瞬间的寄存器、内存与局部变量（注意：单独的 `.debug` 文件不含崩溃时的运行时变量值）。

---

## 七、10 组最易混淆概念速查对比表

复习时只要把这 10 组概念彻底分清，整个模块 02 就真正融会贯通了：

| 容易混淆的一组概念 | 一句话核心区别 |
|---|---|
| **`Section` vs `Segment`** | `Section` 给编译器/链接器按用途细看（`.text`/`.rodata`/`.data`/`.bss`）；`Segment` 给内核按权限打包映射（`R`/`R-X`/`RW-`） |
| **`.dynsym` vs `.symtab` vs `.debug_*`** | `.dynsym` 给运行期动态链接用；`.symtab` 存普通函数/变量名；`.debug_*`（DWARF）存源码行号与局部变量类型 |
| **`File Offset` vs `ELF Virtual Addr` vs `Runtime Addr`** | 文件内字节位置 vs 链接时虚拟地址（`addr2line` 用它） vs 加载进进程后的实际运行时地址 |
| **静态库 `.a` vs 动态库 `.so`** | `.a` 构建期拷进每个程序；`.so` 运行期映射到内存，跨进程共享只读代码页、私有写时复制数据页 |
| **`PIC` vs `PIE`** | `PIC` 是面向动态库的位置无关代码（`-fPIC`）；`PIE` 是面向可执行程序的位置无关可执行文件（配合 ASLR） |
| **`GOT` vs `PLT`** | `GOT` 是存运行时真实地址的 **指针表（数据）**；`PLT` 是查 `.got.plt` 并支持延迟绑定的 **跳转跳板（指令）** |
| **延迟绑定 vs `dlopen` 运行时加载** | 延迟绑定推迟 **函数地址解析**（库在 `main()` 前已加载）；`dlopen` 推迟 **整个动态库的加载** |
| **`DT_RPATH` vs `DT_RUNPATH`** | `RPATH` 高于 `LD_LIBRARY_PATH` 且向下传递；`RUNPATH`（现代默认）低于 `LD_LIBRARY_PATH` 且只管直接依赖不传递 |
| **`static` vs `-fvisibility=hidden`** | 都能防外部抢占并省去库内 GOT/PLT；`static` 仅限单个 `.c` 文件，`hidden` 允许同 `.so` 内跨 `.c` 文件链接 |
| **`Build ID` vs `.gnu_debuglink`** | `Build ID` 是链接期生成的唯一构建指纹（适合大库归档）；`.gnu_debuglink` 记录配套 `.debug` 文件名与 CRC32 |

---

## 八、全模块排障工具箱（按问题检索）

| 你想回答的问题 | 首选命令 |
|---|---|
| 这是什么类型的 ELF？是否 PIE / 是否 stripped？ | `file <elf>` / `readelf -h <elf>` |
| 各节（`.text`/`.bss`/`.got`/`.debug_*`）多大、在哪？ | `size <elf>` / `readelf -SW <elf>` |
| 加载进内存映射哪些段？动态加载器路径是什么？ | `readelf -lW <elf>` |
| 文件里有哪些普通符号 / 导出了哪些动态符号？ | `nm <elf>` / `nm -D --defined-only <so>` / `readelf -sW <elf>` |
| 链接前/后机器码与重定位表是什么？ | `objdump -dr <obj>` / `readelf -rW <elf>` |
| 程序依赖哪些 `.so`？内嵌了 `RPATH` 还是 `RUNPATH`？ | `readelf -d <elf> \| grep -E "NEEDED\|SONAME\|RPATH\|RUNPATH\|FLAGS"` |
| `ld.so` 到底按什么顺序找的库、最后命中了哪一份？ | `ldd <app>` / `LD_DEBUG=libs <app>` |
| 没源码怎么原地改第三方二进制的 `RUNPATH`？ | `patchelf --set-rpath '$ORIGIN/../lib' <elf>` |
| 两个文件的 `Build ID` / `.gnu_debuglink` 是否匹配？ | `readelf -n <elf>` / `readelf --debug-dump=links <elf>` |
| 已知崩溃 ELF 虚拟地址，怎么反查源码行与具体汇编？ | `addr2line -e <debug> -f -p -i -C <vaddr>` / `objdump -dS <full>` |

---

返回模块首页：[02 - ELF、符号与动态链接排障](README.md)
