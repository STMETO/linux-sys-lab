CC          := gcc
CXX         := g++
COMMON_WARN := -Wall -Wextra -g
SAN_BOTH    := -O1 -fsanitize=address,undefined -fno-omit-frame-pointer

all: leak_demo ub_raw_o2 ub_san init_order_bad

# 1. LSan 内存泄漏演示程序（开启 ASan 即自动内置启用 LeakSanitizer）
leak_demo: leak_demo.c
	$(CC) $(COMMON_WARN) -O1 -fsanitize=address -fno-omit-frame-pointer $< -o $@

# 2A. 普通 -O2 编译版：展示未定义行为如何导致编译器悄悄优化掉安全检查
ub_raw_o2: ub_demo.c
	$(CC) $(COMMON_WARN) -O2 $< -o $@

# 2B. ASan + UBSan 联合检测版：现代 C/C++ 日常开发自测的黄金组合
ub_san: ub_demo.c
	$(CC) $(COMMON_WARN) $(SAN_BOTH) $< -o $@

# 3. C++ 跨文件全局初始化顺序错误演示（故意将依赖方 init_a.cpp 排在前面触发顺序灾难）
init_order_bad: init_a.cpp init_b.cpp
	$(CXX) $(COMMON_WARN) -O1 -fsanitize=address -fno-omit-frame-pointer init_a.cpp init_b.cpp -o $@

clean:
	rm -f leak_demo ub_raw_o2 ub_san init_order_bad init_order_ok

.PHONY: all clean
