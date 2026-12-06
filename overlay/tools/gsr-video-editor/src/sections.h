#ifndef GSR_SECTIONS_H
#define GSR_SECTIONS_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int64_t start_us;
    int64_t end_us;
} cut_section;

typedef struct {
    cut_section *items;
    int count;
} cut_sections;

bool cut_sections_parse(cut_sections *self, const char *sections_str);
bool cut_sections_set_whole(cut_sections *self, int64_t duration_us);
void cut_sections_clamp_and_merge(cut_sections *self, int64_t duration_us);
void cut_sections_free(cut_sections *self);

#endif
