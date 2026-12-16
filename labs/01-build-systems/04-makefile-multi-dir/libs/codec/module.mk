CODEC_DIR  := libs/codec
CODEC_SRCS := $(CODEC_DIR)/codec.c
CODEC_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(CODEC_SRCS))
CODEC_LIB  := $(BUILD)/libcodec.a

ALL_OBJS += $(CODEC_OBJS)

$(CODEC_LIB): $(CODEC_OBJS)
	@mkdir -p $(dir $@)
	@echo "AR  $@"
	$(Q)$(AR) rcs $@ $^
