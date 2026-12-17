# 1. 编译器与编译参数
CC     := gcc
CFLAGS := -g -O0 -Wall -Wextra

# 2. 最终目标与目标文件列表
TARGET := calc
OBJS   := main.o math_ops.o format.o

# 3. 输出控制：默认安静输出，执行 make V=1 时打印完整命令
ifeq ($(V),1)
  Q :=
else
  Q := @
endif

# 4. 默认构建目标
all: $(TARGET)

# 5. 链接规则
$(TARGET): $(OBJS)
	@echo "LD  $@"
	$(Q)$(CC) $(CFLAGS) -o $@ $^

# 6. 模式规则：将任意 xxx.c 编译为同名 xxx.o
%.o: %.c
	@echo "CC  $@"
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

# 7. 清理规则与伪目标声明
clean:
	@echo "RM  $(TARGET) $(OBJS)"
	$(Q)rm -f $(TARGET) $(OBJS)

.PHONY: all clean
