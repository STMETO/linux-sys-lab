CC_X86     := gcc
STRIP_X86  := strip
CC_ARM     := aarch64-linux-gnu-gcc
STRIP_ARM  := aarch64-linux-gnu-strip
CFLAGS     := -Wall -Wextra -g -O0

all: gateway_x86 gateway_x86_strip gateway_arm64 gateway_arm64_strip

# 1. x86_64 完整开发版（保留在 Host 容器供 GDB 读取源码符号）
gateway_x86: gateway_agent.c
	$(CC_X86) $(CFLAGS) $< -o $@

# 2. x86_64 剥离瘦身版（部署到 lab-vm 靶机由 gdbserver 运行）
gateway_x86_strip: gateway_x86
	$(STRIP_X86) --strip-all $< -o $@

# 3. ARM64 跨架构完整符号版（留存 Host 供 gdb-multiarch 加载）
gateway_arm64: gateway_agent.c
	$(CC_ARM) $(CFLAGS) $< -o $@

# 4. ARM64 跨架构剥离瘦身版（模拟部署到 RK3566 等嵌入式开发板）
gateway_arm64_strip: gateway_arm64
	$(STRIP_ARM) --strip-all $< -o $@

clean:
	rm -f gateway_x86 gateway_x86_strip gateway_arm64 gateway_arm64_strip

.PHONY: all clean
