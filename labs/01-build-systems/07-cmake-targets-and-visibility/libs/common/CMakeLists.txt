# INTERFACE 库本身没有 .c 源文件，不编译出 .a/.so，只用来向外传递公共头文件和编译选项
add_library(syslab_common INTERFACE)

# 定义带命名空间风格的别名，供其他模块统一以 syslab::common 形式链接
add_library(syslab::common ALIAS syslab_common)

# INTERFACE 作用域：自己不编译，只把 include 目录和警告选项传递给链接我的下游目标
target_include_directories(syslab_common INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_options(syslab_common INTERFACE
    -g
    -O0
    -Wall
    -Wextra
)
target_compile_features(syslab_common INTERFACE c_std_11)
