# 声明静态库目标 syslab_core（生成 libsyslab_core.a）
add_library(syslab_core STATIC
    src/log.c
    src/checksum.c
)
add_library(syslab::core ALIAS syslab_core)

# PUBLIC : include/ 里的 core.h 是公开接口，core 自己编译需要，链接 core 的下游也需要
# PRIVATE: src/ 里的 core_internal.h 是内部实现细节，只给 core 自己编译用，不对外暴露
target_include_directories(syslab_core
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# core 自己需要继承 common 的警告和 C11 选项，但不需要强制要求下游也必须感知 common
target_link_libraries(syslab_core PRIVATE syslab::common)
