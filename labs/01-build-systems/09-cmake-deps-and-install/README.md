
# 实验 09：外部依赖接入（`find_package` / `PkgConfig`）与库安装导出

> 🎯 **目标**：从最原始的 `gcc -I -L -l` 出发，彻底看懂 CMake 的 **`IMPORTED` 导入目标**到底是什么；搞清遇到不同第三方库（CMake 官方自带 `Find*.cmake`、库作者提供 `*Config.cmake`、Linux 传统 `.pc` 文件、芯片原厂无配置裸库）时分别该怎么接入；再切换到库作者视角，学会用 `cmake --install`、`$<BUILD_INTERFACE>` / `$<INSTALL_INTERFACE>`、`EXPORT_NAME` 与 `install(EXPORT)` 把自己写的库打包交付给完全独立的外部工程使用。
>
> 🖥️ **运行环境**：`[Host 容器]`
>
> ⏱️ **预计耗时**：约 45 分钟
>
> 📖 **前置要求**：[实验 08：构建模式、configure_file、生成器表达式与 CTest](../08-cmake-config-genex-ctest/)

---

## 一、先不用记任何新语法：本实验到底在解决什么问题？

在实验 07 和 08 里，所有的库（`core`、`codec`）和主程序（`app`）都住在同一个代码仓库里，顶层直接用 `add_subdirectory()` 把大家的源码串在一起编译。

但真实工程中，你不可能把全世界所有库的源码都拷进自己的仓库。整个实验 09 只解决两个最现实的问题：

1. **怎么使用别人已经编好、安装在系统里的库？**
2. **怎么把自己写好的库打包交付出去，让别的独立项目不用拷源码也能直接用？**

为了把这两件事一次体验透，你可以把本实验想象成 **三个不同团队之间的接力**：

| 角色                                 | 负责开发什么                                                                                                           | 在本实验中的位置                              |
| ------------------------------------ | ---------------------------------------------------------------------------------------------------------------------- | --------------------------------------------- |
| **团队 A（系统第三方库）**     | 开发了著名的 `zlib` 压缩与 CRC-32 校验库，已经提前安装在容器系统里（只有现成的 `zlib.h` 和 `libz.so`，没有源码） | 系统目录 `/usr/include` 与 `/usr/lib/...` |
| **团队 B（你 —— 库作者）**   | 开发了 `SysLab` 编解码库（含 `syslab_core` 与 `syslab_codec`），内部调用了 `zlib`；写完后打包交付给下游        | 本实验的 [`provider/`](provider/) 目录       |
| **团队 C（外部独立应用团队）** | 开发业务程序 `external_app`，完全不碰 `provider/` 的源码，只拿你交付的安装包来编译自己的程序                       | 本实验的 [`consumer/`](consumer/) 目录       |

```mermaid
flowchart TD
    A["团队 A: 系统已安装的 zlib 库 (zlib.h + libz.so)"] -->|"1. 你作为使用者: 查找并调用 zlib"| B["团队 B (你): provider/ 工程 (开发 SysLab 编解码库)"]
    B -->|"2. 你作为库作者: 编译、安装并导出开发包"| PKG["交付目录 /tmp/syslab-pkg"]
    PKG -->|"3. 外部团队直接查找并链接 SysLab"| C["团队 C: consumer/ 独立工程 (external_app)"]

    style A fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style B fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style PKG fill:#fef3c7,stroke:#d97706,color:#78350f
    style C fill:#dcfce7,stroke:#16a34a,color:#14532d
```

看懂这张图，你就明白为什么本实验的目录里并排摆着 **`provider/`** 和 **`consumer/`** 两个完全独立的 CMake 工程了：

- **前半场（在 `provider/` 里当使用者）**：学习怎么查找并链接团队 A 的 `zlib`；
- **后半场（在 `provider/` 里当库作者 → 在 `consumer/` 里验收）**：学习怎么把 `SysLab` 安装导出成标准开发包，让独立的 `consumer/` 一行代码就能接上。

---

## 二、先忘掉 CMake，回到最熟悉的 `gcc`

在接触任何 CMake 新命令之前，必须先回想一下：**不用 CMake 时，我们是怎么用别人编好的库的？** 把这件事想明白，后面所有看似复杂的 CMake 命令都会变得顺理成章。

### 2.1 用 `gcc` 调别人的库，到底需要知道哪 4 件事？

假设你已经把 `SysLab` 编译好，连同公开头文件一起放进了 `/tmp/syslab-pkg/` 目录：

```text
/tmp/syslab-pkg/
├── include/
│   └── syslab/
│       ├── core.h            # 公开头文件
│       └── codec.h           # 公开头文件
└── lib/
    ├── libsyslab_core.a      # 编好的静态库
    └── libsyslab_codec.a     # 编好的静态库（内部调用了 core 和系统的 zlib）
```

现在团队 C 写了一份 `consumer/main.c`，里面写了 `#include "syslab/codec.h"` 并调用了压缩函数。如果直接用 `gcc` 手工编译，命令必须这样写：

```bash
gcc main.c \
    -I/tmp/syslab-pkg/include \
    -L/tmp/syslab-pkg/lib \
    -lsyslab_codec -lsyslab_core -lz \
    -o external_app
```

把这条命令拆开看，使用任何一个第三方库都逃不开这 **4 项基本信息**：

| 序号 | 必须知道的信息                   | 对应 `gcc` 参数                | 为什么需要它？                                                                                                                                                                                                                            |
| ---- | -------------------------------- | -------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| ①   | **头文件目录在哪**         | `-I/tmp/syslab-pkg/include`    | 让预处理器能展开 `#include "syslab/codec.h"`                                                                                                                                                                                            |
| ②   | **库文件目录在哪**         | `-L/tmp/syslab-pkg/lib`        | 让链接器知道去哪个文件夹找 `.a` 或 `.so`                                                                                                                                                                                              |
| ③   | **要链接哪些库、顺序怎样** | `-lsyslab_codec -lsyslab_core` | 实验 05 学过：静态库调用方 `codec` 必须排在被调用方 `core` 前面                                                                                                                                                                       |
| ④   | **这个库背后还依赖了谁**   | `-lz`                          | `libsyslab_codec.a` 内部调了 `zlib` 的 `crc32()`；**`ar rcs` 打静态库只是把 `codec.o` 装进归档包，并没有把 `libz` 的代码吞进来**，所以最终链接可执行程序时必须补上 `-lz`，否则必报 `undefined reference to 'crc32'` |

