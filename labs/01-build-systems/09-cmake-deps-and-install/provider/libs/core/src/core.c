#include "syslab/core.h"
#include <stdio.h>

void syslab_log(const char *tag, const char *msg) {
    printf("[%s] %s\n", tag, msg);
}

const char *syslab_core_banner(void) {
    return "SysLab Core 1.3";
}
