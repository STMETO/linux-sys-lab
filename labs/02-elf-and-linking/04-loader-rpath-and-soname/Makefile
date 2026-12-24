CC     := gcc
CFLAGS := -Wall -Wextra -g -O0

DEPLOY := deploy
BIN    := $(DEPLOY)/bin
LIB    := $(DEPLOY)/lib
ALT    := $(DEPLOY)/alt_lib

.PHONY: all clean

all: $(BIN)/app_broken $(BIN)/app_runpath $(BIN)/app_rpath $(BIN)/app_v2 \
     $(LIB)/libcodec.so.1.1.0 $(ALT)/libcodec.so.1

$(BIN) $(LIB) $(ALT):
	mkdir -p $@

# ------------------------------------------------------------------
# 1. 构建 v1.0.0 动态库 + 三层软链接体系
#    真实文件 : libcodec.so.1.0.0  (内嵌 DT_SONAME = libcodec.so.1)
#    版本链接 : libcodec.so.1 -> libcodec.so.1.0.0  (供运行时 ld.so 查找)
#    开发链接 : libcodec.so   -> libcodec.so.1      (仅供编译链接期 -lcodec 使用)
# ------------------------------------------------------------------
$(LIB)/libcodec.so.1.0.0: codec_v1_0.c codec.h | $(LIB)
	$(CC) $(CFLAGS) -fPIC -shared -Wl,-soname,libcodec.so.1 $< -o $@

$(LIB)/libcodec.so.1: $(LIB)/libcodec.so.1.0.0
	ln -sfn libcodec.so.1.0.0 $@

$(LIB)/libcodec.so: $(LIB)/libcodec.so.1
	ln -sfn libcodec.so.1 $@

# 预先编好兼容升级版 v1.1.0（DT_SONAME 仍为 libcodec.so.1），暂不改软链接，留给实验手动切换版本
$(LIB)/libcodec.so.1.1.0: codec_v1_1.c codec.h | $(LIB)
	$(CC) $(CFLAGS) -fPIC -shared -Wl,-soname,libcodec.so.1 $< -o $@

# 构建备用目录 alt_lib/ 中的同名测试库，专用于对比 DT_RPATH 与 DT_RUNPATH 谁优先于 LD_LIBRARY_PATH
$(ALT)/libcodec.so.1: codec_alt.c codec.h | $(ALT)
	$(CC) $(CFLAGS) -fPIC -shared -Wl,-soname,libcodec.so.1 $< -o $@

# ------------------------------------------------------------------
# 2. 构建 v2.0.0 破坏性大版本动态库（DT_SONAME = libcodec.so.2），与 v1 共存
# ------------------------------------------------------------------
$(LIB)/libcodec.so.2.0.0: codec_v2_0.c codec_v2.h | $(LIB)
	$(CC) $(CFLAGS) -fPIC -shared -Wl,-soname,libcodec.so.2 $< -o $@

$(LIB)/libcodec.so.2: $(LIB)/libcodec.so.2.0.0
	ln -sfn libcodec.so.2.0.0 $@

# ------------------------------------------------------------------
# 3. 构建 4 个对照可执行程序
# ------------------------------------------------------------------
# (a) 只指定链接期 -L，不写运行时路径 -> 编译成功但直接运行报找不到 libcodec.so.1
$(BIN)/app_broken: main.c codec.h $(LIB)/libcodec.so | $(BIN)
	$(CC) $(CFLAGS) $< -L$(LIB) -lcodec -o $@

# (b) 现代默认 DT_RUNPATH：使用 $ORIGIN/../lib 相对自身路径定位（可被 LD_LIBRARY_PATH 覆盖）
#     注：Makefile 中 $$ 转义为单个 $，单引号阻止 Shell 展开 $ORIGIN
$(BIN)/app_runpath: main.c codec.h $(LIB)/libcodec.so | $(BIN)
	$(CC) $(CFLAGS) $< -L$(LIB) -lcodec -Wl,-rpath,'$$ORIGIN/../lib' -o $@

# (c) 旧式 DT_RPATH：显式加 --disable-new-dtags（优先级高于 LD_LIBRARY_PATH，无法被环境变量覆盖）
$(BIN)/app_rpath: main.c codec.h $(LIB)/libcodec.so | $(BIN)
	$(CC) $(CFLAGS) $< -L$(LIB) -lcodec -Wl,--disable-new-dtags,-rpath,'$$ORIGIN/../lib' -o $@

# (d) 链接 ABI v2 大版本的程序：直接链接 libcodec.so.2，记录 DT_NEEDED = libcodec.so.2
$(BIN)/app_v2: main_v2.c codec_v2.h $(LIB)/libcodec.so.2 | $(BIN)
	$(CC) $(CFLAGS) $< $(LIB)/libcodec.so.2 -Wl,-rpath,'$$ORIGIN/../lib' -o $@

clean:
	rm -rf $(DEPLOY)
