# 关闭优化 (-O0) 并用 -no-pie 固定链接地址，方便把 main.o 的重定位占位符与最终机器码逐字节对照
CC       := gcc
CXX      := g++
CFLAGS   := -Wall -Wextra -O0
CXXFLAGS := -Wall -Wextra -O0

.PHONY: all clean fail-undef fail-dup fail-mangle cpp-fixed

# 默认生成：基础程序 app、强符号覆盖版 app_custom、以及 C++ 正确混编版 cpp_fixed
all: app app_custom cpp_fixed

main.o: main.c calc.h
	$(CC) $(CFLAGS) -c $< -o $@

calc.o: calc.c calc.h
	$(CC) $(CFLAGS) -c $< -o $@

board_override.o: board_override.c calc.h
	$(CC) $(CFLAGS) -c $< -o $@

dup_factor.o: dup_factor.c
	$(CC) $(CFLAGS) -c $< -o $@

# 正常链接（使用 calc.o 里的 weak 默认 board_name）
app: main.o calc.o
	$(CC) -no-pie $^ -o $@

# 加入强符号 board_override.o，覆盖 calc.o 中的 weak 版 board_name
app_custom: main.o calc.o board_override.o
	$(CC) -no-pie $^ -o $@

# ─── 故障复现目标（用于亲手观察真实链接器报错） ───

# 故障 1：故意漏传 calc.o -> 复现 undefined reference
fail-undef: main.o
	$(CC) -no-pie main.o -o app_undef

# 故障 2：同时链接两个强符号 global_factor -> 复现 multiple definition
fail-dup: main.o calc.o dup_factor.o
	$(CC) -no-pie $^ -o app_dup

# 故障 3：C++ 未加 extern "C" 调用 C 库 -> 复现 Name Mangling 符号不匹配
cpp_bad.o: cpp_caller.cpp calc.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

fail-mangle: cpp_bad.o calc.o
	$(CXX) -no-pie $^ -o app_mangle

# 修复 3：加上 -DUSE_EXTERN_C 开启 extern "C" 后链接成功
cpp_good.o: cpp_caller.cpp calc.h
	$(CXX) $(CXXFLAGS) -DUSE_EXTERN_C -c $< -o $@

cpp_fixed: cpp_good.o calc.o
	$(CXX) -no-pie $^ -o $@

clean:
	rm -f *.o app app_custom cpp_fixed app_undef app_dup app_mangle
