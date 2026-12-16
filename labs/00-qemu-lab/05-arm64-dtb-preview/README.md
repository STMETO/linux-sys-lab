# 实验 05：跨架构初探 —— ARM64 交叉编译与设备树导出

> 🎯 **目标**：体验在 `x86_64` 开发容器内编译出 `ARM64 (aarch64)` 可执行文件，并从 QEMU ARM64 虚拟主板导出、反编译一份真实的设备树（`.dts`），为后续 ELF 与设备树模块打下直观印象。
>
> 🖥️ **运行环境**：`[Host 容器]` + `[QEMU arm64]`
>
> ⏱️ **预计耗时**：约 15 分钟
>
> 📖 **前置要求**：[实验 01](../01-first-boot/)

---

## 1. 同一份 C 代码，编出两种 CPU 架构的二进制

在嵌入式开发或跨平台编译中，你经常会在 `x86_64` 电脑上，把代码编译给 `ARM64` 开发板运行——这个过程叫 **交叉编译（Cross-Compilation）**。

[hello_arch.c](hello_arch.c) 会根据编译期宏打印目标架构与指针大小，而 [Makefile](Makefile) 会用两套编译器分别生成两个文件：

- `gcc` → `hello_x86`（给本机/当前 `x86_64` 靶机跑）
- `aarch64-linux-gnu-gcc` → `hello_arm64`（给 `ARM64` 机器跑）

在 **开发容器（Host）** 中执行：

```bash
cd labs/00-qemu-lab/05-arm64-dtb-preview
make
```

输出：

```text
gcc -g -O0 -Wall -Wextra -o hello_x86 hello_arch.c
aarch64-linux-gnu-gcc -g -O0 -Wall -Wextra -o hello_arm64 hello_arch.c
```

---

## 2. 对比两个可执行文件的内部身份

用 `file` 命令查看这两个二进制的元信息：

```bash
file hello_x86 hello_arm64
```

输出：

```text
hello_x86:   ELF 64-bit LSB pie executable, x86-64, version 1 (SYSV), dynamically linked, interpreter /lib64/ld-linux-x86-64.so.2, ...
hello_arm64: ELF 64-bit LSB pie executable, ARM aarch64, version 1 (SYSV), dynamically linked, interpreter /lib/ld-linux-aarch64.so.1, ...
```

再用 `readelf -h` 查看 `hello_arm64` 的 ELF 文件头：

```bash
readelf -h hello_arm64 | grep -E "Class|Data|Machine|Entry"
```

输出：

```text
  Class:                             ELF64
  Data:                              2's complement, little endian
  Machine:                           AArch64
  Entry point address:               0x640
```

现在试着在 `x86_64` 开发容器里分别运行它们：

```bash
./hello_x86
./hello_arm64
```

输出：

```text
Compiled for : x86_64 (amd64)
Pointer size : 8 bytes
bash: ./hello_arm64: cannot execute binary file: Exec format error
```

`Exec format error` 正是 Linux 内核在检查 ELF 文件头的 `Machine: AArch64` 字段后发现“当前 CPU 是 x86_64，不认识 ARM64 指令集”而拒绝加载的结果。后续在 [02-elf-and-linking](../../02-elf-and-linking/) 模块里，我们会系统拆解整个 ELF 结构与加载过程。

---

## 3. 从 QEMU ARM64 主板导出真实设备树（DTB → DTS）

在 `x86_64` PC 上，操作系统通常通过 ACPI / PCI 枚举硬件；而在 `ARM64` 嵌入式世界里，主板上有多少核、内存从哪个物理地址开始、串口寄存器挂在哪个地址、用哪号中断，都是通过一份叫 **设备树（Device Tree）** 的数据结构在开机时交给 Linux 内核的。

- **`.dts`（Device Tree Source）**：人类可读的文本源码；
- **`.dtb`（Device Tree Blob）**：由 `dtc` 编译出的二进制文件，内核实际读取它。

我们的环境内置了 `qemu-system-aarch64` 和设备树编译器 `dtc`。执行下面这条命令，可以让 QEMU 把虚拟 ARM64 主板（`-M virt`）的硬件描述导出为 `.dtb`，并反编译成 `.dts`：

```bash
make dtb
```

（等价于直接运行 `lab-vm dump-arm64-dtb ./virt.dts`）

输出：

