# 构建单元测试可执行程序（同样通过 syslab::codec 继承头文件、警告和 ASan 开关）
add_executable(test_codec
    test_codec.c
)
target_link_libraries(test_codec PRIVATE syslab::codec)

# 测试 1：直接运行单元测试程序，退出码为 0 即通过
add_test(
    NAME    unit_codec
    COMMAND test_codec
)

# 测试 2：把主程序 demo_app 当成集成测试运行，并用正则校验标准输出是否包含预期协议帧
add_test(
    NAME    cli_demo_app
    COMMAND demo_app
)
set_tests_properties(cli_demo_app PROPERTIES
    PASS_REGULAR_EXPRESSION "PAYLOAD:sensor-ok\\|CRC=1c1010cf"
)
