#include "sections.h"

#include <libavutil/avutil.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SECONDS 1.0e9

static bool parse_seconds(const char *str, char **str_end, int64_t *time_us) {
    const double seconds = strtod(str, str_end);
    if (*str_end == str || !isfinite(seconds) || seconds < 0.0 || seconds > MAX_SECONDS)
        return false;

    *time_us = llround(seconds * AV_TIME_BASE);
    return true;
}

static bool parse_section(const char *str, const char *str_end, cut_section *section) {
    char *start_end = NULL;
    if (!parse_seconds(str, &start_end, &section->start_us) || *start_end != '-')
        return false;

    char *end_end = NULL;
    return parse_seconds(start_end + 1, &end_end, &section->end_us) && end_end == str_end;
}

static int count_sections(const char *sections_str) {
    int count = 1;
    for (const char *c = sections_str; *c != '\0'; ++c) {
        count += *c == ';';
    }
    return count;
}

static bool add_section(cut_sections *self, const char *str, int size) {
    cut_section section;
    if (!parse_section(str, str + size, &section)) {
        fprintf(stderr, "gsr-video-editor: invalid section \"%.*s\", expected <start>-<end> in seconds\n", size, str);
        return false;
    }

    if (section.end_us < section.start_us) {
        fprintf(stderr, "gsr-video-editor: section \"%.*s\" ends before it starts\n", size, str);
        return false;
    }

    if (self->count > 0 && section.start_us < self->items[self->count - 1].end_us) {
        fprintf(stderr, "gsr-video-editor: section \"%.*s\" starts before the previous section ends\n", size, str);
        return false;
    }

    self->items[self->count++] = section;
    return true;
}

bool cut_sections_parse(cut_sections *self, const char *sections_str) {
    self->items = calloc((size_t)count_sections(sections_str), sizeof(cut_section));
    self->count = 0;
    if (!self->items)
        return false;

    const char *section_start = sections_str;
    for (;;) {
        const char *separator = strchr(section_start, ';');
        const int size = separator ? (int)(separator - section_start) : (int)strlen(section_start);
        if (!add_section(self, section_start, size))
            return false;

        if (!separator)
            return true;
        section_start = separator + 1;
    }
}

bool cut_sections_set_whole(cut_sections *self, int64_t duration_us) {
    cut_sections_free(self);
    self->items = malloc(sizeof(cut_section));
    if (!self->items)
        return false;

    self->items[0] = (cut_section){ .start_us = 0, .end_us = duration_us };
    self->count = 1;
    return true;
}

void cut_sections_clamp_and_merge(cut_sections *self, int64_t duration_us) {
    int count = 0;
    for (int i = 0; i < self->count; ++i) {
        cut_section section = self->items[i];
        if (duration_us > 0) {
            section.start_us = FFMIN(section.start_us, duration_us);
            section.end_us = FFMIN(section.end_us, duration_us);
        }

        if (section.end_us <= section.start_us)
            continue;

        if (count > 0 && self->items[count - 1].end_us == section.start_us)
            self->items[count - 1].end_us = section.end_us;
        else
            self->items[count++] = section;
    }
    self->count = count;
}

void cut_sections_free(cut_sections *self) {
    free(self->items);
    self->items = NULL;
    self->count = 0;
}
