# 非递归 Make（Non-Recursive Make）：
#   顶层只启动一个 make 进程，通过 include 将各子模块的 module.mk
#   合并到同一张全局依赖图中，支持跨模块并行编译与精确增量构建。

CROSS_COMPILE ?=
CC            := $(CROSS_COMPILE)gcc
AR            := $(CROSS_COMPILE)ar

BUILD    := build
CPPFLAGS := -Ilibs/core -Ilibs/codec -MMD -MP
CFLAGS   := -g -O0 -Wall -Wextra
LDFLAGS  :=

ifeq ($(V),1)
  Q :=
else
  Q := @
endif

ALL_OBJS :=

# 关键：在所有 include 之前先放一行空的 all: 占住“第一条规则 = 默认目标”的位置，
# 否则 libs/core/module.mk 里的 $(CORE_LIB) 会抢走默认目标！
all:

# 不带减号的 include：子模块描述文件必须存在，缺失应立即报错
include libs/core/module.mk
include libs/codec/module.mk
include app/module.mk

# 为 all 补充最终依赖目标
all: $(APP_BIN)

# 全局唯一编译模式规则：任意子目录下的 xxx.c -> build/对应路径/xxx.o
$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	@echo "CC  $@"
	$(Q)$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

-include $(ALL_OBJS:.o=.d)

clean:
	@echo "RM  $(BUILD)"
	$(Q)rm -rf $(BUILD)

.PHONY: all clean
