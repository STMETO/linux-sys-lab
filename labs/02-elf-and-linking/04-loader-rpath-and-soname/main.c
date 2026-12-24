#include "codec.h"
#include <stdio.h>

int main(void)
{
    printf("[v1 app] library : %s\n", codec_version());
    printf("[v1 app] encode(7) = %d\n", codec_encode(7));
    return 0;
}
