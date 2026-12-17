# 默认目标：直接运行 make 时从第一条规则开始构建
all: calc

# 链接阶段：把三个 .o 目标文件合并成可执行程序 calc
calc: main.o math_ops.o format.o
	gcc main.o math_ops.o format.o -o calc

# 编译阶段：分别将每个 .c 编译为对应的 .o（-c 表示只编译汇编，暂不链接）
main.o: main.c math_ops.h format.h
	gcc -c main.c -o main.o

math_ops.o: math_ops.c math_ops.h
	gcc -c math_ops.c -o math_ops.o

format.o: format.c format.h
	gcc -c format.c -o format.o

# 清理所有构建产物
clean:
	rm -f calc main.o math_ops.o format.o

# 声明伪目标：all 和 clean 是任务名称，不对应磁盘上的同名文件
.PHONY: all clean
