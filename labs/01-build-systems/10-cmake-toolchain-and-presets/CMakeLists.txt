cmake_minimum_required(VERSION 3.21)
project(sysinfo_cross_demo VERSION 1.0.0 LANGUAGES C)

# 单配置生成器未传 CMAKE_BUILD_TYPE 时默认 Debug
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING
        "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

option(SYSLAB_ENABLE_ASAN   "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
# 演示开关：开启后主动调用 find_library(z)，用于对比宿主机查找与 ARM64 Sysroot 隔离效果
option(CHECK_HOST_ZLIB_LEAK "Probe find_library(z) to demonstrate cross-compile sysroot isolation" OFF)

include(CTest)

# 在配置阶段打印清晰的构建摘要，方便一眼核对当前是不是交叉编译
message(STATUS "=== Build Summary ===")
message(STATUS "  CMAKE_CROSSCOMPILING : ${CMAKE_CROSSCOMPILING}")
message(STATUS "  Target System / Arch : ${CMAKE_SYSTEM_NAME} / ${CMAKE_SYSTEM_PROCESSOR}")
message(STATUS "  C Compiler           : ${CMAKE_C_COMPILER}")
message(STATUS "  Build Type           : ${CMAKE_BUILD_TYPE}")

if(CHECK_HOST_ZLIB_LEAK)
    find_library(PROBED_ZLIB NAMES z)
    message(STATUS "  [Sysroot Probe] find_library(z) => ${PROBED_ZLIB}")
endif()

# 公共静态库：检测目标架构与计算校验和
add_library(sysinfo_util STATIC
    src/sysinfo_util.c
)
add_library(syslab::sysinfo_util ALIAS sysinfo_util)

target_include_directories(sysinfo_util
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_features(sysinfo_util PUBLIC c_std_11)
target_compile_options(sysinfo_util PUBLIC
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall;-Wextra>
    $<$<BOOL:${SYSLAB_ENABLE_ASAN}>:-fsanitize=address,undefined;-fno-omit-frame-pointer>
)
target_link_options(sysinfo_util PUBLIC
    $<$<BOOL:${SYSLAB_ENABLE_ASAN}>:-fsanitize=address,undefined>
)
target_compile_definitions(sysinfo_util PUBLIC
    SYSLAB_BUILD_TYPE="$<CONFIG>"
)

# 主程序
add_executable(sysinfo_demo
    src/main.c
)
target_link_libraries(sysinfo_demo PRIVATE syslab::sysinfo_util)

# 单元测试（交叉编译时通常在 CMakePresets.json 中将 BUILD_TESTING 设为 OFF，因为开发机无法直接执行 ARM64 测试程序）
if(BUILD_TESTING)
    add_executable(test_sysinfo
        tests/test_sysinfo.c
    )
    target_link_libraries(test_sysinfo PRIVATE syslab::sysinfo_util)

    add_test(NAME unit_sysinfo COMMAND test_sysinfo)
    add_test(NAME cli_sysinfo_demo COMMAND sysinfo_demo)
    set_tests_properties(cli_sysinfo_demo PROPERTIES
        PASS_REGULAR_EXPRESSION "Checksum    : 0x1c1010cf"
    )
endif()
