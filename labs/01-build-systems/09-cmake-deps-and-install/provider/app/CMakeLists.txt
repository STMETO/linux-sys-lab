add_executable(provider_demo
    main.c
)

# 源码内联调用：链接的是 ALIAS 目标 syslab::codec
target_link_libraries(provider_demo PRIVATE syslab::codec)
