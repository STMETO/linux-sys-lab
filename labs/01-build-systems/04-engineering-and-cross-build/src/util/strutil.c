#include "lab_utils.h"

size_t str_to_upper(char *s) {
    size_t changed = 0;
    if (!s) {
        return 0;
    }

    /* 遍历字符串直到末尾的 '\0' 结束符，将 'a'~'z' 转为 'A'~'Z' */
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] >= 'a' && s[i] <= 'z') {
            s[i] = (char)(s[i] - ('a' - 'A'));
            changed++;
        }
    }
    return changed;
}
