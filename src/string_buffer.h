/*
 * Copyright (C) 2025-2026 bwaaa.space
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef BEAKER_STRING_BUFFER_H
#define BEAKER_STRING_BUFFER_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *data;
  size_t length;
  size_t capacity;
  bool failed;
} StringBuffer;

static inline bool string_buffer_reserve(StringBuffer *buf, size_t length) {
  if (buf->failed)
    return false;

  if (length >= SIZE_MAX - buf->length) {
    buf->failed = true;
    return false;
  }

  size_t required = buf->length + length + 1;
  if (required > buf->capacity) {
    size_t capacity = buf->capacity ? buf->capacity : 128;
    while (capacity < required)
      capacity = capacity > SIZE_MAX / 2 ? required : capacity * 2;

    char *data = realloc(buf->data, capacity);
    if (!data) {
      buf->failed = true;
      return false;
    }
    buf->data = data;
    buf->capacity = capacity;
  }

  return true;
}

static inline void string_buffer_append_n(StringBuffer *buf, const char *text,
                                          size_t length) {
  if (!length || !string_buffer_reserve(buf, length))
    return;

  memcpy(buf->data + buf->length, text, length);
  buf->length += length;
  buf->data[buf->length] = '\0';
}

static inline void string_buffer_append(StringBuffer *buf, const char *text) {
  string_buffer_append_n(buf, text, strlen(text));
}

#endif
