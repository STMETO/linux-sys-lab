cmake_minimum_required(VERSION 3.16)
project(external_consumer VERSION 1.0.0 LANGUAGES C)

# 按 Config 模式查找已安装的 SysLab 包，要求主版本为 1 且版本 >= 1.3
# 配置时通过 -DCMAKE_PREFIX_PATH=/tmp/syslab-pkg 告知 CMake 去哪找安装前缀
find_package(SysLab 1.3 CONFIG REQUIRED)

add_executable(external_app
    main.c
)

# 外部消费端写法与 provider 内部一字不改：直接链接导入目标 syslab::codec！
# 头文件路径、syslab::core 依赖、以及底层的 -lz 全部自动传递过来
target_link_libraries(external_app PRIVATE syslab::codec)
