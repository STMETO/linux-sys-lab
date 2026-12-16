APP_DIR  := app
APP_SRCS := $(APP_DIR)/main.c
APP_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(APP_SRCS))
APP_BIN  := $(BUILD)/demo_app

ALL_OBJS += $(APP_OBJS)

# 演示静态库链接顺序：
#   正确顺序（调用者在前，被调用者在后）：$(APP_OBJS) $(CODEC_LIB) $(CORE_LIB)
#   错误顺序（传入 BAD_LINK_ORDER=1 复现）：$(APP_OBJS) $(CORE_LIB) $(CODEC_LIB)
ifeq ($(BAD_LINK_ORDER),1)
  LINK_LIBS := $(CORE_LIB) $(CODEC_LIB)
else
  LINK_LIBS := $(CODEC_LIB) $(CORE_LIB)
endif

$(APP_BIN): $(APP_OBJS) $(CODEC_LIB) $(CORE_LIB)
	@mkdir -p $(dir $@)
	@echo "LD  $@"
	$(Q)$(CC) $(APP_OBJS) $(LINK_LIBS) -o $@
