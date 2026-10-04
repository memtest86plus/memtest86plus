// SPDX-License-Identifier: GPL-2.0
#ifndef PARSE_H
#define PARSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A bounded text cursor used by the configuration parsers. */
typedef struct {
    const char *text;
    size_t length, position;
} parse_t;

bool parse_literal(parse_t *p, const char *s);
bool parse_uint(parse_t *p, unsigned base, unsigned max, unsigned max_digits, unsigned *value);

#endif
