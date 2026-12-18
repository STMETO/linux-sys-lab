# core 模块声明片段：变量名统一加 CORE_ 前缀，避免与其他模块冲突
CORE_DIR  := libs/core
CORE_SRCS := $(CORE_DIR)/log.c $(CORE_DIR)/checksum.c
CORE_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(CORE_SRCS))
CORE_LIB  := $(BUILD)/libcore.a

# 注册到顶层全局对象清单，用于统一加载 .d 自动头文件依赖
ALL_OBJS += $(CORE_OBJS)

# 使用 ar rcs 将两个 .o 打包成静态库 libcore.a
$(CORE_LIB): $(CORE_OBJS)
	@mkdir -p $(@D)
	@echo "AR  $@"
	$(Q)$(AR) rcs $@ $^
