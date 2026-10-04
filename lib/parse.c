// SPDX-License-Identifier: GPL-2.0
#include "parse.h"
#include "string.h"

/* Match a literal at the cursor and advance past it. */
bool parse_literal(parse_t *p, const char *s)
{
    size_t n = strlen(s);
    if (n > p->length - p->position || memcmp(p->text + p->position, s, n)) {
        return false;
    }
    p->position += n;
    return true;
}

/* Parse a base-10/16 unsigned number. Stops at the first character that is
 * not a digit in the requested base. Fails on overflow or when no digit is
 * present; max_digits, when non-zero, bounds the number of digits. */
bool parse_uint(parse_t *p, unsigned base, unsigned max, unsigned max_digits, unsigned *value)
{
    unsigned n = 0, count = 0;
    while (p->position < p->length) {
        unsigned char c = p->text[p->position];
        unsigned digit = c >= '0' && c <= '9'   ? c - '0'
                         : c >= 'a' && c <= 'f' ? c - 'a' + 10
                         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                : 255;
        if (digit >= base || (max_digits && count == max_digits)) {
            break;
        }
        if (digit > max || n > (max - digit) / base) {
            return false;
        }
        n = n * base + digit;
        count++;
        p->position++;
    }
    if (!count) {
        return false;
    }
    *value = n;
    return true;
}
