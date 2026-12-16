# 实验 03：`qcow2` 差分快照 —— 放手做破坏性实验，1 秒恢复

> 🎯 **目标**：理解靶机磁盘“只读母盘 + 差分层”的工作原理，实际制造一次系统脏状态并用 `lab-vm reset` 将靶机还原，同时验证共享目录中的源码毫发无损。
>
> 🖥️ **运行环境**：`[Host 容器]` + `[QEMU x86_64]`
>
> ⏱️ **预计耗时**：约 10 分钟
>
> 📖 **前置要求**：[实验 01](../01-first-boot/)

---

## 1. 靶机磁盘是怎么组织的？

在开发容器的 `/opt/lab-vm/x86_64/` 目录下，有两个核心磁盘文件：

```text
/opt/lab-vm/x86_64/
├── base.qcow2     （只读母盘，权限 r--r--r--，永远不会被修改）
└── overlay.qcow2  （差分盘，初始仅 ~196 KB，只记录你开机后的所有改动）
```

它们的关系就像“透明描图纸叠在底图上”：

```text
              靶机读取文件 ──► 差分盘里有改过吗？
                                ├── 有：直接读 overlay.qcow2
                                └── 没有：穿透读取只读的 base.qcow2

              靶机写入/删除 ──► 全部写入 overlay.qcow2（base.qcow2 纹丝不动）

              lab-vm reset ──► 删掉旧的 overlay.qcow2，新建一张空的（< 1 秒）
```

在容器里用 `qemu-img info` 可以直接看到这层父子关系：

```bash
qemu-img info /opt/lab-vm/x86_64/overlay.qcow2
```

输出中会包含类似：

```text
image: /opt/lab-vm/x86_64/overlay.qcow2
file format: qcow2
virtual size: 3 GiB (3221225472 bytes)
backing file: /opt/lab-vm/x86_64/base.qcow2
backing file format: qcow2
```

---

## 2. 动手实验：故意“弄脏”靶机，再一键还原

### 第一步：记录重置前的差分盘大小

在 **开发容器（Host）** 执行：

```bash
lab-vm up
lab-vm status
```

留意最后一行 `Overlay:` 的当前大小。

### 第二步：在靶机系统盘制造一堆修改，并在共享目录写一个标记文件

在 **开发容器** 中通过 `lab-vm exec`（或 `lab-vm ssh` 进去）执行：

```bash
lab-vm exec '
echo "broken config" > /etc/syslab-broken.conf
dd if=/dev/zero of=/root/big_junk.bin bs=1M count=32 status=none
ls -lh /etc/syslab-broken.conf /root/big_junk.bin
'
```

同时，在共享目录 `/mnt/lab` 里写一个临时文件，用来验证还原不会波及你的项目代码：

```bash
lab-vm exec 'echo "keep me safe" > /mnt/lab/labs/00-qemu-lab/03-snapshot-reset/.keep_test'
```

再次在 **开发容器** 查看 `lab-vm status`：

```bash
lab-vm status
```

你会看到 `Overlay:` 体积明显增大（增加了约 32MB），而 `base.qcow2` 纹丝不动。

### 第三步：执行 `lab-vm reset` 并重启靶机

在 **开发容器** 执行：

```bash
lab-vm reset
lab-vm up
```

输出类似：

```text
[lab-vm] Shutting down target (PID 325)...
[lab-vm] Stopped.
[lab-vm] Overlay reset to clean factory snapshot (196K).
[lab-vm] Starting x86_64 target (KVM (hardware accelerated), mem=1024M, smp=2)...
[lab-vm] Ready in 4s! (PID 380, SSH :2222, GDB :1234)
```

### 第四步：检查靶机系统盘与共享目录

```bash
lab-vm exec '
ls -l /etc/syslab-broken.conf /root/big_junk.bin 2>&1 || true
echo "--- shared dir check ---"
cat /mnt/lab/labs/00-qemu-lab/03-snapshot-reset/.keep_test
rm -f /mnt/lab/labs/00-qemu-lab/03-snapshot-reset/.keep_test
'
```

你会看到：

- `/etc/syslab-broken.conf` 和 `/root/big_junk.bin` 均已消失（`No such file or directory`）；
- `/mnt/lab/.../.keep_test` 完好无损（`keep me safe`）。

---

## 3. 这意味着什么？

| 所在路径                                          | 存储在哪里                                 | `lab-vm reset` 后          |
| ------------------------------------------------- | ------------------------------------------ | ---------------------------- |
| `/etc`、`/root`、`/var`、`/usr`、`/tmp` | 靶机 `overlay.qcow2`（或内存 `tmpfs`） | **完全恢复出厂状态**   |
| `/mnt/lab/...`                                  | 容器持久化代码卷（9P 挂载）                | **完整保留，不受影响** |

因此后续做 `iptables` 断网、修改 `/etc/hosts`、制造磁盘满/FD 耗尽、内核参数调优等实验时，完全不必担心把系统玩坏。

---

## 4. 📝 本节命令小结

| 命令                                               | 作用                                             |
| -------------------------------------------------- | ------------------------------------------------ |
| `qemu-img info /opt/lab-vm/x86_64/overlay.qcow2` | 查看差分盘的虚拟容量、实际占用与只读母盘路径     |
| `lab-vm status`                                  | 快速查看 `Overlay` 磁盘当前增量占用            |
| `lab-vm reset`                                   | 关闭靶机并重建干净的 `overlay.qcow2`（< 1 秒） |

---

## 5. 🧪 动手试试看

1. 在靶机里用 `apt-get` 或手写文件改动 `/etc/motd`，`lab-vm down && lab-vm up` 重启后改动还在吗？（提示：`down` 不会重置 `overlay.qcow2`，只有 `reset` 会。）
2. 观察 `/opt/lab-vm/x86_64/base.qcow2` 的文件权限（`ls -l /opt/lab-vm/x86_64/`），思考为什么它被设为只读 `444`。

---

## 下一步

接下来进入 [实验 04：远程调试（Host GDB ↔ Target gdbserver）](../04-remote-gdb/)——体验经典的宿主机—靶机跨机源码级调试闭环。
