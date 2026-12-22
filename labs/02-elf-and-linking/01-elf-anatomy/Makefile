# 关闭优化 (-O0) 便于源码变量与 ELF 节一一对应；
# -fPIE 使目标文件既可链接为固定地址版本 (-no-pie)，也可复用为可变基址版本 (-pie)
CC     := gcc
CFLAGS := -Wall -Wextra -O0 -fPIE

.PHONY: all clean

all: zero marked movable

# 同一份 capture.c 编出两个目标文件：marked.o 额外开启 -DMARK_FIRST
zero.o: capture.c
	$(CC) $(CFLAGS) -c $< -o $@

marked.o: capture.c
	$(CC) $(CFLAGS) -DMARK_FIRST -c $< -o $@

# -no-pie：固定虚拟地址链接，方便直接对照 readelf 输出核对地址
zero: zero.o
	$(CC) -no-pie $< -o $@

marked: marked.o
	$(CC) -no-pie $< -o $@

# -pie：复用同一份 zero.o 链接成位置无关可执行文件（每次运行加载基址可变）
movable: zero.o
	$(CC) -pie $< -o $@

clean:
	rm -f zero.o marked.o zero marked movable
