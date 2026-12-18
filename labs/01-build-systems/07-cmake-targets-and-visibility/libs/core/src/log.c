#include "core.h"
#include <stdio.h> /* printf */

void core_log(const char *tag, const char *msg) {
    printf("[%s] %s\n", tag, msg);
}