```text
[lab-vm] Dumped ARM64 virt DTB -> ./virt.dtb & decompiled -> ./virt.dts (388 lines)
```

---

## 4. 读懂 `virt.dts` 里的 3 个关键硬件节点

打开 `./virt.dts`（或用 `grep` / `sed` 查看），你会看到内核开机时收到的“硬件说明书”：

### ① 内存节点（`memory@40000000`）

```bash
sed -n '18,22p' virt.dts
```

输出：

```dts
	memory@40000000 {
		reg = <0x00 0x40000000 0x00 0x10000000>;
		device_type = "memory";
	};
```

- 起始物理地址：`0x40000000`（1 GiB 处）；
- 内存大小：`0x10000000` = **256 MiB**（正好对应 `lab-vm dump-arm64-dtb` 里传给 QEMU 的 `-m 256M` 参数）。

### ② 串口控制器节点（`pl011@9000000`）

```bash
grep -n -A 7 "pl011@" virt.dts
```

输出：

```dts
	pl011@9000000 {
		clock-names = "uartclk\0apb_pclk";
		clocks = <0x8000 0x8000>;
		interrupts = <0x00 0x01 0x04>;
		reg = <0x00 0x9000000 0x00 0x1000>;
		compatible = "arm,pl011\0arm,primecell";
	};
```

- `reg = <0x00 0x9000000 0x00 0x1000>`：串口寄存器映射在物理地址 `0x09000000`，长度 4 KB；
- `compatible = "arm,pl011\0arm,primecell"`：内核靠这个字符串把该设备节点和对应的 PL011 串口驱动匹配起来。

### ③ `chosen` 节点里的默认控制台

```bash
grep -n "stdout-path" virt.dts
```

输出：

```dts
385:		stdout-path = "/pl011@9000000";
```

这就是为什么 ARM64 内核启动时知道该把开机日志打印到哪个串口设备。

在后续的 [10-devicetree](../../10-devicetree/) 模块中，我们会亲手修改 `.dts`、编写设备树插件（Overlay），并把它们加载进 QEMU ARM64 内核验证驱动匹配。

---

## 5. 📝 本节命令小结

| 命令                                          | 作用                                               |
| --------------------------------------------- | -------------------------------------------------- |
| `aarch64-linux-gnu-gcc -o out src.c`        | 在 x86_64 宿主机交叉编译 ARM64 可执行文件          |
| `file <二进制>`                             | 查看可执行文件的位数、CPU 架构与动态链接器         |
| `readelf -h <二进制>`                       | 查看 ELF 文件头中的 `Machine`、入口地址等信息    |
| `lab-vm dump-arm64-dtb ./virt.dts`          | 导出 QEMU ARM64 `virt` 主板的 DTB 并反编译为 DTS |
| `dtc -I dtb -O dts` / `dtc -I dts -O dtb` | 设备树二进制（DTB）与文本源码（DTS）互转           |

---

## 6. 🧪 动手试试看

1. 用 `aarch64-linux-gnu-objdump -d hello_arm64 | grep -A 15 "<main>:"` 看一眼 ARM64 汇编指令，对比 `objdump -d hello_x86 | grep -A 15 "<main>:"` 的 x86_64 汇编。
2. 在 `virt.dts` 中搜索 `virtio,mmio`，数一数 QEMU ARM64 `virt` 主板默认预留了多少个 virtio 设备槽位。
3. 试着用 `dtc -I dts -O dtb -o test_recompiled.dtb virt.dts` 把反编译出来的 `.dts` 重新编译回 `.dtb`，完成后执行 `make clean` 和 `rm -f test_recompiled.dtb` 清理。

---

## 模块总结

到这里，你已经完成了入门模块 **00-qemu-lab** 的全部 5 个实验，掌握了整个实验室最核心的底座操作：

- 启动靶机与 9P 共享目录（[01](01-first-boot/)）
- 多终端协同运行与观测（[02](02-multi-terminal/)）
- `qcow2` 差分快照与 1 秒恢复（[03](03-snapshot-reset/)）
- 宿主机 GDB 远程连接靶机 `gdbserver`（[04](04-remote-gdb/)）
- ARM64 交叉编译与设备树导出（[05](05-arm64-dtb-preview/)）

接下来你可以按学习路线进入 [01 - 构建系统（Makefile 与 CMake）](../../01-build-systems/)，或直接跳到你感兴趣的专题模块。
