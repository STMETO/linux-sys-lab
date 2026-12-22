#include <cstdio>

#ifdef USE_EXTERN_C
/* 告诉 C++ 编译器：括号内的声明按 C 语言的裸符号名规则（不做 Name Mangling） */
extern "C" {
#include "calc.h"
}
#else
/* 未加 extern "C"：C++ 编译器会对 compute(int) 做名字修饰，生成 _Z7computei */
#include "calc.h"
#endif

int main()
{
    int ans = compute(7);
    std::printf("[C++] board=%s factor=%d compute(7)=%d\n",
                board_name(), global_factor, ans);
    return 0;
}
