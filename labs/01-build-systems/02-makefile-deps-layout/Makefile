# 生产级 Makefile：源码与构建产物分离 + 自动头文件依赖 + 并行安全 + V=1 切换
CC      := gcc
CFLAGS  := -g -O0 -Wall -Wextra -Iinclude
# -MMD: 编译时顺手生成 .d 依赖文件（仅记录用户头文件，忽略系统头文件）
# -MP : 为每个头文件生成空目标，防止头文件被删或改名时 make 报错找不到规则
DEPFLAGS := -MMD -MP

BUILD   := build
TARGET  := $(BUILD)/app
SRCS    := src/main.c src/writer.c src/reader.c
OBJS    := $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS))
DEPS    := $(OBJS:.o=.d)

# 静默输出开关（参考 Linux 内核 Kbuild 习惯）：
#   默认 make      -> 打印简洁的 "CC build/main.o"
#   执行 make V=1  -> 打印完整编译器命令行，便于排查编译参数
ifeq ($(V),1)
  Q :=
else
  Q := @
endif

all: $(TARGET)

$(TARGET): $(OBJS) | $(BUILD)
	@echo "LD  $@"
	$(Q)$(CC) $(CFLAGS) -o $@ $(OBJS)

# 注意竖线 `| $(BUILD)` 是 order-only 依赖：
#   保证目录先创建（make -j 并行时不竞态），但目录时间戳变化不会导致全部 .o 误重编
$(BUILD)/%.o: src/%.c | $(BUILD)
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

$(BUILD):
	$(Q)mkdir -p $@

# 首次编译还没有 .d 文件，前面加 `-` 表示文件不存在时不报错
-include $(DEPS)

clean:
	@echo "RM  $(BUILD)"
	$(Q)rm -rf $(BUILD)

.PHONY: all clean
