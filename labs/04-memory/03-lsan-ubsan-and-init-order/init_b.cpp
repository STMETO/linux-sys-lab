/* 通过运行期函数返回值进行动态初始化（模拟真实工程中读取配置或调用工厂函数） */
__attribute__((noinline))
static int fetch_default_port()
{
    return 8080;
}

int g_base_port = fetch_default_port();
