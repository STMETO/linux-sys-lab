CC     := gcc
CFLAGS := -Wall -Wextra -g -O0

all: crash_lab crash_lab.debug crash_release

# 1. 开发版：完整保留符号表与 DWARF 调试信息
crash_lab: crash_lab.c
	$(CC) $(CFLAGS) $< -o $@

# 2. 独立调试文件：模拟发布前归档在开发机上的 .debug 文件
crash_lab.debug: crash_lab
	objcopy --only-keep-debug $< $@

# 3. 生产发布版：完全剥离符号与调试信息（体积小，模拟部署到靶机的真实程序）
crash_release: crash_lab
	strip --strip-all $< -o $@

clean:
	rm -f crash_lab crash_lab.debug crash_release core* live.core*

.PHONY: all clean
