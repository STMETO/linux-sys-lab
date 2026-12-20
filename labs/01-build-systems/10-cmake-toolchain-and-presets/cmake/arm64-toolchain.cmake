# ARM64 (AArch64) Linux 交叉编译工具链文件
# 传入方式：cmake -S . -B build/arm64-debug -DCMAKE_TOOLCHAIN_FILE=cmake/arm64-toolchain.cmake
# （或通过 CMakePresets.json 的 "toolchainFile" 字段自动引用）

# 1. 声明目标运行环境（设置 CMAKE_SYSTEM_NAME 后，CMake 会自动将 CMAKE_CROSSCOMPILING 置为 TRUE）
set(CMAKE_SYSTEM_NAME      Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

# 2. 指定交叉编译器（用于将源码编译成 ARM64 机器码）
set(CMAKE_C_COMPILER   aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)

# 3. 指定目标板 Sysroot / 库搜索根目录（本容器中 Debian/Ubuntu 交叉工具链库位于 /usr/aarch64-linux-gnu；
#    对接泰山派等开发板厂商 SDK 时，此处替换为 SDK 的 sysroot 路径）
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)

# 4. 四大查找隔离策略（交叉编译最核心的防呆配置）：
#    PROGRAM: NEVER -> 查找构建期要在开发机上运行的工具（ninja/python/protoc），绝不去目标板目录找
#    LIBRARY: ONLY  -> 查找 .a/.so 库时只搜目标板 Sysroot，严禁误抓宿主机 x86_64 的 /usr/lib 导致架构错乱
#    INCLUDE: ONLY  -> 查找头文件时只搜目标板 Sysroot
#    PACKAGE: ONLY  -> 查找 *Config.cmake 包时只搜目标板 Sysroot
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
