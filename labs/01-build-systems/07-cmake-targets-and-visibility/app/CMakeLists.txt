add_executable(demo_app
    main.c
)

# 注意：app 一行 target_include_directories 都没写，也没有手写链接 syslab::core！
# 所有头文件路径（codec/include、core/include、common/include）以及静态库链接顺序
# （libsyslab_codec.a 在前、libsyslab_core.a 在后）全部由 CMake 沿依赖图自动推导。
target_link_libraries(demo_app PRIVATE syslab::codec)
