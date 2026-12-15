#include <stdio.h>

/*
 * Sensor reading statistics:
 *   Negative readings (e.g. -1) indicate sensor glitches and must be skipped.
 *   Valid readings are >= 0 (note: 0 is a valid reading).
 *   Example: {80, -1, 100, 0, -1, 60} -> valid {80, 100, 0, 60} -> average = 60.
 */

static int filter_valid(const int *raw, int n, int *out) {
    int count = 0;
    for (int i = 0; i < n; i++) {
        if (raw[i] > 0) {
            out[count++] = raw[i];
        }
    }
    return count;
}

static int calc_average(const int *raw, int raw_n) {
    int valid[32];
    int valid_n = filter_valid(raw, raw_n, valid);

    int sum = 0;
    for (int i = 0; i < valid_n; i++) {
        sum += valid[i];
    }

    return sum / raw_n;
}

int main(void) {
    int readings[] = {80, -1, 100, 0, -1, 60};
    int n = (int)(sizeof(readings) / sizeof(readings[0]));

    int avg = calc_average(readings, n);
    printf("Input count    : %d\n", n);
    printf("Expected avg   : 60 (valid values: 80, 100, 0, 60)\n");
    printf("Calculated avg : %d\n", avg);

    if (avg != 60) {
        printf("RESULT: MISMATCH!\n");
        return 1;
    }

    printf("RESULT: PASS!\n");
    return 0;
}
