add_library(syslab_codec
    src/codec.c
)
add_library(syslab::codec ALIAS syslab_codec)

# 配合 NAMESPACE syslab:: 导出为 syslab::codec，与仓库内 ALIAS 名称完全一致
set_target_properties(syslab_codec PROPERTIES EXPORT_NAME codec)

target_include_directories(syslab_codec
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_options(syslab_codec PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall;-Wextra>
)

# PUBLIC  syslab::core         : codec.h 公开包含了 syslab/core.h
# PRIVATE ${SYSLAB_ZLIB_TARGET}: zlib.h 只在 codec.c 内部使用，不泄露给下游头文件路径
#                                （静态库导出时 CMake 仍会记录 $<LINK_ONLY:...> 确保最终链接能找到 -lz）
target_link_libraries(syslab_codec
    PUBLIC  syslab::core
    PRIVATE ${SYSLAB_ZLIB_TARGET}
)