```mermaid
flowchart LR
    H["/tmp/syslab-pkg/include (头文件)"] -->|"-I 查找"| CC["gcc 编译 main.c -> main.o"]
    CC --> LD["ld 链接器"]
    L1["libsyslab_codec.a + libsyslab_core.a"] -->|"-L 与 -l 按序输入"| LD
    L2["系统 libz.so"] -->|"补齐底层依赖 -lz"| LD
    LD --> APP["external_app"]

    style H fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style L1 fill:#fef3c7,stroke:#d97706,color:#78350f
    style L2 fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style APP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

### 2.2 如果在 `CMakeLists.txt` 里把这些路径直接写死会怎样？

用实验 06 ~ 07 学过的知识，你其实已经能写出下面这种“硬编码路径”的 CMake：

```cmake
# ❌ 能跑通，但工程上寸步难行的硬编码写法
add_executable(external_app main.c)
target_include_directories(external_app PRIVATE /tmp/syslab-pkg/include)
target_link_libraries(external_app PRIVATE
    /tmp/syslab-pkg/lib/libsyslab_codec.a
    /tmp/syslab-pkg/lib/libsyslab_core.a
    z
)
```

这样写马上会撞上两堵墙：

1. **换台机器就崩**：同事把库装在 `/usr/local/`，服务器装在 `/opt/syslab/`，嵌入式 ARM64 交叉编译环境放在 `/opt/rk3566-sdk/sysroot/usr/`——难道每换一台机器都要改 `CMakeLists.txt`？
2. **内部依赖全靠调用方去猜**：调用方明明只想用 `codec`，却必须打听清楚“`codec` 底层还用了 `core` 和 `zlib`，而且 `codec` 得写在 `core` 前面”。万一下个版本 `codec` 内部又加了 OpenSSL，所有下游项目的 `CMakeLists.txt` 全都要跟着改！

怎么破局？思路非常简单：**让 CMake 在当前机器上自动找出库装在哪，并把上面那 4 项信息（头文件路径、库文件路径、自身依赖关系）全部封装进一个现成的 Target 对象里**。

这个专门用来代表“磁盘上已经编好的外部库”的 Target，就叫 **`IMPORTED`（导入目标）**。

---

## 三、核心基石：彻底看穿 `IMPORTED` 导入目标

在学 `find_package()` 之前，先把 `IMPORTED` 目标的底牌掀开。

回想实验 07 里创建内部库的命令：

```cmake
# 普通目标：手里有 core.c 源码，让 CMake 编译生成 libsyslab_core.a
add_library(syslab_core STATIC src/core.c)
```

而对于别人已经编好放在磁盘上的库（比如系统的 `/usr/lib/x86_64-linux-gnu/libz.so`），我们既没有源码，也不需要重新编译。CMake 允许你加上 **`IMPORTED`** 关键字，为它建一张“**现成库名片**”：

```cmake
# 1. 建一张“现成外部库”的空名片（IMPORTED 表示文件已在磁盘上，不要去编译它）
#    UNKNOWN 表示让 CMake 根据文件后缀自动识别它是 .a 还是 .so（也可明确写 STATIC / SHARED）
add_library(ZLIB::ZLIB UNKNOWN IMPORTED)

# 2. 往这张名片里填入库文件的真实路径、头文件目录（还可以填它依赖的其它库）
set_target_properties(ZLIB::ZLIB PROPERTIES
    IMPORTED_LOCATION             "/usr/lib/x86_64-linux-gnu/libz.so"
    INTERFACE_INCLUDE_DIRECTORIES "/usr/include"
)
```

你可以直接把这张 `IMPORTED` 名片类比成 C 语言里的一个结构体实例：

```c
struct ImportedLibraryCard {
    const char *target_name;   /* "ZLIB::ZLIB" */
    const char *lib_file;      /* "/usr/lib/x86_64-linux-gnu/libz.so" */
    const char *include_dir;   /* "/usr/include" */
    const char *link_deps;     /* 它背后还依赖哪些库（没有则为空） */
};
```

把 **普通目标** 与 **`IMPORTED` 导入目标** 放在一起对比：

| 对比维度                     | 普通目标（实验 07 学过）                        | `IMPORTED` 导入目标（本实验核心）                                 |
| ---------------------------- | ----------------------------------------------- | ------------------------------------------------------------------- |
| 库文件是否已存在？           | 还没有，等待 `cmake --build` 编译生成         | **已经存在于磁盘上**                                          |
| 是否需要 `.c` 源码？       | 需要（`INTERFACE` 库除外）                    | **不需要源码，也不参与编译**                                  |
| 创建语法                     | `add_library(name STATIC a.c)`                | `add_library(ns::name STATIC IMPORTED)`                           |
| 能否携带头文件路径与依赖库？ | 可以（通过 `PUBLIC` / `INTERFACE`）         | **完全可以**（写在这张名片的 `INTERFACE_*` 属性里）         |
| 下游怎么使用它？             | `target_link_libraries(app PRIVATE ns::name)` | **一模一样**：`target_link_libraries(app PRIVATE ns::name)` |

记住这句贯穿全篇的结论：

> **后面你要见到的 `ZLIB::ZLIB`、`PkgConfig::ZLIB_PC`、`syslab::codec`，撕掉包装全都是上面那几行 `add_library(... IMPORTED)` 代码建出来的“名片”！**
> 一旦谁帮你把这张名片建好了，你只需要写一行 `target_link_libraries(我的目标 PRIVATE 名片名)`，头文件路径、库文件位置、底层依赖顺序就全自动传过来了。

---

## 四、前半场（当使用者）：谁来帮我们填这张 `IMPORTED` 名片？

现在最关键的问题来了：我们当然不想自己写死 `/usr/lib/x86_64-linux-gnu/libz.so` 去手工填名片——**那谁来帮我们在当前电脑上自动搜索库的位置，并把这张 `IMPORTED` 名片填好？**

这就是 **`find_package()`** 和 **`PkgConfig`** 干的活！（注意：`find_package` **只负责在本地磁盘查找已经装好的库并生成名片**，它不是 `apt` 或 `pip`，不会上网帮你下载或编译第三方库。）

在 Linux 和嵌入式开发中，你拿到的第三方库一共有 **4 种真实处境**，我们逐个看清：

### 4.1 处境一：使用 `zlib`、`OpenSSL` 等经典知名老库 —— Module 模式（`FindXXX.cmake`）

`zlib` 诞生于 1995 年，比 CMake 还早好几年。系统装完 `zlib1g-dev` 后，磁盘上只有 `/usr/include/zlib.h` 和 `/usr/lib/x86_64-linux-gnu/libz.so`，**`zlib` 官方并没有随包附带任何 `.cmake` 文件**。

那为什么我们在 `CMakeLists.txt` 里只写一句：

```cmake
find_package(ZLIB REQUIRED)
```

就能直接拿到 `ZLIB::ZLIB` 这张名片呢？（`REQUIRED` 表示找不到就立刻报错停止配置。）

原因很简单：因为 `zlib`、`OpenSSL`、`CURL`、`Threads`（`pthread`）这些库全世界都在用，**CMake 官方团队提前替它们写好了“侦探查找脚本”**，随 CMake 一起安装在容器的 `/usr/share/cmake-3.22/Modules/` 目录下，文件名统一叫 **`Find<包名>.cmake`**（例如 `FindZLIB.cmake`）。

你可以在容器终端里随时运行下面这条命令，看看 CMake 官方一共自带了哪些 `Find*.cmake`：

```bash
cmake --help-module-list | grep '^Find' | head -n 10
```

`FindZLIB.cmake` 里面干的事情完全没有魔法，简化后就是三步：

1. 调用 `find_path(ZLIB_INCLUDE_DIR NAMES zlib.h)` 去系统标准目录搜 `zlib.h` 在哪；
2. 调用 `find_library(ZLIB_LIBRARY NAMES z)` 去系统库目录搜 `libz.so` 或 `libz.a` 在哪；
3. 调用 `add_library(ZLIB::ZLIB UNKNOWN IMPORTED)` 把搜到的路径填进名片，交还给你！

```mermaid
flowchart LR
    FP["find_package(ZLIB REQUIRED)"] --> MOD["执行官方脚本 FindZLIB.cmake"]
    MOD --> H["搜出 /usr/include/zlib.h"]
    MOD --> L["搜出 /usr/lib/.../libz.so"]
    H --> CARD["自动创建 ZLIB::ZLIB 导入目标名片"]
    L --> CARD

    style MOD fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style CARD fill:#dcfce7,stroke:#16a34a,color:#14532d
