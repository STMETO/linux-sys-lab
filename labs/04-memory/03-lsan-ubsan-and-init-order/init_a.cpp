#include <cstdio>

/* 声明定义在另一个编译单元 init_b.cpp 中的全局基础端口 */
extern int g_base_port;

/* 缺陷：C++ 标准未规定不同 .cpp 文件间全局变量的动态初始化先后顺序！
 * 若 init_a.cpp 先初始化，此时 g_base_port 尚未执行动态初始化，读到的是 0 而不是 8080 */
int g_service_port = g_base_port + 1;

int main()
{
    std::printf("[cpp-init] g_base_port=%d, g_service_port=%d\n",
                g_base_port, g_service_port);
    return 0;
}
