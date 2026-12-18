add_library(syslab_codec STATIC
    src/codec.c
)
add_library(syslab::codec ALIAS syslab_codec)

target_include_directories(syslab_codec
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# 故障演示开关：
#   默认（OFF）: codec.h 公开包含了 core.h，因此使用 PUBLIC 链接 syslab::core（正确）
#   开启（-DBROKEN_VISIBILITY=ON）: 故意错写成 PRIVATE，观察下游 app 编译时如何报错
if(BROKEN_VISIBILITY)
    target_link_libraries(syslab_codec
        PUBLIC  syslab::common
        PRIVATE syslab::core
    )
else()
    target_link_libraries(syslab_codec
        PUBLIC syslab::common
        PUBLIC syslab::core
    )
endif()