```

这种 **靠 `Find<包名>.cmake` 侦探脚本主动去磁盘搜文件** 的方式，就叫 `find_package` 的 **Module（模块）模式**。

---

### 4.2 如果我要用芯片原厂库（比如 `RKDemo`），CMake 官方怎么可能自带 `FindRKDemo.cmake`？

你肯定马上会想到这个问题：**全世界有几十万个第三方库，还有大量瑞芯微、海思、英伟达等芯片原厂给的 SDK 库，CMake 官方根本不可能认识它们，也绝不可能自带 `FindRKDemo.cmake`！**

而且就算官方替某些库写了 `Find*.cmake`，万一那个库升级改了库文件名或新增了依赖，CMake 自带的旧脚本就失效了。

遇到 CMake 官方没自带 `Find*.cmake` 的库，工程上有 **三种标准解决办法**（按推荐优先级排列）：

#### 办法 A（现代首选）：库作者自己随包提供说明书 —— Config 模式（`XXXConfig.cmake`）

谁最清楚一个库的头文件装在哪、库文件叫什么、底层还依赖了谁？**当然是这个库的作者自己！**

所以现代 CMake 推崇的做法是：库作者在安装库时，除了安装 `include/` 和 `lib/`，顺手在 `lib/cmake/<包名>/` 目录下放好两份“官方说明书”：

- **`<包名>Config.cmake`**（或 `<小写包名>-config.cmake`）：总入口说明书；
- **`<包名>Targets.cmake`**：里面直接写好了 `add_library(<包名>::xxx ... IMPORTED)` 名片定义！

作为使用者，你只需要写：

```cmake
find_package(SysLab 1.3 CONFIG REQUIRED)
```

如果这个库装在非系统标准目录（例如 `/tmp/syslab-pkg` 或 `/opt/rk_demo`），配置时用 `-DCMAKE_PREFIX_PATH=/tmp/syslab-pkg` 指一下路，CMake 直接打开库作者给的说明书，连猜带搜都省了！这种方式就叫 **Config（配置）模式**。**本实验后半场，我们就会亲手为自己的 `SysLab` 生成这套说明书。**

#### 办法 B（Linux 传统 C 库常用）：借助 `PkgConfig` 读取 `.pc` 文件

很多老牌 Linux 开源 C 库（比如 `libusb`、`gtk`、`ffmpeg`、`gstreamer`）不用 CMake 构建，没提供 `*Config.cmake`，但它们遵循 Linux 多年的传统，在安装时放了一份 **`.pc` 文本名片**（给独立命令行工具 `pkg-config` 读取）。

例如容器里的 `zlib` 就装了一份 `/usr/lib/x86_64-linux-gnu/pkgconfig/zlib.pc`，内容非常直白：

```ini
prefix=/usr
exec_prefix=${prefix}
libdir=${prefix}/lib/x86_64-linux-gnu
includedir=${prefix}/include

Name: zlib
Description: zlib compression library
Version: 1.2.11
Libs: -L${libdir} -lz
Cflags: -I${includedir}
```

在终端敲 `pkg-config --libs zlib` 就会输出 `-lz`。而在 CMake 里，只需两行就能调用 `pkg-config` 把任意 `.pc` 文件自动变成一张 `IMPORTED` 名片：

```cmake
find_package(PkgConfig REQUIRED)                              # 1. 先确认系统装了 pkg-config 工具
pkg_check_modules(ZLIB_PC REQUIRED IMPORTED_TARGET zlib)      # 2. 读 zlib.pc，自动生成导入目标 PkgConfig::ZLIB_PC
```

这里的 `ZLIB_PC` 是你自己起的名字前缀，`zlib` 是 `.pc` 文件名（去掉 `.pc` 后缀），加上 **`IMPORTED_TARGET`** 关键字后，就会自动生成 **`PkgConfig::ZLIB_PC`** 名片，链接写法和 `ZLIB::ZLIB` 完全一致！

#### 办法 C（嵌入式裸库兜底）：原厂只丢给你 `.h` 和 `.so`，啥配置文件都没有！

做嵌入式开发时最常遇到这种情况：芯片原厂 SDK 里只有一个 `include/rk_demo.h` 和一个 `lib/librk_demo.so`，既没有 `*Config.cmake` 也没有 `.pc`。

这时你完全可以 **在自己的工程里写一份 15 行的 `cmake/FindRKDemo.cmake`**（机制和 CMake 官方的 `FindZLIB.cmake` 完全一样）：

```cmake
# 文件路径：你的工程/cmake/FindRKDemo.cmake
find_path(RKDemo_INCLUDE_DIR NAMES rk_demo.h)          # 1. 搜头文件目录
find_library(RKDemo_LIBRARY  NAMES rk_demo)            # 2. 搜 librk_demo.so 或 librk_demo.a

include(FindPackageHandleStandardArgs)                 # 3. 官方标准检查宏：没搜到时按 REQUIRED 报错
find_package_handle_standard_args(RKDemo
    REQUIRED_VARS RKDemo_INCLUDE_DIR RKDemo_LIBRARY
)

if(RKDemo_FOUND AND NOT TARGET RKDemo::RKDemo)         # 4. 现场创建 IMPORTED 导入目标名片！
    add_library(RKDemo::RKDemo UNKNOWN IMPORTED)
    set_target_properties(RKDemo::RKDemo PROPERTIES
        IMPORTED_LOCATION             "${RKDemo_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${RKDemo_INCLUDE_DIR}"
    )
endif()
```

然后在你的顶层 `CMakeLists.txt` 里把 `cmake/` 目录加入 **`CMAKE_MODULE_PATH`**，就能像官方库一样 `find_package(RKDemo REQUIRED)` 了：

```cmake
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
find_package(RKDemo REQUIRED)
target_link_libraries(my_app PRIVATE RKDemo::RKDemo)
```

---

### 4.3 一张图 + 两张表，彻底厘清查找顺序、路径变量与三个 `.cmake` 文件名

当你写下 `find_package(XXX REQUIRED)`（不强行指定模式）时，CMake 默认按“**先 Module 模式、找不到再 Config 模式**”的顺序查找：

```mermaid
flowchart TD
    START["执行 find_package(XXX REQUIRED)"] --> M1{"1. Module 模式: CMAKE_MODULE_PATH 或官方目录里有 FindXXX.cmake 吗?"}
    M1 -->|"有"| RUNM["运行 FindXXX.cmake 主动搜索 .h 和 .a/.so"]
    M1 -->|"没有"| C1{"2. Config 模式: CMAKE_PREFIX_PATH 或系统目录里有 XXXConfig.cmake 吗?"}
    C1 -->|"有"| RUNC["运行库作者提供的 XXXConfig.cmake -> 加载 XXXTargets.cmake"]
    C1 -->|"没有"| ERR["配置失败报错 (Could not find a package...)"]
    RUNM --> CARD["得到 XXX::XXX 导入目标名片"]
    RUNC --> CARD

    style RUNM fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style RUNC fill:#fef3c7,stroke:#d97706,color:#78350f
    style CARD fill:#dcfce7,stroke:#16a34a,color:#14532d
    style ERR fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

> 如果你明确知道目标库有作者自带的 `Config` 文件（比如后半场的 `SysLab`），可以在命令里写上 `CONFIG` 关键字（`find_package(SysLab 1.3 CONFIG REQUIRED)`），让 CMake 跳过第一步直接进 Config 模式，报错提示也更精准。

#### 极易混淆的两个路径变量：`CMAKE_MODULE_PATH` vs `CMAKE_PREFIX_PATH`

