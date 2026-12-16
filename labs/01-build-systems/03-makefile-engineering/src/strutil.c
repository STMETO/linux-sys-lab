#include "lab_utils.h"

size_t str_to_upper(char *s) {
    size_t count = 0;
    if (!s) {
        return 0;
    }

    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] >= 'a' && s[i] <= 'z') {
            s[i] = (char)(s[i] - ('a' - 'A'));
            count++;
        }
    }
    return count;
}
