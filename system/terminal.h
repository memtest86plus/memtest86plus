// SPDX-License-Identifier: GPL-2.0-only
#ifndef TERMINAL_H
#define TERMINAL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

size_t terminal_position(char *output, size_t capacity, int row, int col);
uint8_t terminal_character(uint8_t character);
const char *terminal_inverse(bool inverse);
/* Every encoded span starts with absolute position and explicit attributes. */
size_t terminal_encode_span(char *output, size_t capacity, int row, int first, int last, int *next);
#endif
