# ?= 表示“仅当外部未指定该变量时才使用默认值”，支持 make CC=clang 覆盖
CC     ?= gcc
# := 表示“立即展开”，在定义这一行时就把右边的值算死，避免后续反复递归展开
CFLAGS := -g -O0 -Wall -Wextra

TARGET := calc
OBJS   := main.o math_ops.o format.o

# 默认目标：放在第一条规则位置，直接运行 make 时执行它
all: $(TARGET)

# 链接规则：
#   $@ 代表当前目标名（即 calc）
#   $^ 代表所有依赖去重后的列表（即 main.o math_ops.o format.o）
$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^

# 模式规则：告诉 make “任意 xxx.o 都可以由同名 xxx.c 编译得到”
#   $< 代表第一个依赖文件（即对应的 .c 源码文件）
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJS)

# 声明伪目标：即使目录里碰巧存在名为 clean 或 all 的文件，也依然照常执行规则
.PHONY: all clean