| 变量名                          | 它是给谁指路的？                                    | 里面放着什么文件？                                                                | 典型设置方式                                                                                      |
| ------------------------------- | --------------------------------------------------- | --------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------- |
| **`CMAKE_MODULE_PATH`** | 给 **Module 模式** 找“侦探脚本”             | 你自己工程里写的 `FindXXX.cmake`                                                | 在 `CMakeLists.txt` 里写 `list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")` |
| **`CMAKE_PREFIX_PATH`** | 告诉 CMake **第三方库本身装在哪个目录前缀下** | 该目录下的 `include/*.h`、`lib/lib*.a` 以及 `lib/cmake/XXX/XXXConfig.cmake` | 在命令行传 `-DCMAKE_PREFIX_PATH=/tmp/syslab-pkg`（换机器可随时改，不写死进代码）                |

#### 极易混淆的三个 `.cmake` 文件：三句话彻底分清

| 文件名                         | 由谁提供？                                                   | 一句话说清它的职责                                                                                                                                       |
| ------------------------------ | ------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **`FindXXX.cmake`**    | CMake 官方，或调用方自己写                                   | **“我自己派侦探去找库”** —— 库作者没给 CMake 配置时，主动搜索 `.h` 和 `.so/.a` 并现场捏出 `IMPORTED` 名片                                |
| **`XXXConfig.cmake`**  | 库作者安装时提供                                             | **“库作者给的总入口说明书”** —— 下游 `find_package(XXX CONFIG)` 最先打开它，负责先找齐底层依赖（如 `zlib`），再引入下面的 `Targets` 文件 |
| **`XXXTargets.cmake`** | 库作者通过 `install(EXPORT)` 由 CMake **全自动生成** | **“库作者导出的名片清单”** —— 真正存放 `add_library(XXX::xxx ... IMPORTED)`、头文件路径与库文件位置的脚本                                    |

> 为什么要把 `XXXConfig.cmake` 和 `XXXTargets.cmake` 拆成两个文件？因为职责和生成方式不同：`Targets.cmake` 里有大量繁琐的目标属性和路径映射，全交给 CMake 自动生成最不容易出错；而 `Config.cmake` 由库作者通过简短模板控制，方便在加载目标前插入“先检查依赖库 `find_dependency(ZLIB)`”或自定义开关逻辑。

---

### 4.4 现在看 `provider/` 查找并链接 `zlib` 的真实代码

理解了上面的背景，现在打开 [`provider/CMakeLists.txt`](provider/CMakeLists.txt) 看查找 `zlib` 的这一段，每一行都一目了然：

```cmake
# 演示开关：默认 OFF 用 CMake 官方 FindZLIB.cmake；传 -DSYSLAB_USE_PKGCONFIG=ON 则体验 PkgConfig
option(SYSLAB_USE_PKGCONFIG "Find zlib via PkgConfig instead of CMake FindZLIB module" OFF)

if(SYSLAB_USE_PKGCONFIG)
    # 走处境二办法 B：读系统 zlib.pc，生成名片 PkgConfig::ZLIB_PC
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ZLIB_PC REQUIRED IMPORTED_TARGET zlib)
    set(SYSLAB_ZLIB_TARGET PkgConfig::ZLIB_PC)
else()
    # 走处境一 Module 模式：调官方 FindZLIB.cmake，生成名片 ZLIB::ZLIB
    find_package(ZLIB REQUIRED)
    set(SYSLAB_ZLIB_TARGET ZLIB::ZLIB)
endif()
```

这里用普通变量 `SYSLAB_ZLIB_TARGET` 把名片名字存起来，这样在 [`provider/libs/codec/CMakeLists.txt`](provider/libs/codec/CMakeLists.txt) 里无论走哪种查找方式，链接代码都完全不用改：

```cmake
target_link_libraries(syslab_codec
    PUBLIC  syslab::core
    PRIVATE ${SYSLAB_ZLIB_TARGET}
)
```

为什么 `syslab::core` 用 `PUBLIC`，而 `zlib` 用 `PRIVATE`？直接用实验 07 的原则判断：

- 打开 [`provider/libs/codec/include/syslab/codec.h`](provider/libs/codec/include/syslab/codec.h)：公开头文件里写了 `#include "syslab/core.h"`，但 **并没有** `#include <zlib.h>`；
- `<zlib.h>` 只在内部实现 [`provider/libs/codec/src/codec.c`](provider/libs/codec/src/codec.c) 里包含（调用了 `crc32()`、`compress()`、`uncompress()`）。所以对 `zlib` 用 **`PRIVATE`**，不把 `zlib.h` 暴露给下游。

到这里，前半场“怎么使用别人的库”已经彻底打通了！

---

## 五、后半场（当库作者）：把 `SysLab` 安装并导出成标准开发包

现在切换身份：我们的 `provider/` 里有 `syslab_core` 和 `syslab_codec` 两个库，外加一个内部测试程序 `provider_demo`：

```mermaid
flowchart BT
    CORE["syslab::core"] -->|"PUBLIC"| CODEC["syslab::codec"]
    ZLIB["ZLIB::ZLIB"] -->|"PRIVATE"| CODEC
    CODEC -->|"PRIVATE"| DEMO["provider_demo (内部示例)"]

    style CORE fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style ZLIB fill:#f3e8ff,stroke:#9333ea,color:#581c87
    style CODEC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style DEMO fill:#dcfce7,stroke:#16a34a,color:#14532d
```

我们要把这两个库打包交付给外部独立工程 `consumer/`。整个过程分 **5 个小台阶**，每一步只解决一个具体问题。

---

### 5.1 台阶一：先分清三个目录与 `cmake --install` 命令

在实验 06 ~ 08 里你只用过两条命令：配置（`cmake -S ... -B ...`）和编译（`cmake --build ...`）。本实验多出第三条命令 —— **安装（`cmake --install`）**：

```bash
cmake -S provider -B build-provider -G Ninja                 # 1. 配置
cmake --build build-provider                                 # 2. 编译
cmake --install build-provider --prefix /tmp/syslab-pkg      # 3. 安装交付！
```

初学者最容易把“构建目录”和“安装目录”混为一谈，其实三个目录分工截然不同：

```mermaid
flowchart LR
    SRC["1. provider/ (源码目录: 含全部 .c 源码与内部文件)"] -->|"cmake -S -B & --build"| BLD["2. build-provider/ (构建目录: 满地 .o、缓存和中间文件)"]
    BLD -->|"cmake --install --prefix"| INS["3. /tmp/syslab-pkg/ (安装目录: 只挑出干净的公开 .h、.a/.so 和 .cmake 说明书交付出去)"]

    style SRC fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style BLD fill:#fef3c7,stroke:#d97706,color:#78350f
    style INS fill:#dcfce7,stroke:#16a34a,color:#14532d
```

- **“安装”不等于必须装进操作系统的 `/usr` 目录**（写 `/usr` 需要 `sudo` 还会弄乱系统环境）；通过 `--prefix /tmp/syslab-pkg`，我们可以把干净的交付包生成到任意文件夹，直接打包发给别的团队，或者给本地另一个独立工程调用。
- 为了不在代码里硬写 `"include"`、`"lib"`、`"bin"`（不同 Linux 发行版库目录可能叫 `lib` 或 `lib64`），`provider/CMakeLists.txt` 开头加载了官方规范模块 **`include(GNUInstallDirs)`**，它会自动提供三个标准相对路径变量：
  - `${CMAKE_INSTALL_INCLUDEDIR}` → `include`
  - `${CMAKE_INSTALL_LIBDIR}` → `lib`（或 `lib64`）
  - `${CMAKE_INSTALL_BINDIR}` → `bin`
