#include "format.h"
#include <stdio.h> /* printf */

void print_result(const char *op, int a, int b, int result) {
    printf("[CALC] %d %s %d = %d\n", a, op, b, result);
}
