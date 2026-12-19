#ifndef STRUCTURE_WORKLOAD_H
#define STRUCTURE_WORKLOAD_H

#include <stdbool.h>
#include <stdint.h>

typedef uint64_t (*batch_fn)(uint64_t operations);

typedef struct {
    batch_fn run;
    uint64_t warmup_operations;
    uint64_t measured_operations;
    uint64_t footprint_bytes;   /* layout span for data, 0 when inapplicable */
    void (*release)(void);
    unsigned code_entry_pages;
} workload;

workload data_workload(const char *name, bool wide);
workload branch_workload(const char *name, bool wide);
workload instruction_pages_workload(bool wide);
workload frontend_workload(bool wide);

uint64_t first_value(uint64_t index);
uint64_t second_value(uint64_t index);

#endif
