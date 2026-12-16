# 非递归 Make（Non-Recursive Make）：
#   由顶层 Makefile 统一 include 各子模块的 module.mk，
#   构建出一张完整的全局依赖图，make -j 并行构建天然安全。

CC     := gcc
AR     := ar
BUILD  := build
CFLAGS := -g -O0 -Wall -Wextra -Ilibs/core -Ilibs/codec -MMD -MP

ifeq ($(V),1)
  Q :=
else
  Q := @
endif

ALL_OBJS :=

# 注意：all 规则放在 include 之前，确保直接敲 make 时默认目标是 all
all:

include libs/core/module.mk
include libs/codec/module.mk
include app/module.mk

all: $(APP_BIN)

# 统一的模式规则：将任意子目录下的 xxx.c 编译到 build/对应路径/xxx.o
$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

-include $(ALL_OBJS:.o=.d)

clean:
	@echo "RM  $(BUILD)"
	$(Q)rm -rf $(BUILD)

.PHONY: all clean
