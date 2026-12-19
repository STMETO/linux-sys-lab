add_executable(demo_app
    main.c
)

# 只需链接 syslab::codec，编译期宏、generated/ 路径、ASan 链接参数全部自动继承
target_link_libraries(demo_app PRIVATE syslab::codec)
