# codec 模块声明片段
CODEC_DIR  := libs/codec
CODEC_SRCS := $(CODEC_DIR)/codec.c
CODEC_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(CODEC_SRCS))
CODEC_LIB  := $(BUILD)/libcodec.a

ALL_OBJS += $(CODEC_OBJS)

$(CODEC_LIB): $(CODEC_OBJS)
	@mkdir -p $(@D)
	@echo "AR  $@"
	$(Q)$(AR) rcs $@ $^
