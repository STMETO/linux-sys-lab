add_library(syslab_core STATIC
    src/log.c
    src/checksum.c
)
add_library(syslab::core ALIAS syslab_core)

target_include_directories(syslab_core
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# 继承 syslab::common 的 generated/syslab_config.h、警告选项及 ASan 选项
target_link_libraries(syslab_core PRIVATE syslab::common)
