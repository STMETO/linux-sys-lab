# 1. 工具链与交叉编译前缀（未传入时默认为空，即调用本机 gcc）
CROSS_COMPILE ?=
CC            := $(CROSS_COMPILE)gcc

# 2. 构建模式与按“架构-模式”隔离的输出根目录
BUILD    ?= debug
ARCH_TAG := $(if $(CROSS_COMPILE),$(patsubst %-,%,$(CROSS_COMPILE)),host)
OUT_DIR  := build/$(ARCH_TAG)-$(BUILD)

# 3. 四层标准构建变量：预处理 / 编译 / 链接选项 / 链接库
CPPFLAGS := -Iinclude -MMD -MP
CFLAGS   := -Wall -Wextra
LDFLAGS  :=
LDLIBS   := -lm

ifeq ($(BUILD),debug)
  CFLAGS   += -g -O0
else ifeq ($(BUILD),release)
  CPPFLAGS += -DNDEBUG
  CFLAGS   += -O2
else ifeq ($(BUILD),asan)
  CFLAGS   += -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS  += -fsanitize=address,undefined
else
  $(error Unsupported BUILD='$(BUILD)'. Expected: debug, release, or asan)
endif

# 4. 自动扫描多级源码目录，并剔除草稿文件 experimental.c
RAW_SRCS := $(wildcard src/*.c src/util/*.c)
SRCS     := $(filter-out src/util/experimental.c,$(RAW_SRCS))
OBJS     := $(patsubst src/%.c,$(OUT_DIR)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)
TARGET   := $(OUT_DIR)/app

# 5. 输出控制：默认简洁格式，make V=1 展开完整命令行
ifeq ($(V),1)
  Q :=
else
  Q := @
endif

# 6. 默认目标
all: $(TARGET)

# 7. 链接规则：$(LDLIBS) 必须排在 $(OBJS) 之后
$(TARGET): $(OBJS)
	@mkdir -p $(@D)
	@echo "LD  $@"
	$(Q)$(CC) $(LDFLAGS) $(OBJS) $(LDLIBS) -o $@

# 8. 模式规则：用 $(@D) 自动创建多级父目录（例如 build/host-debug/util）
$(OUT_DIR)/%.o: src/%.c
	@mkdir -p $(@D)
	@echo "CC  $@"
	$(Q)$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

-include $(DEPS)

clean:
	@echo "RM  build/"
	$(Q)rm -rf build

help:
	@echo "Usage:"
	@echo "  make                                   # host debug build (-g -O0)"
	@echo "  make BUILD=release                     # optimized build (-O2 -DNDEBUG)"
	@echo "  make BUILD=asan                        # AddressSanitizer + UBSan build"
	@echo "  make CROSS_COMPILE=aarch64-linux-gnu-  # ARM64 cross-compile"
	@echo "  make V=1                               # print full commands"
	@echo "  make clean                             # remove all build/ outputs"

.PHONY: all clean help
