#include "workload.h"

#include <stddef.h>
#include <string.h>

enum { PatternSize = 16384 };
static unsigned char classes[PatternSize];
static batch_fn targets[] = {first_value, second_value};

static uint64_t direct(uint64_t operations)
{
    uint64_t total = 0;
    for (uint64_t i = 0; i < operations; ++i) {
        if (classes[i % PatternSize] == 0) {
            total += first_value(i);
        } else {
            total += second_value(i);
        }
    }
    return total;
}

static uint64_t indirect(uint64_t operations)
{
    uint64_t total = 0;
    for (uint64_t i = 0; i < operations; ++i) {
        total += targets[classes[i % PatternSize]](i);
    }
    return total;
}

workload branch_workload(const char *name, bool wide)
{
    /* Both arms execute each leaf equally often. Only class order varies. */
    for (unsigned i = 0; i < PatternSize; ++i) {
        classes[i] = (unsigned char)((i / 32) % 2);
    }
    if (wide) {
        uint32_t state = 7757;
        for (unsigned i = PatternSize - 1; i > 0; --i) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            const unsigned j = state % (i + 1);
            const unsigned char saved = classes[i];
            classes[i] = classes[j];
            classes[j] = saved;
        }
    }
    batch_fn fn = strcmp(name, "direction") == 0 ? direct : indirect;
    return (workload){fn, PatternSize * 8u, PatternSize * 256u, 0, NULL, 0};
}
