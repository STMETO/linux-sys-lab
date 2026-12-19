# 不写死 STATIC：默认静态库 (.a)，传入 -DBUILD_SHARED_LIBS=ON 时自动切为动态库 (.so)
add_library(syslab_core
    src/core.c
)
add_library(syslab::core ALIAS syslab_core)

# 指定导出名 EXPORT_NAME：配合 NAMESPACE syslab::，导出目标名正好是 syslab::core
# （若不设 EXPORT_NAME，默认导出名会拼接成 syslab::syslab_core）
set_target_properties(syslab_core PROPERTIES EXPORT_NAME core)

# 区分“仓库内构建期”与“安装后的导出期”头文件目录，防止把本机绝对路径写死进安装包
target_include_directories(syslab_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(syslab_core PUBLIC c_std_11)
target_compile_options(syslab_core PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall;-Wextra>
)
