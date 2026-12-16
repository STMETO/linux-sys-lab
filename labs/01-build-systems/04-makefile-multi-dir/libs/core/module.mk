CORE_DIR  := libs/core
CORE_SRCS := $(CORE_DIR)/log.c $(CORE_DIR)/checksum.c
CORE_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(CORE_SRCS))
CORE_LIB  := $(BUILD)/libcore.a

ALL_OBJS += $(CORE_OBJS)

$(CORE_LIB): $(CORE_OBJS)
	@mkdir -p $(dir $@)
	@echo "AR  $@"
	$(Q)$(AR) rcs $@ $^