- 同时顶层还写了 `option(BUILD_SHARED_LIBS ... OFF)`，并在 `add_library(syslab_core src/core.c)` 中 **不写死 `STATIC`**：默认编静态库 `.a`，配置时传 `-DBUILD_SHARED_LIBS=ON` 就自动切为动态库 `.so`（顺带用 `set(CMAKE_INSTALL_RPATH "$ORIGIN:...")` 让安装到非系统目录的 `.so` 能自动找到同目录的兄弟 `.so`，无需手配 `LD_LIBRARY_PATH`）。

---

### 5.2 台阶二：解决“仓库内路径”与“安装后路径”的冲突（`$<BUILD_INTERFACE>` vs `$<INSTALL_INTERFACE>`）

打开 [`provider/libs/core/CMakeLists.txt`](provider/libs/core/CMakeLists.txt)，你会看到头文件目录没有像实验 07 那样直接写 `${CMAKE_CURRENT_SOURCE_DIR}/include`，而是包了两层生成器表达式：

```cmake
target_include_directories(syslab_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
```

这串代码看着吓人，其实解决的是一个极其朴素的问题 —— **同一个 `core.h`，在“你自己编译时”和“安装交付给别人后”，路径根本不一样！**

- **你自己在 `provider/` 仓库内部编译 `codec` 和 `provider_demo` 时**：文件还没安装呢，头文件在你的源码目录 `/home/debug-learning-lab/.../provider/libs/core/include`；
- **执行 `cmake --install` 安装到 `/tmp/syslab-pkg` 交付给别人后**：头文件在 `/tmp/syslab-pkg/include`（而且别人可能把整个文件夹移到 `/opt/syslab`）。

如果你还按实验 07 那样直接写 `PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include`，CMake 在导出安装包时会直接报错拦住你：*不允许把本机源码树的绝对路径写进导出的安装包里*（否则包发到别人电脑上必挂）！

加上这两个开关生成器表达式，CMake 就知道在不同场合各用哪条路径了：

```mermaid
flowchart TD
    INC["syslab_core 的公开头文件目录"] --> B["仓库内部编译时 (cmake --build)"]
    INC --> I["生成安装导出包时 (cmake --install)"]
    B --> BI["$<BUILD_INTERFACE:...> 生效"]
    I --> II["$<INSTALL_INTERFACE:...> 生效"]
    BI --> P1["使用源码路径 .../provider/libs/core/include"]
    II --> P2["写入相对路径 ${_IMPORT_PREFIX}/include (搬到哪都能用!)"]

    style BI fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style II fill:#dcfce7,stroke:#16a34a,color:#14532d
```

另外留意一个好习惯：我们的头文件放在 `include/syslab/core.h`（多套了一层 `syslab/` 文件夹）。这样无论是仓库内还是安装后，代码里统一写 `#include "syslab/core.h"`，永远不会和别的库里的 `core.h` 撞名。

---

### 5.3 台阶三：统一仓库内外名字（`ALIAS`、`EXPORT_NAME` 与 `NAMESPACE`）

在 `provider/libs/core/CMakeLists.txt` 里还有紧挨着的三行：

```cmake
add_library(syslab_core src/core.c)
add_library(syslab::core ALIAS syslab_core)
set_target_properties(syslab_core PROPERTIES EXPORT_NAME core)
```

这三个名字各自管哪一段？一张表就彻底理顺：

| 代码                                                   | 名字变成什么                                         | 作用范围                                    | 为什么需要它？                                                                                                        |
| ------------------------------------------------------ | ---------------------------------------------------- | ------------------------------------------- | --------------------------------------------------------------------------------------------------------------------- |
| `add_library(syslab_core ...)`                       | `syslab_core`                                      | 真实目标名                                  | 决定了编译出来的库文件名叫 `libsyslab_core.a`（而不是泛泛的 `libcore.a`，避免系统重名）                           |
| `add_library(syslab::core ALIAS ...)`                | `syslab::core`                                     | **仅 `provider/` 仓库内部**         | 让仓库内部的 `provider_demo` 能用 `syslab::core` 这个名字链接                                                     |
| `EXPORT_NAME core` + 导出时的 `NAMESPACE syslab::` | `syslab::` + `core` = **`syslab::core`** | **安装导出后给外部 `consumer/` 用** | 导出目标名默认是 `<NAMESPACE><真实目标名>`，如果不设 `EXPORT_NAME core`，就会拼成啰嗦的 `syslab::syslab_core`！ |

这样配好后，不管是在仓库内部还是外部独立工程，大家链接时写的名字 **100% 统一都是 `syslab::core` 和 `syslab::codec`**！

---

### 5.4 台阶四：复制文件并导出名片清单（`install` 与 `install(EXPORT)`）

现在看 [`provider/CMakeLists.txt`](provider/CMakeLists.txt) 下半部分的第 1 ~ 3 条安装规则：

```cmake
# 1. 安装两个库文件（.a 或 .so），同时把这两个目标登记到导出清单 SysLabTargets 中
# 表示我要安装以下两个目标产生的文件：syslab_core,syslab_codec
install(TARGETS syslab_core syslab_codec
    EXPORT  SysLabTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# 2. 把两个库的公开头文件目录复制到 <安装前缀>/include/syslab/
install(DIRECTORY libs/core/include/syslab
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(DIRECTORY libs/codec/include/syslab
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# 3. 把刚刚登记的 SysLabTargets 清单真正写成 SysLabTargets.cmake 名片文件！
# 请 CMake 遍历之前登记到 SysLabTargets 集合中的所有目标，
# 根据目标的属性自动生成导入目标描述文件，给导出的目标统一增加 syslab:: 前缀，
# 并将文件安装到 lib/cmake/SysLab 目录。
install(EXPORT SysLabTargets
    FILE        SysLabTargets.cmake
    NAMESPACE   syslab::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SysLab
)
```

把“安装文件”和“导出目标”分开理解，一下子就通透了：

- **第 1、2 步（普通 `install` —— 交付库文件与头文件）**：负责把编好的 `.a`（归类为 `ARCHIVE`）或 `.so`（归类为 `LIBRARY`）复制到 `lib/`，把 `.h` 复制到 `include/syslab/`。（注意 `libs/core/include/syslab` 末尾 **不加 `/`**，表示连同 `syslab` 这层文件夹一起拷过去。）如果只做第 1、2 步，别人已经能用原始 `gcc -I -L -l` 硬编码编译了，但还没有 CMake 名片。
- **第 1 步里的 `EXPORT SysLabTargets` + 第 3 步 `install(EXPORT ...)`（交付说明书）**：
  - `EXPORT SysLabTargets` 先把 `syslab_core` 和 `syslab_codec` 的名字记在一张叫 `SysLabTargets` 的清单上；
  - `install(EXPORT SysLabTargets ...)` 则把清单上所有目标的头文件路径、库文件位置、相互依赖关系，**全自动翻译成前面第三节讲过的 `add_library(syslab::codec STATIC IMPORTED)` 代码**，写入 `<安装前缀>/lib/cmake/SysLab/SysLabTargets.cmake`（具体二进制文件路径会配套写进同目录的 `SysLabTargets-debug.cmake`）。

```mermaid
flowchart LR
    subgraph P["Provider 库作者一侧"]
        T["普通 Target (syslab_core / syslab_codec)"] --> EXP["install(TARGETS ... EXPORT) + install(EXPORT)"]
    end
    EXP -->|"自动生成"| FILE["SysLabTargets.cmake + SysLabTargets-debug.cmake"]
    subgraph C["Consumer 外部使用者一侧"]
        FILE -->|"加载后变成"| IMP["IMPORTED 导入目标 (syslab::core / syslab::codec)"]
    end

    style T fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style FILE fill:#fef3c7,stroke:#d97706,color:#78350f
    style IMP fill:#dcfce7,stroke:#16a34a,color:#14532d
```

