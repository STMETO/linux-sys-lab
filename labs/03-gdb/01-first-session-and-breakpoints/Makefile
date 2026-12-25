CC     := gcc
CFLAGS := -Wall -Wextra -O0

.PHONY: all clean

all: sensor_app sensor_nodebug

# 1. 带 -g 调试信息的可执行程序（GDB 正常源码级调试使用）
sensor_app: main.c math_ops.c math_ops.h
	$(CC) $(CFLAGS) -g main.c math_ops.c -o $@

# 2. 不带 -g 的对照组（用于观察缺少 DWARF 调试信息时 GDB 的表现）
sensor_nodebug: main.c math_ops.c math_ops.h
	$(CC) $(CFLAGS) main.c math_ops.c -o $@

clean:
	rm -f sensor_app sensor_nodebug
