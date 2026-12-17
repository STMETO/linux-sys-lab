# 规范版 Makefile：源码与构建目录分离 + 并行安全 + 自动头文件依赖追踪
CC       := gcc
CFLAGS   := -g -O0 -Wall -Wextra -Iinclude
DEPFLAGS := -MMD -MP

BUILD    := build
TARGET   := $(BUILD)/app
SRCS     := src/main.c src/writer.c src/reader.c src/logger.c
OBJS     := $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS))
DEPS     := $(OBJS:.o=.d)

ifeq ($(V),1)
  Q :=
else
  Q := @
endif

all: $(TARGET)

$(TARGET): $(OBJS) | $(BUILD)
	@echo "LD  $@"
	$(Q)$(CC) $(CFLAGS) -o $@ $(OBJS)

$(BUILD)/%.o: src/%.c | $(BUILD)
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

$(BUILD):
	$(Q)mkdir -p $@

-include $(DEPS)

clean:
	@echo "RM  $(BUILD)"
	$(Q)rm -rf $(BUILD)

.PHONY: all clean
