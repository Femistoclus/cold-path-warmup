#define _POSIX_C_SOURCE 200809L
#include "workload.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct node {
    struct node *next;
    uint64_t weight;
} node;

static unsigned char *arena;
static node *first;

static uint64_t traverse(uint64_t operations)
{
    const node *current = first;
    uint64_t total = 0;
    for (uint64_t i = 0; i < operations; ++i) {
        total += current->weight;
        current = current->next;
    }
    return total;
}

static void release(void)
{
    free(arena);
}

static uint32_t random_word(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static node *entry(uint32_t i, size_t stride, bool sparse)
{
    /* Rotate offsets within pages to avoid placing every node at offset zero. */
    size_t offset = (size_t)i * stride;
    if (sparse) {
        offset += (i % (stride / 256)) * 256;
    }
    return (node *)(arena + offset);
}

workload data_workload(const char *name, bool wide)
{
    static const size_t size_kib[][2] = {{16, 1024}, {1024, 16384}, {16384, 65536}};
    static const size_t bdx_kib[][2] = {{16, 128}, {128, 1024}, {16384, 65536}};
    const char *profile = getenv("COLDPATH_CACHE_PROFILE");
    const size_t (*sizes)[2] = size_kib;
    if (profile && *profile) {
        if (strcmp(profile, "bdx") != 0) {
            fputs("Unknown COLDPATH_CACHE_PROFILE\n", stderr);
            exit(EXIT_FAILURE);
        }
        sizes = bdx_kib;
    }
    const long page = sysconf(_SC_PAGESIZE);
    if (page < 256 || page % 256 != 0) {
        fputs("Unsupported base page size\n", stderr);
        exit(EXIT_FAILURE);
    }
    const bool pages = strcmp(name, "pages") == 0;
    const bool sparse = pages && wide;
    const unsigned level = strcmp(name, "data-large") == 0 ? 2 : strcmp(name, "data-medium") == 0 ? 1 : 0;
    const size_t stride = pages ? (wide ? (size_t)page : 256) : sizeof(node);
    const uint32_t count = pages ? 2048 : (uint32_t)(sizes[level][wide] * 1024 / sizeof(node));
    const size_t bytes = count * stride;
    void *storage = NULL;
    if (posix_memalign(&storage, (size_t)page, bytes) != 0) {
        fputs("Data allocation failed\n", stderr);
        exit(EXIT_FAILURE);
    }
    arena = storage;
    uint32_t *order = malloc((size_t)count * sizeof(*order));
    if (!order) {
        perror("malloc");
        exit(EXIT_FAILURE);
    }
    for (uint32_t i = 0; i < count; ++i) {
        order[i] = i;
    }
    uint32_t state = 1717;
    for (uint32_t i = count - 1; i > 0; --i) {
        const uint32_t j = random_word(&state) % (i + 1);
        const uint32_t saved = order[i];
        order[i] = order[j];
        order[j] = saved;
    }
    for (uint32_t i = 0; i < count; ++i) {
        node *current = entry(order[i], stride, sparse);
        current->next = entry(order[(i + 1) % count], stride, sparse);
        current->weight = 1;
    }
    first = entry(order[0], stride, sparse);
    free(order);
    return (workload){traverse, count, 1u << 20, bytes, release, 0};
}
