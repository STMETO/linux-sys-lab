# app 主程序模块声明片段
APP_DIR  := app
APP_SRCS := $(APP_DIR)/main.c
APP_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(APP_SRCS))
APP_BIN  := $(BUILD)/demo_app

ALL_OBJS += $(APP_OBJS)

# 三种链接顺序实验开关：
#   默认：正确顺序（调用者在前、被调用者在后）-> libcodec.a libcore.a
#   BAD_LINK_ORDER=1：故意颠倒为 libcore.a libcodec.a（触发 undefined reference）
#   BAD_LINK_ORDER=1 GROUP_LINK=1：在颠倒顺序下用 --start-group/--end-group 解除报错
ifeq ($(BAD_LINK_ORDER),1)
  ifeq ($(GROUP_LINK),1)
    LINK_LIBS := -Wl,--start-group $(CORE_LIB) $(CODEC_LIB) -Wl,--end-group
  else
    LINK_LIBS := $(CORE_LIB) $(CODEC_LIB)
  endif
else
  LINK_LIBS := $(CODEC_LIB) $(CORE_LIB)
endif

$(APP_BIN): $(APP_OBJS) $(CODEC_LIB) $(CORE_LIB)
	@mkdir -p $(@D)
	@echo "LD  $@"
	$(Q)$(CC) $(LDFLAGS) $(APP_OBJS) $(LINK_LIBS) -o $@
