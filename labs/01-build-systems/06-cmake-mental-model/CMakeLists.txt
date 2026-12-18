# 1. 声明本工程所需的最低 CMake 版本（同时决定 CMake 内部策略行为）
cmake_minimum_required(VERSION 3.16)

# 2. 定义工程名称、版本号与语言（指定 LANGUAGES C 可跳过 C++ 编译器探测）
project(calc_demo VERSION 1.0.0 LANGUAGES C)

# 3. 声明一个名为 calc 的可执行程序目标及其源文件列表
add_executable(calc
    src/main.c
    src/math_ops.c
    src/format.c
)

# 4. 声明该目标需要 C11 语言标准
target_compile_features(calc PRIVATE c_std_11)

# 5. 为 calc 目标添加头文件搜索目录（等价于 gcc 的 -Iinclude）
target_include_directories(calc PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# 6. 为 calc 目标添加调试与警告编译选项
target_compile_options(calc PRIVATE
    -g
    -O0
    -Wall
    -Wextra
)
