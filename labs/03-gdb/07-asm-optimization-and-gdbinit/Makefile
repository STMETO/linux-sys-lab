CC := gcc

all: opt_o0 opt_o2 opt_o2_strip

# 1. 未优化开发版：关闭大部分优化，便于源码级单步
opt_o0: opt_demo.c
	$(CC) -Wall -Wextra -g -O0 $< -o $@

# 2. O2 优化带调试信息版：开启内联、寄存器分配与指令重排，但保留 DWARF
opt_o2: opt_demo.c
	$(CC) -Wall -Wextra -g -O2 $< -o $@

# 3. O2 优化且彻底剥离符号版：模拟线上无任何调试信息与符号表的发布程序
opt_o2_strip: opt_o2
	strip --strip-all $< -o $@

clean:
	rm -f opt_o0 opt_o2 opt_o2_strip

.PHONY: all clean
