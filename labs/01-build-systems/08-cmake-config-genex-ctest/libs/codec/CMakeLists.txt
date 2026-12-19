add_library(syslab_codec STATIC
    src/codec.c
)
add_library(syslab::codec ALIAS syslab_codec)

target_include_directories(syslab_codec
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# codec.h 公开引用了 common_defs.h 与 core.h，因此两项依赖均为 PUBLIC
target_link_libraries(syslab_codec
    PUBLIC syslab::common
    PUBLIC syslab::core
)
