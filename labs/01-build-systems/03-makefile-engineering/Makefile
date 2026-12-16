# 工程化 Makefile 模板：
#   - 自动扫描源码（wildcard / patsubst / filter-out）
#   - 多模式隔离构建：make BUILD=debug | release | asan
#   - 交叉编译支持：make CROSS_COMPILE=aarch64-linux-gnu-
#   - 先打包静态库 libutils.a，再链接可执行程序 app

CROSS_COMPILE ?=
CC            := $(CROSS_COMPILE)gcc
AR            := $(CROSS_COMPILE)ar

# 构建模式选择，默认 debug
BUILD ?= debug

# 按交叉编译前缀与构建模式隔离输出目录，避免不同架构/模式的 .o 互相污染
ARCH_TAG := $(if $(CROSS_COMPILE),$(patsubst %-,%,$(CROSS_COMPILE)),host)
OUT_DIR  := build/$(ARCH_TAG)-$(BUILD)

COMMON_CFLAGS := -Wall -Wextra -Iinclude -MMD -MP
LDFLAGS       :=

ifeq ($(BUILD),debug)
  MODE_CFLAGS := -g -O0
else ifeq ($(BUILD),release)
  MODE_CFLAGS := -O2 -DNDEBUG
else ifeq ($(BUILD),asan)
  MODE_CFLAGS := -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS     += -fsanitize=address,undefined
else
  $(error Unsupported BUILD=$(BUILD). Use: debug, release, or asan)
endif

CFLAGS := $(COMMON_CFLAGS) $(MODE_CFLAGS)

# 自动收集 src/ 下所有 .c，并通过 filter-out 把库源码与入口 main.c 分开
ALL_SRCS := $(wildcard src/*.c)
LIB_SRCS := $(filter-out src/main.c,$(ALL_SRCS))
APP_SRCS := src/main.c

LIB_OBJS := $(patsubst src/%.c,$(OUT_DIR)/%.o,$(LIB_SRCS))
APP_OBJS := $(patsubst src/%.c,$(OUT_DIR)/%.o,$(APP_SRCS))
DEPS     := $(LIB_OBJS:.o=.d) $(APP_OBJS:.o=.d)

STATIC_LIB := $(OUT_DIR)/libutils.a
TARGET     := $(OUT_DIR)/app

ifeq ($(V),1)
  Q :=
else
  Q := @
endif

all: $(TARGET)

# 1. 用 ar rcs 将库的目标文件归档为静态库 libutils.a
$(STATIC_LIB): $(LIB_OBJS) | $(OUT_DIR)
	@echo "AR  $@"
	$(Q)$(AR) rcs $@ $(LIB_OBJS)

# 2. 链接主程序与静态库（注意静态库必须放在引用它的 .o 后面）
$(TARGET): $(APP_OBJS) $(STATIC_LIB) | $(OUT_DIR)
	@echo "LD  $@"
	$(Q)$(CC) $(APP_OBJS) $(STATIC_LIB) $(LDFLAGS) -o $@

$(OUT_DIR)/%.o: src/%.c | $(OUT_DIR)
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

$(OUT_DIR):
	$(Q)mkdir -p $@

-include $(DEPS)

clean:
	@echo "RM  build/"
	$(Q)rm -rf build

help:
	@echo "Targets & options:"
	@echo "  make                                   # host debug build"
	@echo "  make BUILD=release                     # optimized build (-O2 -DNDEBUG)"
	@echo "  make BUILD=asan                        # AddressSanitizer + UBSan build"
	@echo "  make CROSS_COMPILE=aarch64-linux-gnu-  # ARM64 cross-compile"
	@echo "  make V=1                               # print full commands"
	@echo "  make clean                             # remove all build/ outputs"

.PHONY: all clean help
