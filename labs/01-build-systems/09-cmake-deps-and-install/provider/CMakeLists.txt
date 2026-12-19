cmake_minimum_required(VERSION 3.16)
project(SysLab VERSION 1.3.0 LANGUAGES C)

# 单配置生成器未指定 CMAKE_BUILD_TYPE 时默认 Debug
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING
        "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

# 标准开关：OFF 构建静态库 (.a)，ON 构建动态库 (.so)
option(BUILD_SHARED_LIBS   "Build syslab libraries as shared (.so) instead of static (.a)" OFF)
# 演示开关：切换通过 CMake 内置 FindZLIB 模块 还是 PkgConfig (.pc) 查找系统 zlib
option(SYSLAB_USE_PKGCONFIG "Find zlib via PkgConfig instead of CMake FindZLIB module" OFF)

# 引入标准安装目录变量：CMAKE_INSTALL_INCLUDEDIR (include)、CMAKE_INSTALL_LIBDIR (lib)、CMAKE_INSTALL_BINDIR (bin)
include(GNUInstallDirs)

# 当编译动态库 (.so) 并安装到非系统目录（如 /tmp/syslab-pkg）时，
# 让已安装的 .so 与可执行程序能在自身所在目录（$ORIGIN）找到同级 .so
if(UNIX AND NOT APPLE)
    set(CMAKE_INSTALL_RPATH "$ORIGIN:$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()

# 查找第三方外部依赖 zlib
if(SYSLAB_USE_PKGCONFIG)
    # 方式 B：通过 pkg-config 读取系统 zlib.pc，自动生成导入目标 PkgConfig::ZLIB_PC
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ZLIB_PC REQUIRED IMPORTED_TARGET zlib)
    set(SYSLAB_ZLIB_TARGET PkgConfig::ZLIB_PC)
else()
    # 方式 A：通过 CMake 内置 Module 脚本 FindZLIB.cmake 查找，生成导入目标 ZLIB::ZLIB
    find_package(ZLIB REQUIRED)
    set(SYSLAB_ZLIB_TARGET ZLIB::ZLIB)
endif()

add_subdirectory(libs/core)
add_subdirectory(libs/codec)
add_subdirectory(app)

# ─── 安装与导出规则（供外部项目通过 find_package(SysLab CONFIG REQUIRED) 使用） ───

# 1. 安装两个库目标（.a 或 .so），并把它们的元信息登记到导出集合 SysLabTargets
install(TARGETS syslab_core syslab_codec
    EXPORT  SysLabTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# 2. 安装公开头文件目录（保留 syslab/ 命名空间子目录）
install(DIRECTORY libs/core/include/syslab
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(DIRECTORY libs/codec/include/syslab
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# 3. 根据导出集合生成 SysLabTargets.cmake（自动加上 syslab:: 命名空间前缀）
install(EXPORT SysLabTargets
    FILE        SysLabTargets.cmake
    NAMESPACE   syslab::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SysLab
)

# 4. 生成 SysLabConfig.cmake（入口配置）与 SysLabConfigVersion.cmake（版本兼容检查）
include(CMakePackageConfigHelpers)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/SysLabConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/SysLabConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SysLab
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/SysLabConfigVersion.cmake
    VERSION       ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

# 5. 安装这两个包配置文件到 <prefix>/lib/cmake/SysLab/
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/SysLabConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/SysLabConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SysLab
)
