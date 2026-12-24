CC     := gcc
CFLAGS := -Wall -Wextra -g -O0

BUILD   := build
PLUGINS := $(BUILD)/plugins

.PHONY: all clean

all: $(BUILD)/host \
     $(PLUGINS)/libplugin_upper_default.so \
     $(PLUGINS)/libplugin_upper_hidden.so \
     $(PLUGINS)/libplugin_reverse.so

$(BUILD) $(PLUGINS):
	mkdir -p $@

# 1. 编译宿主程序：
#    注意没有链接任何 -lplugin_*！保留 -ldl 兼容老版本 glibc (< 2.34)
$(BUILD)/host: host.c plugin_api.h | $(BUILD)
	$(CC) $(CFLAGS) $< -ldl -o $@

# 2. 对照组 A（默认可见性，不加 -fvisibility=hidden）：
#    plugin_helper.c 中的内部函数 helper_count_letters 和变量 g_helper_calls 会意外泄漏到 .dynsym
$(PLUGINS)/libplugin_upper_default.so: plugin_upper.c plugin_helper.c plugin_api.h | $(PLUGINS)
	$(CC) $(CFLAGS) -fPIC -shared plugin_upper.c plugin_helper.c -o $@

# 3. 对照组 B（白名单隐藏，加 -fvisibility=hidden）：
#    只有标记了 SYSLAB_API (__attribute__((visibility("default")))) 的公开接口进入 .dynsym
$(PLUGINS)/libplugin_upper_hidden.so: plugin_upper.c plugin_helper.c plugin_api.h | $(PLUGINS)
	$(CC) $(CFLAGS) -fPIC -fvisibility=hidden -shared plugin_upper.c plugin_helper.c -o $@

# 4. 第二个插件（同样开启 -fvisibility=hidden），演示不重编 host 动态切换功能
$(PLUGINS)/libplugin_reverse.so: plugin_reverse.c plugin_api.h | $(PLUGINS)
	$(CC) $(CFLAGS) -fPIC -fvisibility=hidden -shared plugin_reverse.c -o $@

clean:
	rm -rf $(BUILD)
