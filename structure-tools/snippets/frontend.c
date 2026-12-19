#include "workload.h"

#include <stddef.h>

/* Two code shapes for exactly the same recurrence. Check the installed compiler's output. */
#define STEP(x) do { (x) ^= (x) >> 13; (x) += 17; (x) ^= (x) << 7; } while (0)
#define TWICE(x) x x
#define FOUR(x) TWICE(x) TWICE(x)
#define SIXTEEN(x) FOUR(x) FOUR(x) FOUR(x) FOUR(x)
#define CHUNK(x) SIXTEEN(SIXTEEN(SIXTEEN(STEP(x);)))

enum { StepsPerChunk = 4096 };

static uint64_t compact_batch(uint64_t operations)
{
    uint64_t x = 177;
    for (uint64_t i = 0; i < operations; ++i) {
        STEP(x);
    }
    return x;
}

static uint64_t wide_batch(uint64_t operations)
{
    uint64_t x = 177;
    for (uint64_t i = 0; i < operations / StepsPerChunk; ++i) {
        CHUNK(x)
    }
    return x;
}

workload frontend_workload(bool wide)
{
    return (workload){wide ? wide_batch : compact_batch,
                      StepsPerChunk * 32u, StepsPerChunk * 1024u, 0, NULL, 0};
}