> 一句话点破本质：**库作者执行 `EXPORT`（导出普通目标），库使用者就获得了 `IMPORTED`（导入目标名片）！**

---

### 5.5 台阶五：补齐总入口 `SysLabConfig.cmake` 与版本校验 `SysLabConfigVersion.cmake`

还差最后一步！前面 4.3 节讲过，当外部工程执行 `find_package(SysLab 1.3 CONFIG REQUIRED)` 时，CMake **不会** 直接去找 `SysLabTargets.cmake`，而是固定去找两个入口文件：

1. **`SysLabConfigVersion.cmake`**：核对当前安装的 `1.3.0` 版本满不满足下游要求的 `1.3`；
2. **`SysLabConfig.cmake`**：整个包的总入口脚本。

看 [`provider/CMakeLists.txt`](provider/CMakeLists.txt) 最后的生成与安装代码（这属于固定样板，能看懂作用即可，以后发库直接照抄模板）：

```cmake
include(CMakePackageConfigHelpers)

# 根据 SysLabConfig.cmake.in 模板生成总入口 SysLabConfig.cmake
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/SysLabConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/SysLabConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SysLab
)

# 自动生成版本检查文件（SameMajorVersion 表示主版本号相同且版本 >= 请求值即兼容）
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/SysLabConfigVersion.cmake
    VERSION       ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

# 把这两个文件也安装进 <prefix>/lib/cmake/SysLab/
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/SysLabConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/SysLabConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/SysLab
)
```

是不是觉得 `SysLabConfig.cmake.in` 特别眼熟？和实验 08 的 `syslab_config.h.in` 对比一下就秒懂了：

| 对比项     | 实验 08：`syslab_config.h.in`        | 实验 09：`SysLabConfig.cmake.in`                   |
| ---------- | -------------------------------------- | ---------------------------------------------------- |
| 处理命令   | `configure_file()`                   | `configure_package_config_file()`                  |
| 生成产物   | `syslab_config.h`                    | `SysLabConfig.cmake`                               |
| 给谁读的？ | **给 C 编译器（GCC）预处理读的** | **给下游工程的 CMake（`find_package`）读的** |

打开模板 [`provider/cmake/SysLabConfig.cmake.in`](provider/cmake/SysLabConfig.cmake.in) 看里面写了什么：

```cmake
@PACKAGE_INIT@

# 下游 find_package(SysLab) 时，替下游自动查找本库依赖的第三方库 ZLIB
include(CMakeFindDependencyMacro)
if(@SYSLAB_USE_PKGCONFIG@)
    find_dependency(PkgConfig)
    pkg_check_modules(ZLIB_PC REQUIRED IMPORTED_TARGET zlib)
else()
    find_dependency(ZLIB)
endif()

# 加载由 install(EXPORT SysLabTargets ...) 生成的导入目标定义（syslab::core、syslab::codec）
include("${CMAKE_CURRENT_LIST_DIR}/SysLabTargets.cmake")

check_required_components(SysLab)
```

这里有一个 **极其值得想透的问题**：**既然 `provider` 编译时已经找过 `zlib` 了，为什么在给下游的 `SysLabConfig.cmake.in` 里还要再写一遍 `find_dependency(ZLIB)`？**

回想第二节讲的静态库原理就全通了：

1. `libsyslab_codec.a` 只是 `codec.o` 的打包归档，**`zlib` 的代码并没有装进 `libsyslab_codec.a` 里**；
2. 虽然 `codec` 当初用了 `PRIVATE ZLIB::ZLIB`（阻止了 `zlib.h` 头文件路径传给下游），但为了保证下游最终链接可执行程序时不缺 `-lz`，CMake 在生成的 `SysLabTargets.cmake` 里自动写了一句 `INTERFACE_LINK_LIBRARIES "syslab::core;$<LINK_ONLY:ZLIB::ZLIB>"`（只传递链接依赖，不传头文件路径）；
3. 当下游 `consumer/` 加载 `SysLabTargets.cmake` 时，`consumer` 自己的 CMake 进程里根本还不认识 `ZLIB::ZLIB` 这个名字！所以必须在加载 `SysLabTargets.cmake` 之前，由 `SysLabConfig.cmake` 调用 **`find_dependency(ZLIB)`**（它是对 `find_package` 的封装，会自动继承外层的 `REQUIRED` / `QUIET` 选项），先替下游把 `ZLIB::ZLIB` 名片建好。这样下游用户完全不需要打听 `SysLab` 内部用了什么库！

---

## 六、终极闭环：看独立工程 `consumer/` 有多清爽

辛苦做完上面五步铺垫，就是为了让使用者享受到极致的简单。现在打开完全独立的工程 [`consumer/CMakeLists.txt`](consumer/CMakeLists.txt) 全文：

```cmake
cmake_minimum_required(VERSION 3.16)
project(external_consumer VERSION 1.0.0 LANGUAGES C)

# 按 Config 模式查找已安装的 SysLab 包，要求主版本为 1 且版本 >= 1.3
find_package(SysLab 1.3 CONFIG REQUIRED)

add_executable(external_app
    main.c
)

# 外部消费端写法与 provider 内部一字不改：直接链接导入目标 syslab::codec！
target_link_libraries(external_app PRIVATE syslab::codec)
```

只有短短几行！没有一行 `target_include_directories`，没有手写 `syslab::core`，更没有手写 `-lz`。

当我们执行 `cmake -S consumer -B build-consumer -DCMAKE_PREFIX_PATH=/tmp/syslab-pkg` 时，后台自动完成了整套链条：

```mermaid
flowchart TD
    CMD["consumer 执行 find_package(SysLab 1.3 CONFIG REQUIRED)"] --> PFX["去 CMAKE_PREFIX_PATH (/tmp/syslab-pkg/lib/cmake/SysLab/) 查找"]
    PFX --> VER{"1. SysLabConfigVersion.cmake: 1.3.0 满足 1.3 吗?"}
    VER -->|"不兼容"| VERR["拒绝该包并报错"]
    VER -->|"兼容"| CFG["2. 运行 SysLabConfig.cmake"]
    CFG --> DEP["3. 执行 find_dependency(ZLIB) -> 建好 ZLIB::ZLIB 名片"]
    DEP --> TGT["4. 加载 SysLabTargets.cmake 与 SysLabTargets-debug.cmake -> 建好 syslab::core 与 syslab::codec 名片"]
    TGT --> LNK["5. target_link_libraries(external_app PRIVATE syslab::codec)"]
    LNK --> GCC["自动展开为: -I/tmp/syslab-pkg/include + libsyslab_codec.a + libsyslab_core.a + libz.so"]

    style CFG fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style TGT fill:#fef3c7,stroke:#d97706,color:#78350f
    style GCC fill:#dcfce7,stroke:#16a34a,color:#14532d
    style VERR fill:#fee2e2,stroke:#dc2626,color:#7f1d1d
```

把整个实验四个部分放在一张总览图里串起来回看，全链路一目了然：

