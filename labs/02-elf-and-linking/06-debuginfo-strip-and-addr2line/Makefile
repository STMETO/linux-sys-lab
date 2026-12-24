CC     := gcc
CFLAGS := -Wall -Wextra -g -O0

BUILD   := build
RELEASE := $(BUILD)/release
SYMBOLS := $(BUILD)/symbols

.PHONY: all clean

all: $(BUILD)/crash_full \
     $(BUILD)/crash_no_dwarf \
     $(RELEASE)/crash_stripped \
     $(SYMBOLS)/crash_stripped.debug

$(BUILD) $(RELEASE) $(SYMBOLS):
	mkdir -p $@

# 1. 完整开发版（含 -g DWARF 调试信息 + .symtab 符号表 + 默认 PIE + 自动生成 Build ID）
#    -ldl 兼容旧版 glibc 的 dladdr()
$(BUILD)/crash_full: crash_demo.c | $(BUILD)
	$(CC) $(CFLAGS) $< -ldl -o $@

# 2. 中间对照组：只剥离 DWARF 调试节（--strip-debug），保留 .symtab 函数名符号表
$(BUILD)/crash_no_dwarf: $(BUILD)/crash_full
	cp $< $@
	strip --strip-debug $@

# 3. 生产发布分离流水线（模拟真实交付：设备端只放 release/，研发归档保存 symbols/）：
#    Step A: 从完整版提取纯调试信息（.debug_* + .symtab + Build ID）到 symbols/
$(SYMBOLS)/crash_stripped.debug: $(BUILD)/crash_full | $(SYMBOLS)
	objcopy --only-keep-debug $< $@
	chmod 644 $@

#    Step B + C: 剥离发布版全部调试节与 .symtab，并写入 .gnu_debuglink 记录对应 .debug 文件名与 CRC32
$(RELEASE)/crash_stripped: $(BUILD)/crash_full $(SYMBOLS)/crash_stripped.debug | $(RELEASE)
	cp $< $@
	strip --strip-all $@
	objcopy --add-gnu-debuglink=$(SYMBOLS)/crash_stripped.debug $@

clean:
	rm -rf $(BUILD)
