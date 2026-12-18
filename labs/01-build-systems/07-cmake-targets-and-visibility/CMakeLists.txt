cmake_minimum_required(VERSION 3.16)
project(multi_target_demo VERSION 1.0.0 LANGUAGES C)

# 控制是否复现“把 PUBLIC 误写成 PRIVATE”导致的头文件传播中断故障（默认关闭）
option(BROKEN_VISIBILITY "Intentionally use PRIVATE instead of PUBLIC for codec -> core" OFF)

# 按目录引入各个独立子模块（每个子目录下都有自己的 CMakeLists.txt）
add_subdirectory(libs/common)
add_subdirectory(libs/core)
add_subdirectory(libs/codec)
add_subdirectory(app)
