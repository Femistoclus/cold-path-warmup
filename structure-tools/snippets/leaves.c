#include "workload.h"

/* Separate translation unit, no LTO: direct and indirect targets stay callable. */
uint64_t first_value(uint64_t index)
{
    return index * UINT64_C(5) + 1;
}

uint64_t second_value(uint64_t index)
{
    return index * UINT64_C(5) - 1;
}
