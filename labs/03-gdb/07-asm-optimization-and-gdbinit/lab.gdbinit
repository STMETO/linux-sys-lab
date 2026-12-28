# 常用 GDB 效率配置示例（可通过 gdb -q -x lab.gdbinit ./opt_o2 加载）

# 结构体多行缩进美化输出
set print pretty on

# 数组打印带下标，方便排查长数组
set print array-indexes on

# 关闭分页提示（--Type <RET> for more--），长输出一气呵成
set pagination off

# 开启命令历史持久化保存
set history save on

# 自定义无参命令：查看 x86-64 System V 调用约定下的前 4 个整数/指针参数与返回值寄存器
define show_args
    printf "=== x86-64 ABI Registers ===\n"
    printf "arg1 (rdi/edi) = 0x%lx (int32: %d)\n", $rdi, $edi
    printf "arg2 (rsi/esi) = 0x%lx (int32: %d)\n", $rsi, $esi
    printf "arg3 (rdx/edx) = 0x%lx (int32: %d)\n", $rdx, $edx
    printf "arg4 (rcx/ecx) = 0x%lx (int32: %d)\n", $rcx, $ecx
    printf "ret  (rax/eax) = 0x%lx (int32: %d)\n", $rax, $eax
    printf "pc   (rip)     = 0x%lx\n", $rip
end

document show_args
打印 x86-64 System V ABI 前 4 个参数寄存器 (rdi/rsi/rdx/rcx)、返回值 (rax) 与当前指令指针 (rip)。
end

# 自定义带参命令：用法 dump_ints <起始地址或寄存器> <元素个数>
define dump_ints
    print *(int *)$arg0@$arg1
end

document dump_ints
按 int 数组切片打印指定地址的元素，用法：dump_ints <addr> <count>（例如 dump_ints $rdi 5）。
end
