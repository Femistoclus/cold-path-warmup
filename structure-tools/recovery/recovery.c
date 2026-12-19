#ifdef __linux__
#define _POSIX_C_SOURCE 200809L
#endif
#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

uint64_t sum_words(const uint32_t *data, size_t count);

enum {
    TargetWords = 96 * 1024 / sizeof(uint32_t),
    ChunkWords = 8 * 1024 / sizeof(uint32_t),
    Chunks = 512,
    Calls = 8,
    Modes = 4,
    Comparisons = 2
};

enum mode { First, Eighth, Batch, Split };
static const char *const modes[] = {"first", "eighth", "batch8", "split8"};

struct sample {
    unsigned pair, mode, ab, arm, position;
    uint64_t work_ns, gap_ns, elapsed_ns, checksum;
};

#ifdef CLOCK_MONOTONIC_RAW
#define BATCH_CLOCK CLOCK_MONOTONIC_RAW
#define CLOCK_LABEL "CLOCK_MONOTONIC_RAW"
#else
#define BATCH_CLOCK CLOCK_MONOTONIC
#define CLOCK_LABEL "CLOCK_MONOTONIC"
#endif

static uint64_t now_ns(void)
{
    struct timespec t;
    if (clock_gettime(BATCH_CLOCK, &t)) {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }
    return (uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec;
}

static unsigned number(const char *arg, unsigned min, unsigned limit)
{
    char *end;
    errno = 0;
    unsigned long n = strtoul(arg, &end, 10);
    if (errno || end == arg || *end || n < min || n > limit) {
        fprintf(stderr, "expected an integer from %u through %u\n", min, limit);
        exit(EXIT_FAILURE);
    }
    return (unsigned)n;
}

static struct sample measure(const uint32_t *target, const uint32_t *background,
                             unsigned mode, unsigned ab, unsigned arm, unsigned gap_us)
{
    uint64_t checksum = 0;
    for (unsigned j = 0; j < Calls; ++j)
        checksum += sum_words(target, TargetWords);

    const uint64_t gap_start = now_ns();
    for (unsigned j = 0; j < Chunks; ++j) {
        size_t offset = (ab && arm) ? (size_t)j * ChunkWords : 0;
        checksum += sum_words(background + offset, ChunkWords);
    }
    const uint64_t work_end = now_ns();
    uint64_t gap_end = work_end;
    const uint64_t deadline = gap_start + (uint64_t)gap_us * 1000;
    while (gap_end < deadline)
        gap_end = now_ns();

    if (mode == Eighth)
        for (unsigned j = 1; j < Calls; ++j)
            checksum += sum_words(target, TargetWords);

    unsigned n = (mode == Batch || mode == Split) ? Calls : 1;
    const uint64_t start = now_ns();
    for (unsigned j = 0; j < n; ++j) {
        if (mode == Split)
            (void)now_ns();
        checksum += sum_words(target, TargetWords);
        if (mode == Split)
            (void)now_ns();
    }
    uint64_t elapsed = now_ns() - start;
    return (struct sample){.mode = mode, .ab = ab, .arm = arm,
        .work_ns = work_end - gap_start, .gap_ns = gap_end - gap_start, .elapsed_ns = elapsed, .checksum = checksum};
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: recovery PAIRS SEED GAP_US\n");
        return EXIT_FAILURE;
    }
    unsigned pairs = number(argv[1], 1, 10000), seed = number(argv[2], 1, 100000);
    unsigned gap_us = number(argv[3], 0, 100000);
    struct timespec resolution;
    if (clock_getres(BATCH_CLOCK, &resolution)) {
        perror("clock_getres");
        return EXIT_FAILURE;
    }
    fprintf(stderr, "%s %" PRIu64 "\n", CLOCK_LABEL,
            (uint64_t)resolution.tv_sec * 1000000000 + (uint64_t)resolution.tv_nsec);
    uint32_t *target = malloc(TargetWords * sizeof(*target));
    uint32_t *background = malloc((size_t)Chunks * ChunkWords * sizeof(*background));
    struct sample *rows = calloc((size_t)pairs * Modes * Comparisons * 2, sizeof(*rows));
    if (!target || !background || !rows) {
        perror("allocation");
        return EXIT_FAILURE;
    }
    for (size_t j = 0; j < TargetWords; ++j)
        target[j] = (uint32_t)(j * 17u + 1u);
    for (size_t j = 0; j < (size_t)Chunks * ChunkWords; ++j)
        background[j] = (uint32_t)((j % ChunkWords) * 13u + 3u);

    /* Rotate pairs of treatments across slots and reverse the within-pair order. */
    size_t used = 0;
    for (unsigned pair = 0; pair <= pairs; ++pair) {
        for (unsigned slot = 0; slot < Modes * Comparisons; ++slot) {
            unsigned cell = (slot + pair + seed) % (Modes * Comparisons);
            unsigned mode = cell / Comparisons, ab = cell % Comparisons;
            uint64_t first_checksum = 0;
            for (unsigned position = 0; position < 2; ++position) {
                unsigned arm = (position + pair + cell + seed) % 2;
                struct sample s = measure(target, background, mode, ab, arm, gap_us);
                if (position && first_checksum != s.checksum) {
                    fputs("paired checksums differ\n", stderr);
                    return EXIT_FAILURE;
                }
                first_checksum = s.checksum;
                if (pair) {
                    s.pair = pair;
                    s.position = position;
                    rows[used++] = s;
                }
            }
        }
    }
    puts("seed,pair,comparison,mode,arm,position,work_ns,gap_ns,elapsed_ns,checksum");
    for (size_t j = 0; j < used; ++j) {
        const struct sample *s = &rows[j];
        printf("%u,%u,%s,%s,%u,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n",
               seed, s->pair, s->ab ? "AB" : "AA", modes[s->mode], s->arm, s->position,
               s->work_ns, s->gap_ns, s->elapsed_ns, s->checksum);
    }
    free(rows);
    free(background);
    free(target);
    return 0;
}
