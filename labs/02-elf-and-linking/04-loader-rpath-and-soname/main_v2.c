#include "codec_v2.h"
#include <stdio.h>

int main(void)
{
    printf("[v2 app] library : %s\n", codec_version());
    printf("[v2 app] encode(7, 9) = %d\n", codec_encode(7, 9));
    return 0;
}
