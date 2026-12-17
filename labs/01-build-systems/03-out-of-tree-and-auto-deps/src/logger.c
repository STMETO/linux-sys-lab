#include "logger.h"
#include <stdio.h> /* printf */

void log_stage(const char *msg) {
    printf("[STAGE] %s\n", msg);
}
