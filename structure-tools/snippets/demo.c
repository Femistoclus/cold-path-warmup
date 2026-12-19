#define _POSIX_C_SOURCE 200809L
#include "workload.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __linux__
#include "../linux/perf-region.h"
#endif

static uint64_t now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static int compare_samples(const void *left, const void *right)
{
    const uint64_t a = *(const uint64_t *)left;
    const uint64_t b = *(const uint64_t *)right;
    return (a > b) - (a < b);
}

int main(int argc, char **argv)
{
    if (argc != 3 || (strcmp(argv[2], "compact") && strcmp(argv[2], "wide"))) {
        fputs("Usage: structure-demo CASE compact|wide\n", stderr);
        return EXIT_FAILURE;
    }
    const bool wide = strcmp(argv[2], "wide") == 0;
    const char *name = argv[1];
#ifdef __linux__
    const perf_region region = perf_region_open();
#endif
    workload w;
    if (!strcmp(name, "frontend")) {
        w = frontend_workload(wide);
    } else if (!strcmp(name, "instruction-pages")) {
        w = instruction_pages_workload(wide);
    } else if (!strcmp(name, "direction") || !strcmp(name, "indirect")) {
        w = branch_workload(name, wide);
    } else if (!strcmp(name, "data-small") || !strcmp(name, "data-medium") ||
               !strcmp(name, "data-large") || !strcmp(name, "pages")) {
        w = data_workload(name, wide);
    } else {
        fprintf(stderr, "Unknown case: %s\n", name);
        return EXIT_FAILURE;
    }

    uint64_t timer[501];
    for (size_t i = 0; i < sizeof(timer) / sizeof(*timer); ++i) {
        const uint64_t start = now_ns();
        timer[i] = now_ns() - start;
    }
    qsort(timer, 501, sizeof(*timer), compare_samples);
    const uint64_t prepared = w.run(w.warmup_operations);
#ifdef __linux__
    perf_region_send(&region, "enable\n");
#endif
    const uint64_t start = now_ns();
    const uint64_t result = w.run(w.measured_operations);
    const uint64_t elapsed = now_ns() - start;
#ifdef __linux__
    perf_region_send(&region, "disable\n");
    perf_region_close(&region);
#endif
    if (w.release) {
        w.release();
    }
    printf("%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u\n",
           w.measured_operations, elapsed, result, w.footprint_bytes, timer[250], timer[495], prepared, w.code_entry_pages);
    return EXIT_SUCCESS;
}
