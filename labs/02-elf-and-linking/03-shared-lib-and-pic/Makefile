# 使用 -g -O0 便于在 objdump 和 gdb 中逐行对照源码与 GOT/PLT 内存变化
CC     := gcc
CFLAGS := -Wall -Wextra -g -O0

.PHONY: all clean fail-nopic

all: libcalc.so app_lazy app_now

# 1. 带 -fPIC 编译目标文件，再链接打包成动态库 libcalc.so
calc_pic.o: calc.c calc.h
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

libcalc.so: calc_pic.o
	$(CC) -shared $< -o $@

# 2. 编译主程序目标文件
main.o: main.c calc.h
	$(CC) $(CFLAGS) -c $< -o $@

# 3. 延迟绑定版本（-Wl,-z,lazy）：首次调用 scale_add 时才解析真实地址并回填 .got.plt
#    -no-pie 固定主程序虚拟地址以便对照观察；-Wl,-rpath,'$$ORIGIN' 让程序在同目录找到 libcalc.so
app_lazy: main.o libcalc.so
	$(CC) -no-pie main.o -L. -lcalc -Wl,-z,lazy -Wl,-rpath,'$$ORIGIN' -o $@

# 4. 立即绑定 + Full RELRO 版本（显式组合 -z relro 与 -z now）：
#    程序进入 main 之前就完成全部 GOT 重定位，并把 GOT 所在内存页设为只读保护
app_now: main.o libcalc.so
	$(CC) -no-pie main.o -L. -lcalc -Wl,-z,relro,-z,now -Wl,-rpath,'$$ORIGIN' -o $@

# 5. 故障复现：刻意关闭 PIC (-fno-pic) 编译 .o，再尝试打包成 .so
calc_nopic.o: calc.c calc.h
	$(CC) $(CFLAGS) -fno-pic -c $< -o $@

fail-nopic: calc_nopic.o
	$(CC) -shared $< -o libcalc_bad.so

clean:
	rm -f *.o *.so app_lazy app_now
