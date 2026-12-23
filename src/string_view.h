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

#ifndef BEAKER_STRING_VIEW_H
#define BEAKER_STRING_VIEW_H

#include <stdbool.h>
#include <string.h>

typedef struct {
  const char *data;
  size_t length;
} StringView;

static inline bool string_view_starts_with(StringView view,
                                           const char *prefix) {
  size_t length = strlen(prefix);
  return length <= view.length &&
         (!length || memcmp(view.data, prefix, length) == 0);
}

static inline bool string_view_equals(StringView view, const char *text) {
  return view.length == strlen(text) &&
         (!view.length || memcmp(view.data, text, view.length) == 0);
}

static inline bool string_view_is_space(char ch) {
  return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static inline StringView string_view_trim(StringView view) {
  while (view.length && string_view_is_space(view.data[0])) {
    ++view.data;
    --view.length;
  }
  while (view.length && string_view_is_space(view.data[view.length - 1]))
    --view.length;
  return view;
}

static inline const char *string_view_find(StringView view, const char *text) {
  size_t length = strlen(text);
  if (!length)
    return view.data;
  while (view.length >= length) {
    const char *match = memchr(view.data, *text, view.length - length + 1);
    if (!match || memcmp(match, text, length) == 0)
      return match;
    view.length -= match - view.data + 1;
    view.data = match + 1;
  }
  return NULL;
}

#endif
