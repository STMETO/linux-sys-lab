# 根据模板生成配置头文件到构建目录（绝不污染源码目录）
configure_file(
    ${CMAKE_SOURCE_DIR}/cmake/syslab_config.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/syslab_config.h
    @ONLY
)

add_library(syslab_common INTERFACE)
add_library(syslab::common ALIAS syslab_common)

# 同时暴露静态源码头文件目录与构建期自动生成的 generated/ 目录
target_include_directories(syslab_common INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}/generated
)

target_compile_features(syslab_common INTERFACE c_std_11)

# 使用生成器表达式按“编译器类型”和“功能开关”动态展开编译选项（不再写死 -g -O0）
target_compile_options(syslab_common INTERFACE
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall;-Wextra>
    $<$<BOOL:${SYSLAB_ENABLE_ASAN}>:-fsanitize=address,undefined;-fno-omit-frame-pointer>
)

# ASan / UBSan 不仅要在编译阶段插桩，链接阶段也必须带相同的 -fsanitize 参数
target_link_options(syslab_common INTERFACE
    $<$<BOOL:${SYSLAB_ENABLE_ASAN}>:-fsanitize=address,undefined>
)

# 按当前构建配置（Debug vs 其它模式）动态注入预处理器宏
target_compile_definitions(syslab_common INTERFACE
    $<IF:$<CONFIG:Debug>,SYSLAB_DEBUG_EXTRA=1,SYSLAB_DEBUG_EXTRA=0>
)
