cmake_minimum_required(VERSION 3.16)
project(config_genex_demo VERSION 1.2.0 LANGUAGES C)

# 单配置生成器（Make / Ninja）未传 -DCMAKE_BUILD_TYPE 时默认给 Debug，避免优化和调试信息都为空
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING
        "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

# 工程配置开关（存入 CMakeCache.txt，配置期可用 -D<名>=ON/OFF 覆盖）
option(SYSLAB_ENABLE_LOG  "Enable core_log() stdout output" ON)
option(SYSLAB_ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

# 引入官方 CTest 模块：自动声明 option(BUILD_TESTING ... ON) 并在开启时调用 enable_testing()
include(CTest)

add_subdirectory(libs/common)
add_subdirectory(libs/core)
add_subdirectory(libs/codec)
add_subdirectory(app)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