```mermaid
flowchart TD
    subgraph S1["系统第三方库"]
        ZH["zlib.h + libz.so"]
    end
    subgraph S2["Provider 库开发工程"]
        FPZ["find_package(ZLIB) 获得 ZLIB::ZLIB"] --> BLD["编译 syslab_core 与 syslab_codec"]
        BLD --> EXP["cmake --install (复制文件 + EXPORT 导出)"]
    end
    subgraph S3["安装交付目录 /tmp/syslab-pkg"]
        IH["include/syslab/*.h"]
        IL["lib/libsyslab_*.a"]
        IC["lib/cmake/SysLab/*.cmake"]
    end
    subgraph S4["Consumer 独立应用工程"]
        FPS["find_package(SysLab 1.3 CONFIG)"] --> TLL["target_link_libraries(... syslab::codec)"]
        TLL --> OUT["生成 external_app"]
    end

    ZH --> FPZ
    EXP --> IH
    EXP --> IL
    EXP --> IC
    IC --> FPS
    IH --> OUT
    IL --> OUT
    ZH -.->|"由 find_dependency(ZLIB) 自动补齐链接"| OUT

    style FPZ fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style EXP fill:#fef3c7,stroke:#d97706,color:#78350f
    style FPS fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style OUT fill:#dcfce7,stroke:#16a34a,color:#14532d
```

---

## 七、在容器里动手验证全部 4 个场景

进入本实验目录：

```bash
cd labs/01-build-systems/09-cmake-deps-and-install
```

### 场景 1：按 6 步完整跑通“编译 `provider` → 安装打包 → 独立构建 `consumer`”

```bash
# 第 1 步：配置 provider（留意输出中的 -- Found ZLIB: .../libz.so）
cmake -S provider -B build-provider -G Ninja

# 第 2 步：编译 provider 并运行内部示例
cmake --build build-provider
./build-provider/app/provider_demo

# 第 3 步：安装到临时目录 /tmp/syslab-pkg，并查看安装出来的全部文件
cmake --install build-provider --prefix /tmp/syslab-pkg
find /tmp/syslab-pkg | sort
```

此时亲手打开 CMake 自动生成的 `SysLabTargets.cmake` 核对关键行：

```bash
grep -n -E 'add_library|INTERFACE_INCLUDE_DIRECTORIES|INTERFACE_LINK_LIBRARIES' \
    /tmp/syslab-pkg/lib/cmake/SysLab/SysLabTargets.cmake
```

实测输出：

```cmake
54:add_library(syslab::core STATIC IMPORTED)
58:  INTERFACE_INCLUDE_DIRECTORIES "${_IMPORT_PREFIX}/include"
62:add_library(syslab::codec STATIC IMPORTED)
65:  INTERFACE_INCLUDE_DIRECTORIES "${_IMPORT_PREFIX}/include"
66:  INTERFACE_LINK_LIBRARIES "syslab::core;\$<LINK_ONLY:ZLIB::ZLIB>"
```

亲眼确认三件事：① 生成的正是 `IMPORTED` 导入目标 `syslab::core` 和 `syslab::codec`；② 头文件路径是可重定位的 `${_IMPORT_PREFIX}/include`，完全没有泄露 `/home/debug-learning-lab/...` 源码路径；③ `ZLIB::ZLIB` 被包在 `$<LINK_ONLY:...>` 中，只参与链接不污染头文件。

接着继续跑第 4 ~ 6 步，构建完全独立的 `consumer/`：

```bash
# 第 4 步：配置独立工程 consumer，用 -DCMAKE_PREFIX_PATH 指明安装目录
cmake -S consumer -B build-consumer -G Ninja -DCMAKE_PREFIX_PATH=/tmp/syslab-pkg

# 第 5 步：带 -v 编译，亲眼看看展开后的真实 cc 命令！
cmake --build build-consumer -v

# 第 6 步：运行编译出的外部程序
./build-consumer/external_app
```

看第 5 步 `-v` 打印出的真实命令——跟我们在第二节手工推导的 `gcc` 命令分毫不差，全部由 CMake 自动拼好：

```text
[1/2] /usr/bin/cc -isystem /tmp/syslab-pkg/include ... -c .../consumer/main.c
[2/2] : && /usr/bin/cc CMakeFiles/external_app.dir/main.c.o -o external_app \
        /tmp/syslab-pkg/lib/libsyslab_codec.a \
        /tmp/syslab-pkg/lib/libsyslab_core.a \
        /usr/lib/x86_64-linux-gnu/libz.so && :
```

（注：CMake 对外部导入目标的头文件默认使用 `-isystem` 代替 `-I`，作用同样是添加头文件搜索目录，同时告诉编译器“这是第三方库头文件，不要对它里面的代码报多余警告”。）

第 6 步运行输出：

```text
[consumer-app] SysLab Core 1.3
[codec] compressed payload with system zlib
Original size   : 63 bytes
Compressed size : 68 bytes
ZLIB CRC-32     : 0xb31528ca
Roundtrip match : YES
```

---

### 场景 2：体验 `PkgConfig` 查找模式（`-DSYSLAB_USE_PKGCONFIG=ON`）

先在终端用命令行工具 `pkg-config` 看看系统里的 `zlib.pc`：

```bash
pkg-config --cflags --libs zlib
cat /usr/lib/x86_64-linux-gnu/pkgconfig/zlib.pc
```

然后打开 `-DSYSLAB_USE_PKGCONFIG=ON` 重新配置安装 `provider` 并编译 `consumer`：

```bash
cmake -S provider -B build-provider-pc -G Ninja -DSYSLAB_USE_PKGCONFIG=ON
cmake --build build-provider-pc
cmake --install build-provider-pc --prefix /tmp/syslab-pkg-pc

cmake -S consumer -B build-consumer-pc -G Ninja -DCMAKE_PREFIX_PATH=/tmp/syslab-pkg-pc
cmake --build build-consumer-pc
./build-consumer-pc/external_app
```

配置日志会出现 `-- Found PkgConfig: /usr/bin/pkg-config` 和 `-- Found zlib, version 1.2.11`，说明已切换为通过 `.pc` 文件生成 `PkgConfig::ZLIB_PC` 名片，下游 `consumer` 代码一字不改照常运行。

---

### 场景 3：一键切换动态库 `.so`（`-DBUILD_SHARED_LIBS=ON`）

```bash
cmake -S provider -B build-provider-shared -G Ninja -DBUILD_SHARED_LIBS=ON
cmake --build build-provider-shared -v | grep -E 'core\.c|-shared'
cmake --install build-provider-shared --prefix /tmp/syslab-pkg-shared

cmake -S consumer -B build-consumer-shared -G Ninja -DCMAKE_PREFIX_PATH=/tmp/syslab-pkg-shared
cmake --build build-consumer-shared
ldd build-consumer-shared/external_app | grep -E 'syslab|libz'
./build-consumer-shared/external_app
```

实测可以看到：CMake 自动加上了 `-fPIC` 与 `-shared`，安装目录里变成了 `libsyslab_core.so` 和 `libsyslab_codec.so`，`ldd` 直接解析到 `/tmp/syslab-pkg-shared/lib/` 下的两个动态库并顺利运行。

---

### 场景 4：复现漏传 `CMAKE_PREFIX_PATH` 的经典报错，并清理环境

```bash
# 不传 -DCMAKE_PREFIX_PATH 直接配置 consumer，观察真实报错提示
cmake -S consumer -B build-consumer-fail -G Ninja || true

# 实验结束，清理全部临时目录
rm -rf build-* /tmp/syslab-pkg /tmp/syslab-pkg-pc /tmp/syslab-pkg-shared
```

报错信息会清晰告诉你找不到 `SysLabConfig.cmake`，并提示：`Add the installation prefix of "SysLab" to CMAKE_PREFIX_PATH or set "SysLab_DIR" to a directory containing one of the above files.`——以后再遇到这个报错，一眼就能秒定位！

---

