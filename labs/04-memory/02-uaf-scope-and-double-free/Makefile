CC          := gcc
COMMON_WARN := -Wall -Wextra -g
ASAN_FLAGS  := -O1 -fsanitize=address -fno-omit-frame-pointer

all: lifetime_raw lifetime_asan

# 1. 普通编译版：展示野指针复用旧地址篡改数据、悬垂栈指针静默不报错等危险现象
lifetime_raw: lifetime_demo.c
	$(CC) $(COMMON_WARN) -O0 $< -o $@

# 2. ASan 检测版：开启 Quarantine 隔离区与 fd / f8 / f5 生命周期毒化检测
lifetime_asan: lifetime_demo.c
	$(CC) $(COMMON_WARN) $(ASAN_FLAGS) $< -o $@

clean:
	rm -f lifetime_raw lifetime_asan

.PHONY: all clean
