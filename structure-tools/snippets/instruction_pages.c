#include "workload.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* Generate the same 128 small dispatch targets for both layouts. */
#define EIGHT(M, g) M(g, 0) M(g, 1) M(g, 2) M(g, 3) M(g, 4) M(g, 5) M(g, 6) M(g, 7)
#define TARGETS(M) EIGHT(M, 0) EIGHT(M, 1) EIGHT(M, 2) EIGHT(M, 3) \
                   EIGHT(M, 4) EIGHT(M, 5) EIGHT(M, 6) EIGHT(M, 7) \
                   EIGHT(M, 8) EIGHT(M, 9) EIGHT(M, 10) EIGHT(M, 11) \
                   EIGHT(M, 12) EIGHT(M, 13) EIGHT(M, 14) EIGHT(M, 15)

#define BODY(g, i) { return (x ^ (8u * g + i)) * UINT64_C(5) + 1; }
#define COMPACT(g, i) static __attribute__((noinline)) uint64_t c_##g##_##i(uint64_t x) BODY(g, i)
#define SPREAD(g, i) static __attribute__((noinline, aligned(DEMO_PAGE_BYTES))) \
                     uint64_t s_##g##_##i(uint64_t x) BODY(g, i)
TARGETS(COMPACT)
TARGETS(SPREAD)

#define COMPACT_PTR(g, i) c_##g##_##i,
#define SPREAD_PTR(g, i) s_##g##_##i,
static batch_fn const compact_targets[] = {TARGETS(COMPACT_PTR)};
static batch_fn const spread_targets[] = {TARGETS(SPREAD_PTR)};
enum { TargetCount = sizeof(compact_targets) / sizeof(*compact_targets) };
static batch_fn const *selected;

static uint64_t dispatch(uint64_t operations)
{
    uint64_t x = 25;
    for (uint64_t i = 0; i < operations; ++i) {
        x = selected[(i * 17) % TargetCount](x);
    }
    return x;
}

workload instruction_pages_workload(bool wide)
{
    const long page = sysconf(_SC_PAGESIZE);
    if (page != DEMO_PAGE_BYTES) {
        fputs("Rebuild on the measurement host to match its page size\n", stderr);
        exit(EXIT_FAILURE);
    }
    selected = wide ? spread_targets : compact_targets;
    uintptr_t seen[TargetCount];
    unsigned pages = 0;
    for (unsigned i = 0; i < TargetCount; ++i) {
        const uintptr_t number = (uintptr_t)selected[i] / (uintptr_t)page;
        unsigned j = 0;
        while (j < pages && seen[j] != number) {
            ++j;
        }
        if (j == pages) {
            seen[pages++] = number;
        }
    }
    if ((wide && pages != TargetCount) || (!wide && pages == TargetCount)) {
        fputs("Compiler/linker did not preserve requested code layouts\n", stderr);
        exit(EXIT_FAILURE);
    }
    return (workload){dispatch, TargetCount * 64u, 1u << 20, 0, NULL, pages};
}