## 八、重点分层指南与当前工程边界

### 8.1 第一次学按这三层抓重点，不用死记全部样板

| 掌握层次                                     | 包含内容                                                                                                                                                                                                                 | 要求                                                                           |
| -------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------ |
| **第一层：必须熟练掌握（日常天天用）** | `find_package()`、`IMPORTED` 导入目标名片概念、`-DCMAKE_PREFIX_PATH` 与 `CMAKE_MODULE_PATH` 的区别、`cmake --install --prefix`、静态库传递依赖原理                                                             | 不查文档就能写出来、能秒排找不到库的报错                                       |
| **第二层：理解原理并能看懂修改**       | Module 模式（`FindXXX.cmake`）vs Config 模式（`XXXConfig.cmake` + `XXXTargets.cmake`）vs `PkgConfig`、`$<BUILD_INTERFACE>` / `$<INSTALL_INTERFACE>`、`EXPORT_NAME` 与 `NAMESPACE`、`find_dependency()` | 拿到芯片原厂 SDK 或开源项目能看懂它的接入方式，能照着写出 `FindRKDemo.cmake` |
| **第三层：自己发布库时再查模板即可**   | `configure_package_config_file()`、`write_basic_package_version_file()`、`@PACKAGE_INIT@` 样板代码                                                                                                                 | 知道它们在生成哪两个文件即可，无需死记硬背函数参数                             |

### 8.2 当前这版工程的边界

| 工程能力                                                                                                                                                      | 当前状态              |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------- |
| 接入各类外部第三方库（Module / Config / PkgConfig / 自写 `Find*.cmake`）                                                                                    | ✅ 已支持             |
| `BUILD_SHARED_LIBS` 切换静态/动态库、`cmake --install` 与 `install(EXPORT)` 完整打包交付                                                                | ✅ 已支持             |
| **面向嵌入式 ARM64 开发板的 CMake 交叉编译（Toolchain 工具链文件与 Sysroot 搜索隔离，防止误把宿主机 x86 的 `/usr/lib/libz.so` 链接进 ARM64 程序！）** | ❌ **尚未支持** |
| **用 `CMakePresets.json` 把 Debug / Release / ASan / ARM64 四套冗长的命令行 `-D` 参数固化成一键预设**                                               | ❌ **尚未支持** |

下一节（也是整个 `01-build-systems` 模块的收官实验）我们就把这两个问题彻底拿下。

---

## 九、本节速查与练习

### 常用命令与语法速查

| 命令 / 变量                                                           | 作用                                                                |
| --------------------------------------------------------------------- | ------------------------------------------------------------------- |
| `add_library(ns::lib UNKNOWN IMPORTED)`                             | 为磁盘上已编好的外部库创建 `IMPORTED` 导入目标名片                |
| `find_package(Pkg REQUIRED)`                                        | 查找外部库（默认先找 `FindPkg.cmake`，再找 `PkgConfig.cmake`）  |
| `find_package(Pkg 1.3 CONFIG REQUIRED)`                             | 强制按 Config 模式查找库作者提供的配置文件并校验版本                |
| `pkg_check_modules(PREF REQUIRED IMPORTED_TARGET xxx)`              | 调用 `pkg-config` 读取 `xxx.pc` 并生成 `PkgConfig::PREF` 名片 |
| `CMAKE_MODULE_PATH`                                                 | 告诉 CMake 去哪个目录找工程自己编写的 `FindXXX.cmake` 脚本        |
| `CMAKE_PREFIX_PATH`                                                 | 告诉 CMake 第三方库安装在哪个前缀目录（如 `/tmp/syslab-pkg`）     |
| `$<BUILD_INTERFACE:...>` / `$<INSTALL_INTERFACE:...>`             | 分别指定“仓库内编译时”和“安装导出后”使用的路径                  |
| `set_target_properties(t PROPERTIES EXPORT_NAME n)`                 | 指定导出名，配合 `NAMESPACE ns::` 拼出 `ns::n`                  |
| `install(TARGETS ... EXPORT Set ...)` + `install(EXPORT Set ...)` | 安装库文件并自动生成 `*Targets.cmake` 导入目标清单                |
| `find_dependency(Pkg)`                                              | 在 `*Config.cmake.in` 中替下游自动查找本库依赖的第三方库          |
| `cmake --install <build_dir> --prefix <dir>`                        | 将构建好的产物与配置文件安装到指定交付目录                          |

### 动手试试看

1. **测试版本兼容拦截**：先按场景 1 安装 `1.3.0` 版本的 `SysLab` 到 `/tmp/syslab-pkg`，然后把 `consumer/CMakeLists.txt` 里的 `find_package(SysLab 1.3 CONFIG REQUIRED)` 分别改成 `1.2`（低版本请求，应通过）、`1.4`（高于已装版本，应报错）和 `2.0`（跨主版本，被 `SameMajorVersion` 拦截报错），亲眼观察 `SysLabConfigVersion.cmake` 的作用（测完改回 `1.3`）。
2. **验证安装包可任意搬移**：把 `/tmp/syslab-pkg` 整个文件夹改名移动到 `/tmp/moved-sdk`（模拟发到了别人电脑的不同目录），然后用 `-DCMAKE_PREFIX_PATH=/tmp/moved-sdk` 重新配置编译 `consumer/`，验证 `${_IMPORT_PREFIX}` 没有任何硬编码路径残留。
3. **验证为什么不能删 `find_dependency(ZLIB)`**：临时注释掉 `provider/cmake/SysLabConfig.cmake.in` 里的 `find_dependency(ZLIB)`，重新安装静态库版 `provider` 后再去配置 `consumer/`，亲眼看看报错信息是不是抱怨找不到 `ZLIB::ZLIB`（测完恢复）。

### 常见报错排查

| 报错信息                                                                                                           | 原因                                                                                   | 解决方法                                                                                             |
| ------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------- |
| `Could not find a package configuration file provided by "SysLab"`                                               | 库装在非系统目录，未向 `consumer` 传安装前缀                                         | 配置时加上 `-DCMAKE_PREFIX_PATH=/tmp/syslab-pkg`                                                   |
| `Target "external_app" links to target "syslab::codec" but the target was not found`                             | `provider` 忘了设置 `EXPORT_NAME codec`，导致导出名拼成了 `syslab::syslab_codec` | 在库上补齐 `set_target_properties(syslab_codec PROPERTIES EXPORT_NAME codec)`                      |
| `INTERFACE_INCLUDE_DIRECTORIES property contains path which is prefixed in the source directory`                 | 导出目标的 `target_include_directories` 直接写了源码路径                             | 拆成 `$<BUILD_INTERFACE:...>` 与 `$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>`              |
| `Target "syslab::codec" links to target "ZLIB::ZLIB" but the target was not found`（在 `consumer` 配置期报错） | `SysLabConfig.cmake.in` 漏写了 `find_dependency(ZLIB)`                             | 在 `include(.../SysLabTargets.cmake)` 之前补上 `find_dependency(ZLIB)`                           |
| `error while loading shared libraries: libsyslab_core.so: cannot open shared object file`                        | 动态库安装到非系统目录且未配置安装期 `RPATH`                                         | 设置 `CMAKE_INSTALL_RPATH "$ORIGIN:$ORIGIN/../${CMAKE_INSTALL_LIBDIR}"` 或配置 `LD_LIBRARY_PATH` |

---

## 下一步

继续进入本模块收官实验 —— **实验 10（ARM64 交叉编译 Toolchain 与 `CMakePresets.json`）**，打通嵌入式交叉编译的 Sysroot 搜索隔离与一键多配置预设管理。
