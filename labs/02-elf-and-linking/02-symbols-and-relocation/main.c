#include "calc.h"
#include <stdio.h>

int main(void)
{
    int ans = compute(7);
    printf("board=%s factor=%d compute(7)=%d\n",
           board_name(), global_factor, ans);
    return 0;
}
