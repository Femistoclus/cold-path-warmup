#include <stddef.h>
#include <stdint.h>

/* Separate translation unit, compiled without LTO so repeated calls still read the array. */
uint64_t sum_words(const uint32_t *data, size_t count)
{
    uint64_t sum = 0;
    for (size_t i = 0; i < count; ++i)
        sum += data[i];
    return sum;
}
