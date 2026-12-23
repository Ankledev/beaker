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

#include "template_internal.h"
#include "string_buffer.h"
#include "beaker_globals.h"
#include "string_view.h"
#include <ctype.h>
#include <limits.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct ArenaBlock {
  struct ArenaBlock *next;
  size_t capacity;
  char data[];
} ArenaBlock;

typedef struct {
  ArenaBlock **slot;
  size_t used;
} TemplateArena;

static char *arena_string(TemplateArena *arena, size_t length) {
  if (length >= SIZE_MAX - sizeof(ArenaBlock))
    return NULL;

  size_t size = length + 1;
  ArenaBlock *block = *arena->slot;
  if (block && size > block->capacity - arena->used) {
    arena->slot = &block->next;
    arena->used = 0;
    block = *arena->slot;
  }
  if (!block || size > block->capacity) {
    size_t capacity = size < BUFFER_SIZE ? BUFFER_SIZE : size;
    ArenaBlock *fresh = malloc(sizeof(*fresh) + capacity);
    if (!fresh)
      return NULL;
    fresh->next = block ? block->next : NULL;
    free(block);
    fresh->capacity = capacity;
    *arena->slot = fresh;
    block = fresh;
  }

  char *data = block->data + arena->used;
  arena->used += size;
  data[length] = '\0';
  return data;
}

static bool render_file(StringView template_file, TemplateContext *ctx,
                        StringBuffer *out, TemplateArena arena);

static ContextVar *find_context_view(TemplateContext *ctx, StringView key) {
  if (!ctx)
    return NULL;
  for (int i = 0; i < ctx->count; i++) {
    if (string_view_equals(key, ctx->vars[i].key)) {
      return &ctx->vars[i];
    }
  }
  return NULL;
}

static ContextVar *find_context_var(TemplateContext *ctx, const char *key) {
  if (ctx == NULL || key == NULL) {
    beaker_log("ERROR", "find_context_var: Invalid NULL input (ctx or key).\n");
    return NULL;
  }
  return find_context_view(ctx, (StringView){key, strlen(key)});
}

static void free_string_array_var(ContextVar *var) {
  if (var == NULL || var->value.string_array_data.values == NULL) {
    return;
  }
  for (int i = 0; i < var->value.string_array_data.count; i++) {
    if (var->value.string_array_data.values[i] != NULL) {
      free(var->value.string_array_data.values[i]);
      var->value.string_array_data.values[i] = NULL;
    }
  }
  free(var->value.string_array_data.values);
  var->value.string_array_data.values = NULL;
  var->value.string_array_data.count = 0;
}

static void free_string_2d_array_var(ContextVar *var) {
  if (var == NULL || var->value.string_2d_array_data.values == NULL) {
    return;
  }
  for (int i = 0; i < var->value.string_2d_array_data.outer_count; i++) {
    if (var->value.string_2d_array_data.values[i] != NULL) {
      for (int j = 0; j < var->value.string_2d_array_data.inner_counts[i];
           j++) {
        if (var->value.string_2d_array_data.values[i][j] != NULL) {
          free(var->value.string_2d_array_data.values[i][j]);
          var->value.string_2d_array_data.values[i][j] = NULL;
        }
      }
      free(var->value.string_2d_array_data.values[i]);
      var->value.string_2d_array_data.values[i] = NULL;
    }
  }
  free(var->value.string_2d_array_data.values);
  var->value.string_2d_array_data.values = NULL;

  if (var->value.string_2d_array_data.inner_counts != NULL) {
    free(var->value.string_2d_array_data.inner_counts);
    var->value.string_2d_array_data.inner_counts = NULL;
  }
  var->value.string_2d_array_data.outer_count = 0;
}

static void free_context_var(ContextVar *var) {
  if (var == NULL) {
    return;
  }

  switch (var->type) {
  case CONTEXT_TYPE_STRING:
    free(var->value.string_val);
    var->value.string_val = NULL;
    break;
  case CONTEXT_TYPE_STRING_ARRAY:
    free_string_array_var(var);
    break;
  case CONTEXT_TYPE_STRING_2D_ARRAY:
    free_string_2d_array_var(var);
    break;
  }
}

TemplateContext new_context() {
  TemplateContext ctx;
  ctx.count = 0;
  return ctx;
}

bool context_set(TemplateContext *ctx, const char *key, const char *value) {
  if (ctx == NULL || key == NULL || value == NULL) {
    beaker_log("ERROR",
               "context_set: Invalid NULL input (ctx, key, or value).\n");
    return false;
  }
  if (strlen(key) >= MAX_KEY_LEN || strlen(value) >= MAX_VALUE_LEN) {
    beaker_log("WARN", "context_set: Key or value is too long.");
    return false;
  }

  ContextVar *var = find_context_var(ctx, key);
  if (var == NULL && ctx->count >= MAX_CONTEXT_VARS) {
    beaker_log("WARN",
               "context_set: TemplateContext is full. Cannot add key "
               "'%s'.\n",
               key);
    return false;
  }

  char *copy = strdup(value);
  if (copy == NULL) {
    beaker_log_errno("context_set: Failed to allocate value");
    return false;
  }

  if (var != NULL) {
    free_context_var(var);
  } else {
    var = &ctx->vars[ctx->count++];
    memcpy(var->key, key, strlen(key) + 1);
  }
  var->value.string_val = copy;
  var->type = CONTEXT_TYPE_STRING;
  return true;
}

bool context_set_string_array(TemplateContext *ctx, const char *key,
                              char *values[], int count) {
  if (ctx == NULL || key == NULL || values == NULL) {
    beaker_log("ERROR", "context_set_string_array: Invalid NULL input "
                        "(ctx, key, or values).\n");
    return false;
  }
  if (count < 0 || count > MAX_OUTER_ARRAY_ITEMS) {
    beaker_log("ERROR",
               "context_set_string_array: Invalid count %d for string "
               "array context '%s'. Max %d allowed.\n",
               count, key, MAX_OUTER_ARRAY_ITEMS);
    return false;
  }

  ContextVar *existing = find_context_var(ctx, key);
  if (existing == NULL && ctx->count >= MAX_CONTEXT_VARS) {
    beaker_log("WARN", "context_set_string_array: TemplateContext is full.");
    return false;
  }

  ContextVar replacement = {0};
  ContextVar *var = &replacement;
  strncpy(var->key, key, MAX_KEY_LEN - 1);
  var->type = CONTEXT_TYPE_STRING_ARRAY;
  var->value.string_array_data.values = (char **)malloc(sizeof(char *) * count);
  if (var->value.string_array_data.values == NULL) {
    beaker_log_errno_format(
        "ERROR",
        "context_set_string_array: Allocation failed for values "
        "for key '%s'.\n",
        key);
    return false;
  }
  var->value.string_array_data.count = count;

  for (int i = 0; i < count; i++) {
    if (values[i] == NULL) {
      var->value.string_array_data.values[i] = NULL;
      continue;
    }
    var->value.string_array_data.values[i] = strdup(values[i]);
    if (var->value.string_array_data.values[i] == NULL) {
      beaker_log_errno_format(
          "ERROR",
          "context_set_string_array: Failed to duplicate value for "
          "item %d of key '%s'.\n",
          i, key);

      for (int j = 0; j < i; j++) {
        if (var->value.string_array_data.values[j] != NULL) {
          free(var->value.string_array_data.values[j]);
        }
      }
      free(var->value.string_array_data.values);
      var->value.string_array_data.values = NULL;
      var->value.string_array_data.count = 0;
      return false;
    }
  }
  if (existing != NULL)
    free_context_var(existing);
  else
    existing = &ctx->vars[ctx->count++];
  *existing = replacement;
  return true;
}

bool context_set_array_of_arrays(TemplateContext *ctx, const char *key,
                                 char **values_2d[], int outer_count,
                                 int inner_counts[]) {
  if (ctx == NULL || key == NULL || values_2d == NULL || inner_counts == NULL) {
    beaker_log("ERROR", "context_set_array_of_arrays: Invalid NULL input "
                        "(ctx, key, values_2d, or inner_counts).\n");
    return false;
  }
  if (outer_count < 0 || outer_count > MAX_OUTER_ARRAY_ITEMS) {
    beaker_log("ERROR",
               "context_set_array_of_arrays: Invalid outer count %d for "
               "array of arrays context '%s'. Max %d allowed.\n",
               outer_count, key, MAX_OUTER_ARRAY_ITEMS);
    return false;
  }

  ContextVar *existing = find_context_var(ctx, key);
  if (existing == NULL && ctx->count >= MAX_CONTEXT_VARS) {
    beaker_log("WARN", "context_set_array_of_arrays: TemplateContext is full.");
    return false;
  }

  ContextVar replacement = {0};
  ContextVar *var = &replacement;
  strncpy(var->key, key, MAX_KEY_LEN - 1);
  var->type = CONTEXT_TYPE_STRING_2D_ARRAY;
  var->value.string_2d_array_data.values =
      (char ***)malloc(sizeof(char **) * outer_count);
  var->value.string_2d_array_data.inner_counts =
      (int *)malloc(sizeof(int) * outer_count);

  if (var->value.string_2d_array_data.values == NULL ||
      var->value.string_2d_array_data.inner_counts == NULL) {
    beaker_log_errno_format(
        "ERROR",
        "context_set_array_of_arrays: Allocation failed for key "
        "'%s'.\n",
        key);
    free(var->value.string_2d_array_data.values);
    free(var->value.string_2d_array_data.inner_counts);
    var->value.string_2d_array_data.values = NULL;
    var->value.string_2d_array_data.inner_counts = NULL;
    return false;
  }
  var->value.string_2d_array_data.outer_count = outer_count;

  for (int i = 0; i < outer_count; i++) {
    int current_inner_count = inner_counts[i];
    if (current_inner_count < 0 ||
        current_inner_count > MAX_INNER_ARRAY_ITEMS) {
      beaker_log("ERROR",
                 "context_set_array_of_arrays: Invalid inner count %d for "
                 "item %d in 2D array '%s'. Max %d allowed.\n",
                 current_inner_count, i, key, MAX_INNER_ARRAY_ITEMS);

      for (int k = 0; k < i; k++) {
        if (var->value.string_2d_array_data.values[k] != NULL) {
          for (int l = 0; l < var->value.string_2d_array_data.inner_counts[k];
               l++) {
            if (var->value.string_2d_array_data.values[k][l] != NULL) {
              free(var->value.string_2d_array_data.values[k][l]);
            }
          }
          free(var->value.string_2d_array_data.values[k]);
        }
      }
      free(var->value.string_2d_array_data.values);
      free(var->value.string_2d_array_data.inner_counts);
      var->value.string_2d_array_data.values = NULL;
      var->value.string_2d_array_data.inner_counts = NULL;
      return false;
    }

    var->value.string_2d_array_data.values[i] =
        (char **)malloc(sizeof(char *) * current_inner_count);
    if (var->value.string_2d_array_data.values[i] == NULL) {
      beaker_log_errno_format(
          "ERROR",
          "context_set_array_of_arrays: Allocation failed for "
          "inner array %d of key '%s'.\n",
          i, key);

      for (int k = 0; k < i; k++) {
        if (var->value.string_2d_array_data.values[k] != NULL) {
          for (int l = 0; l < var->value.string_2d_array_data.inner_counts[k];
               l++) {
            if (var->value.string_2d_array_data.values[k][l] != NULL) {
              free(var->value.string_2d_array_data.values[k][l]);
            }
          }
          free(var->value.string_2d_array_data.values[k]);
        }
      }
      free(var->value.string_2d_array_data.values);
      free(var->value.string_2d_array_data.inner_counts);
      var->value.string_2d_array_data.values = NULL;
      var->value.string_2d_array_data.inner_counts = NULL;
      return false;
    }
    var->value.string_2d_array_data.inner_counts[i] = current_inner_count;

    for (int j = 0; j < current_inner_count; j++) {
      if (values_2d[i][j] == NULL) {
        var->value.string_2d_array_data.values[i][j] = NULL;
        continue;
      }
      var->value.string_2d_array_data.values[i][j] = strdup(values_2d[i][j]);
      if (var->value.string_2d_array_data.values[i][j] == NULL) {
        beaker_log_errno_format(
            "ERROR",
            "context_set_array_of_arrays: Failed to duplicate "
            "value for item [%d][%d] of key '%s'.\n",
            i, j, key);

        for (int k = 0; k <= i; k++) {
          if (var->value.string_2d_array_data.values[k] != NULL) {
            for (int l = 0;
                 l <
                 (k == i ? j : var->value.string_2d_array_data.inner_counts[k]);
                 l++) {
              if (var->value.string_2d_array_data.values[k][l] != NULL) {
                free(var->value.string_2d_array_data.values[k][l]);
              }
            }
            free(var->value.string_2d_array_data.values[k]);
          }
        }
        free(var->value.string_2d_array_data.values);
        free(var->value.string_2d_array_data.inner_counts);
        var->value.string_2d_array_data.values = NULL;
        var->value.string_2d_array_data.inner_counts = NULL;
        return false;
      }
    }
  }
  if (existing != NULL)
    free_context_var(existing);
  else
    existing = &ctx->vars[ctx->count++];
  *existing = replacement;
  return true;
}

void free_context(TemplateContext *ctx) {
  if (ctx == NULL) {
    return;
  }
  for (int i = 0; i < ctx->count; i++) {
    free_context_var(&ctx->vars[i]);
  }
  ctx->count = 0;
}

static void append_value(StringBuffer *out, const char *input, bool safe) {
  if (safe) {
    string_buffer_append(out, input);
    return;
  }

  static const struct {
    char text[7];
    size_t length;
  } entities[256] = {
      ['&'] = {"&amp;", 5},  ['<'] = {"&lt;", 4},    ['>'] = {"&gt;", 4},
      ['"'] = {"&quot;", 6}, ['\''] = {"&apos;", 6},
  };

  if (out->failed)
    return;

  size_t prefix = strcspn(input, "&<>\"'");
  if (!input[prefix]) {
    string_buffer_append_n(out, input, prefix);
    return;
  }

  size_t length = prefix;
  for (size_t i = prefix; input[i]; ++i) {
    size_t n = entities[(unsigned char)input[i]].length;
    size_t width = n ? n : 1;
    if (width > SIZE_MAX - length) {
      out->failed = true;
      return;
    }
    length += width;
  }
  if (!string_buffer_reserve(out, length))
    return;

  char *dst = out->data + out->length;
  memcpy(dst, input, prefix);
  dst += prefix;
  input += prefix;
  while (*input) {
    unsigned char ch = *input++;
    size_t n = entities[ch].length;
    if (n) {
      memcpy(dst, entities[ch].text, 4);
      memcpy(dst + n - 2, entities[ch].text + n - 2, 2);
      dst += n;
    } else {
      *dst++ = ch;
    }
  }
  *dst = '\0';
  out->length += length;
}

static StringView parse_indexed_tag(StringView tag, int *index) {
  *index = -1;
  const char *open = string_view_find(tag, "[");
  if (!open)
    return tag;

  const char *end = tag.data + tag.length;
  const char *close = memchr(open + 1, ']', end - (open + 1));
  if (!close)
    return tag;

  StringView digits =
      string_view_trim((StringView){open + 1, close - open - 1});
  if (!digits.length)
    return tag;

  int value = 0;
  for (size_t i = 0; i < digits.length; ++i) {
    int digit = digits.data[i] - '0';
    if (digit < 0 || digit > 9 || value > (INT_MAX - digit) / 10)
      return tag;
    value = value * 10 + digit;
  }
  *index = value;
  return (StringView){tag.data, open - tag.data};
}

static const char *resolve_compare_value(const Condition *cond,
                                         TemplateContext *ctx,
                                         char compare_buf[MAX_VALUE_LEN]) {
  const char *compare_value = cond->compare_value;
  ContextVar *compare_var = find_context_var(ctx, cond->compare_value);

  if (cond->compare_index >= 0) {
    if (compare_var != NULL && compare_var->type == CONTEXT_TYPE_STRING_ARRAY &&
        cond->compare_index < compare_var->value.string_array_data.count) {
      compare_value =
          compare_var->value.string_array_data.values[cond->compare_index];
    }
  } else if (compare_var != NULL && compare_var->type == CONTEXT_TYPE_STRING) {
    strncpy(compare_buf, compare_var->value.string_val, MAX_VALUE_LEN - 1);
    compare_buf[MAX_VALUE_LEN - 1] = '\0';
    compare_value = compare_buf;
  }

  return compare_value;
}

static bool evaluate_condition(const Condition *cond, TemplateContext *ctx) {
  if (cond == NULL || cond->type == CONDITION_NONE) {
    return false;
  }

  ContextVar *var = find_context_var(ctx, cond->var_name);
  const char *var_value = NULL;

  if (var == NULL) {
    if (cond->type == CONDITION_TRUTHY) {
      return false;
    }
    var_value = "";
  } else if (var->type == CONTEXT_TYPE_STRING_ARRAY &&
             cond->compare_index >= 0) {
    if (cond->compare_index >= 0 &&
        cond->compare_index < var->value.string_array_data.count) {
      var_value = var->value.string_array_data.values[cond->compare_index];
    } else {
      var_value = "";
    }
  } else if (var->type == CONTEXT_TYPE_STRING) {
    var_value = var->value.string_val;
  } else {
    if (cond->type == CONDITION_TRUTHY) {
      return false;
    }
    var_value = "";
  }

  switch (cond->type) {
  case CONDITION_TRUTHY:
    return (var_value != NULL && strlen(var_value) > 0);

  case CONDITION_EXISTS: {
    bool exists = (var != NULL);
    return cond->negate ? !exists : exists;
  }

  case CONDITION_EQUAL:
  case CONDITION_NOT_EQUAL: {
    char compare_buf[MAX_VALUE_LEN];
    const char *compare_value = resolve_compare_value(cond, ctx, compare_buf);
    bool values_equal = strcmp(var_value, compare_value) == 0;
    return cond->type == CONDITION_EQUAL ? values_equal : !values_equal;
  }

  default:
    return false;
  }
}

static void copy_view(char *dest, size_t capacity, StringView view) {
  size_t len = view.length < capacity ? view.length : capacity - 1;
  memcpy(dest, view.data, len);
  dest[len] = '\0';
}

static StringView skip_blanks(StringView view) {
  while (view.length && (view.data[0] == ' ' || view.data[0] == '\t')) {
    view.data++;
    view.length--;
  }
  return view;
}

static Condition parse_condition(StringView expression) {
  Condition cond;
  cond.type = CONDITION_NONE;
  cond.var_name[0] = '\0';
  cond.compare_value[0] = '\0';
  cond.compare_index = -1;
  cond.negate = false;

  if (!expression.length)
    return cond;

  StringView name = expression;
  const char *op = string_view_find(expression, "==");
  const char *neq = string_view_find(expression, "!=");
  if (neq && (!op || neq < op))
    op = neq;

  if (op) {
    cond.type = op == neq ? CONDITION_NOT_EQUAL : CONDITION_EQUAL;
    name.length = op - expression.data;
    StringView value = skip_blanks(
        (StringView){op + 2, expression.length - name.length - 2});
    if (string_view_starts_with(value, "\"")) {
      value.data++;
      value.length--;
      const char *quote = string_view_find(value, "\"");
      value.length = quote ? (size_t)(quote - value.data) : 0;
    }
    copy_view(cond.compare_value, sizeof(cond.compare_value), value);
  } else if (string_view_starts_with(expression, "exists ") ||
             string_view_starts_with(expression, "not exists ")) {
    cond.type = CONDITION_EXISTS;
    cond.negate = expression.data[0] == 'n';
    size_t prefix = cond.negate ? 11 : 7;
    name = skip_blanks((StringView){expression.data + prefix,
                                    expression.length - prefix});
  } else {
    cond.type = CONDITION_TRUTHY;
  }

  copy_view(cond.var_name, sizeof(cond.var_name), name);
  size_t len = strlen(cond.var_name);
  while (len > 1 && (cond.var_name[len - 1] == ' ' ||
                     cond.var_name[len - 1] == '\t'))
    cond.var_name[--len] = '\0';

  char *var_bracket = strchr(cond.var_name, '[');
  if (var_bracket != NULL) {
    char *close_bracket = strchr(var_bracket, ']');
    if (close_bracket != NULL) {
      *var_bracket = '\0';
      cond.compare_index = atoi(var_bracket + 1);
    }
  }

  char *bracket = strchr(cond.compare_value, '[');
  if (bracket != NULL) {
    char *close_bracket = strchr(bracket, ']');
    if (close_bracket != NULL) {
      *bracket = '\0';
      cond.compare_index = atoi(bracket + 1);
    }
  }

  return cond;
}

static bool parse_for_tag(StringView tag, char loop_var[MAX_KEY_LEN],
                          char list_var[MAX_KEY_LEN]) {
  const char *cursor = tag.data + 3;
  const char *end = tag.data + tag.length;
  while (cursor < end && isspace((unsigned char)*cursor))
    cursor++;

  const char *loop_start = cursor;
  while (cursor < end && !isspace((unsigned char)*cursor))
    cursor++;
  size_t loop_len = (size_t)(cursor - loop_start);
  if (loop_len == 0 || loop_len >= MAX_KEY_LEN)
    return false;

  while (cursor < end && isspace((unsigned char)*cursor))
    cursor++;
  if (end - cursor < 3 || memcmp(cursor, "in", 2) != 0 ||
      !isspace((unsigned char)cursor[2]))
    return false;
  cursor += 2;
  while (cursor < end && isspace((unsigned char)*cursor))
    cursor++;

  const char *list_start = cursor;
  while (cursor < end && !isspace((unsigned char)*cursor))
    cursor++;
  size_t list_len = (size_t)(cursor - list_start);
  if (list_len == 0 || list_len >= MAX_KEY_LEN)
    return false;
  while (cursor < end && isspace((unsigned char)*cursor))
    cursor++;
  if (cursor < end)
    return false;

  memcpy(loop_var, loop_start, loop_len);
  loop_var[loop_len] = '\0';
  memcpy(list_var, list_start, list_len);
  list_var[list_len] = '\0';
  return true;
}

static ContextVar *prepare_loop_context(TemplateContext *loop,
                                        TemplateContext *ctx, const char *key) {
  loop->count = 0;
  for (int i = 0; i < ctx->count; i++) {
    ContextVar *var = &ctx->vars[i];
    if (var->type == CONTEXT_TYPE_STRING && strcmp(var->key, key) != 0)
      loop->vars[loop->count++] = *var;
  }
  if (loop->count >= MAX_CONTEXT_VARS)
    return NULL;
  ContextVar *item = &loop->vars[loop->count++];
  memcpy(item->key, key, strlen(key) + 1);
  return item;
}

static bool render_template_segment(const char *template_segment,
                                    TemplateContext *ctx, StringBuffer *out,
                                    TemplateArena arena) {
  const char *current_pos = template_segment;
  const char *start_tag;

  while ((start_tag = strstr(current_pos, "{{")) != NULL) {
    string_buffer_append_n(out, current_pos, start_tag - current_pos);
    if (out->failed)
      return false;

    const char *end_tag = strstr(start_tag, "}}");
    if (end_tag == NULL) {
      beaker_log("ERROR", "render_template_segment: Unclosed '{{' tag. "
                          "Appending remaining template content as-is.\n");
      string_buffer_append(out, start_tag);
      return !out->failed;
    }

    StringView tag = string_view_trim(
        (StringView){start_tag + 2, end_tag - (start_tag + 2)});
    if (!tag.length) {
      current_pos = end_tag + 2;
      continue;
    }

    bool is_for = string_view_starts_with(tag, "for") &&
                  (tag.length == 3 || isspace((unsigned char)tag.data[3]));
    bool is_if = string_view_starts_with(tag, "if ");
    bool is_include = string_view_starts_with(tag, "include ");
    bool is_localized = string_view_starts_with(tag, "l(\"");

    if (is_for) {
      char loop_var[MAX_KEY_LEN];
      char list_var[MAX_KEY_LEN];
      if (parse_for_tag(tag, loop_var, list_var)) {
        ContextVar *list_ctx_var = find_context_var(ctx, list_var);

        const char *loop_end_tag = strstr(end_tag + 2, "{{endfor}}");
        if (loop_end_tag == NULL) {
          beaker_log("ERROR", "render_template_segment: Unclosed 'for' loop.");
          return false;
        }

        if (list_ctx_var != NULL) {

          int count = 0;
          if (list_ctx_var->type == CONTEXT_TYPE_STRING_2D_ARRAY)
            count = list_ctx_var->value.string_2d_array_data.outer_count;
          else if (list_ctx_var->type == CONTEXT_TYPE_STRING_ARRAY)
            count = list_ctx_var->value.string_array_data.count;

          if (count == 0) {
            current_pos = loop_end_tag + strlen("{{endfor}}");
            continue;
          }

          const char *loop_inner_start = end_tag + 2;
          size_t loop_inner_len = loop_end_tag - loop_inner_start;
          TemplateArena scratch = arena;
          char *loop_inner_template = arena_string(&scratch, loop_inner_len);
          if (loop_inner_template == NULL) {
            beaker_log_errno_format("ERROR",
                                    "render_template_segment: Allocation "
                                    "failed for loop_inner_template.\n");
            return false;
          }
          memcpy(loop_inner_template, loop_inner_start, loop_inner_len);

          TemplateContext loop_ctx;
          ContextVar *item = prepare_loop_context(&loop_ctx, ctx, loop_var);
          if (!item)
            return false;
          for (int i = 0; i < count; i++) {
            if (list_ctx_var->type == CONTEXT_TYPE_STRING_ARRAY) {
              item->type = CONTEXT_TYPE_STRING;
              item->value.string_val =
                  list_ctx_var->value.string_array_data.values[i];
              if (!item->value.string_val ||
                  strlen(item->value.string_val) >= MAX_VALUE_LEN)
                return false;
            } else {
              int width = list_ctx_var->value.string_2d_array_data.inner_counts[i];
              if (width > MAX_OUTER_ARRAY_ITEMS)
                return false;
              item->type = CONTEXT_TYPE_STRING_ARRAY;
              item->value.string_array_data.values =
                  list_ctx_var->value.string_2d_array_data.values[i];
              item->value.string_array_data.count = width;
            }
            if (!render_template_segment(loop_inner_template, &loop_ctx, out,
                                         scratch))
              return false;
          }
          current_pos = loop_end_tag + strlen("{{endfor}}");
          continue;
        } else {

          beaker_log("DEBUG",
                     "render_template_segment: List variable "
                     "'%s' not found for 'for' loop. Skipping loop block.\n",
                     list_var);
          current_pos = loop_end_tag + strlen("{{endfor}}");
          continue;
        }
      } else {
        beaker_log("ERROR",
                   "render_template_segment: Invalid 'for' loop tag. Expected "
                   "'for var in list' with identifiers shorter than %d bytes.",
                   MAX_KEY_LEN);
        return false;
      }
    }

    else if (string_view_equals(tag, "endfor")) {
      beaker_log("WARN", "render_template_segment: '{{endfor}}' without "
                         "matching '{{for}}'. Appending endfor tag as-is.\n");
    }

    else if (is_if) {
      Condition cond = parse_condition((StringView){tag.data + 3, tag.length - 3});

      const char *else_tag = NULL;
      const char *elif_tag = NULL;
      const char *endif_tag = NULL;

      int if_depth = 1;
      const char *search_pos = end_tag + 2;
      while (*search_pos != '\0' && if_depth > 0) {
        const char *next_if = strstr(search_pos, "{{if ");
        const char *next_else = strstr(search_pos, "{{else}}");
        const char *next_elif = strstr(search_pos, "{{elif ");
        const char *next_endif = strstr(search_pos, "{{endif}}");

        const char *candidates[4] = {next_if, next_else, next_elif, next_endif};
        const char *earliest = NULL;
        int earliest_idx = -1;

        for (int i = 0; i < 4; i++) {
          if (candidates[i] != NULL) {
            if (earliest == NULL || candidates[i] < earliest) {
              earliest = candidates[i];
              earliest_idx = i;
            }
          }
        }

        if (earliest == NULL) {
          break;
        }

        if (earliest_idx == 0) {
          if_depth++;
          search_pos = earliest + strlen("{{if ");
          continue;
        } else if (earliest_idx == 1) {
          else_tag = earliest;
          search_pos = earliest + strlen("{{else}}");
          continue;
        } else if (earliest_idx == 2) {
          if (elif_tag == NULL) {
            elif_tag = earliest;
          }
          search_pos = earliest + strlen("{{elif ");
          const char *elif_end = strstr(search_pos, "}}");
          if (elif_end != NULL) {
            search_pos = elif_end + 2;
          }
          continue;
        } else {
          if_depth--;
          if (if_depth == 0) {
            endif_tag = earliest;
          }
          search_pos = earliest + strlen("{{endif}}");
          continue;
        }
      }

      if (endif_tag == NULL) {
        beaker_log("ERROR", "render_template_segment: Unclosed '{{if}}' tag. "
                            "Skipping if block.\n");
        current_pos = end_tag + 2;
        continue;
      }

      if (endif_tag == NULL) {
        beaker_log("ERROR", "render_template_segment: Unclosed '{{if}}' tag. "
                            "Skipping if block.\n");
        current_pos = end_tag + 2;
        continue;
      }

      bool condition_met = evaluate_condition(&cond, ctx);

      const char *block_start = end_tag + 2;
      const char *block_end = NULL;

      if (condition_met) {
        if (elif_tag != NULL && elif_tag < endif_tag) {
          block_end = elif_tag;
        } else if (else_tag != NULL) {
          block_end = else_tag;
        } else {
          block_end = endif_tag;
        }
      } else {
        bool elif_matched = false;
        if (elif_tag != NULL && elif_tag < endif_tag) {
          const char *test_elif = elif_tag;
          while (test_elif != NULL && test_elif < endif_tag) {
            const char *elif_cond_start = test_elif + strlen("{{elif ");
            const char *elif_cond_end = strstr(elif_cond_start, "}}");
            if (elif_cond_end == NULL || elif_cond_end >= endif_tag) {
              break;
            }

            Condition elif_cond = parse_condition(
                (StringView){elif_cond_start, elif_cond_end - elif_cond_start});
            if (evaluate_condition(&elif_cond, ctx)) {
              block_start = elif_cond_end + 2;
              block_end = else_tag ? else_tag : endif_tag;
              elif_matched = true;
              break;
            }

            test_elif = strstr(test_elif + strlen("{{elif "), "{{elif ");
            if (test_elif == NULL || test_elif >= endif_tag) {
              break;
            }
          }
        }

        if (!elif_matched) {
          if (else_tag && else_tag < endif_tag) {
            block_start = else_tag + strlen("{{else}}");
            block_end = endif_tag;
          } else {
            block_end = endif_tag;
            block_start = endif_tag;
          }
        }
      }

      size_t block_len = block_end - block_start;
      if (block_len > 0) {
        TemplateArena scratch = arena;
        char *block_template = arena_string(&scratch, block_len);
        if (block_template == NULL)
          return false;
        memcpy(block_template, block_start, block_len);
        if (!render_template_segment(block_template, ctx, out, scratch))
          return false;
      }

      current_pos = endif_tag + strlen("{{endif}}");
      continue;
    }

    else if (string_view_equals(tag, "elif")) {
      beaker_log("WARN", "render_template_segment: '{{elif}}' without "
                         "matching '{{if}}'. Appending elif tag as-is.\n");
    }

    else if (string_view_equals(tag, "else")) {
      beaker_log("WARN", "render_template_segment: '{{else}}' without "
                         "matching '{{if}}'. Appending else tag as-is.\n");
    }

    else if (string_view_equals(tag, "endif")) {
      beaker_log("WARN", "render_template_segment: '{{endif}}' without "
                         "matching '{{if}}'. Appending endif tag as-is.\n");
    }

    else if (is_include) {
      StringView filename = {tag.data + 8, tag.length - 8};
      bool quoted = string_view_starts_with(filename, "\"");
      const char *quote = NULL;
      if (quoted) {
        filename.data++;
        filename.length--;
        quote = string_view_find(filename, "\"");
      }
      if (!quote) {
        beaker_log("ERROR", "render_template_segment: Malformed include tag. "
                            "%s\n",
                   quoted ? "Missing closing quote." : "Expected quoted filename.");
        string_buffer_append(out, "{{");
        string_buffer_append_n(out, tag.data, tag.length);
        string_buffer_append(out, "}}");
      } else {
        filename.length = quote - filename.data;
        if (string_view_find(filename, "..") || string_view_find(filename, "/")) {
          beaker_log("SECURITY", "render_template_segment: Path traversal "
                                 "attempt in include.\n");
          string_buffer_append(
              out, "<!-- Include blocked: path traversal not allowed -->");
        } else if (!render_file(filename, ctx, out, arena)) {
          beaker_log("WARN", "render_template_segment: Failed to render "
                             "included template.\n");
          return false;
        }
      }
    }

    else if (is_localized) {
      StringView key = {tag.data + 3, tag.length - 3};
      const char *key_end = string_view_find(key, "\")");
      if (!key_end) {
        beaker_log("ERROR", "render_template_segment: Malformed l() tag. "
                            "Expected l(\"key\"). Appending as-is.\n");
        string_buffer_append(out, "{{");
        string_buffer_append_n(out, tag.data, tag.length);
        string_buffer_append(out, "}}");
        current_pos = end_tag + 2;
        continue;
      }

      key.length = key_end - key.data;
      char l10n_key[MAX_KEY_LEN];
      copy_view(l10n_key, sizeof(l10n_key), key);
      StringView suffix = {key_end + 2, tag.length - key.length - 5};
      bool is_safe = string_view_starts_with(suffix, "|safe");

      ContextVar *locale_var = find_context_var(ctx, "__locale");
      const char *current_locale_id = NULL;
      if (locale_var != NULL && locale_var->type == CONTEXT_TYPE_STRING) {
        current_locale_id = locale_var->value.string_val;
      }
      const char *value_to_append =
          beaker_get_locale_value(current_locale_id, l10n_key);

      if (value_to_append != NULL) {
        append_value(out, value_to_append, is_safe);
      } else {
        beaker_log("WARN",
                   "render_template_segment: l10n key '%s' not found "
                   "for current locale. Appending key as-is.\n",
                   l10n_key);
        string_buffer_append(out, l10n_key);
      }

      current_pos = end_tag + 2;
      continue;
    }

    else {
      StringView expression = tag;
      const char *safe = string_view_find(tag, "|safe");
      if (safe)
        expression.length = safe - tag.data;

      int index_val;
      StringView key = parse_indexed_tag(expression, &index_val);
      const char *value_to_append = NULL;
      ContextVar *var = find_context_view(ctx, key);

      if (var != NULL) {
        if (index_val == -1) {
          if (var->type == CONTEXT_TYPE_STRING) {
            value_to_append = var->value.string_val;
          } else {
            beaker_log(
                "WARN",
                "render_template_segment: Variable '%s' is not a "
                "simple string (type %d). Not rendering as simple string.\n",
                var->key, var->type);

            string_buffer_append(out, "{{");
            string_buffer_append_n(out, tag.data, tag.length);
            string_buffer_append(out, "}}");
          }
        } else {
          if (var->type == CONTEXT_TYPE_STRING_ARRAY) {
            if (index_val >= 0 &&
                index_val < var->value.string_array_data.count) {
              value_to_append = var->value.string_array_data.values[index_val];
            } else {
              beaker_log("ERROR",
                         "render_template_segment: Index %d out of bounds "
                         "for '%s' (count %d). Appending tag as-is.\n",
                         index_val, var->key,
                         var->value.string_array_data.count);
            }
          } else {
            beaker_log(
                "ERROR",
                "render_template_segment: Variable '%s' (type %d) is "
                "not a string array for indexed access. Appending tag as-is.\n",
                var->key, var->type);
          }
        }
      } else {
        beaker_log("WARN",
                   "render_template_segment: Key '%.*s' not found in "
                   "context.\n",
                   (int)(key.length > INT_MAX ? INT_MAX : key.length),
                   key.data);
      }

      if (value_to_append != NULL) {
        append_value(out, value_to_append, safe != NULL);
      }

      current_pos = end_tag + 2;

      continue;
    }

    current_pos = end_tag + 2;
  }

  string_buffer_append(out, current_pos);
  return !out->failed;
}

static bool render_file(StringView template_file, TemplateContext *ctx,
                        StringBuffer *out, TemplateArena arena) {
  char full_path[MAX_PATH_LEN];

  if (string_view_find(template_file, "..")) {
    beaker_log("SECURITY", "render_template: Path traversal attempt.\n");
    return false;
  }

  if (template_file.length >= sizeof(full_path))
    return false;
  int length = snprintf(full_path, sizeof(full_path), "%s%.*s", TEMPLATES_DIR,
                        (int)template_file.length, template_file.data);
  if (length < 0 || (size_t)length >= sizeof(full_path))
    return false;

  FILE *fp = fopen(full_path, "r");
  if (fp == NULL) {
    beaker_log_errno_format(
        "ERROR", "render_template: Could not open template '%s'. %s\n",
        full_path, strerror(errno));
    return false;
  }

  fseek(fp, 0, SEEK_END);
  long file_size = ftell(fp);
  if (file_size < 0 || (uintmax_t)file_size >= SIZE_MAX) {
    beaker_log_errno_format(
        "ERROR", "render_template: Failed to get size of '%s'.\n", full_path);
    fclose(fp);
    return false;
  }
  fseek(fp, 0, SEEK_SET);

  if (file_size == 0) {
    fclose(fp);
    return true;
  }

  char *template_content = arena_string(&arena, (size_t)file_size);
  if (template_content == NULL) {
    beaker_log_errno_format("ERROR",
                            "render_template: Failed to allocate %zu bytes for "
                            "template content.\n",
                            (size_t)file_size + 1);
    fclose(fp);
    return false;
  }

  size_t bytes_read = fread(template_content, 1, (size_t)file_size, fp);
  if (bytes_read != (size_t)file_size) {
    beaker_log_errno_format(
        "ERROR", "render_template: Failed to read complete template '%s'.\n",
        full_path);
    fclose(fp);
    return false;
  }
  fclose(fp);

  return render_template_segment(template_content, ctx, out, arena);
}

char *render_template(const char *template_file, TemplateContext *ctx) {
  StringBuffer out = {0};
  ArenaBlock *blocks = NULL;
  TemplateArena arena = {&blocks, 0};
  StringView file = {template_file, strlen(template_file)};
  bool ok = render_file(file, ctx, &out, arena);
  while (blocks) {
    ArenaBlock *next = blocks->next;
    free(blocks);
    blocks = next;
  }
  if (!ok || out.failed) {
    free(out.data);
    return NULL;
  }
  return out.data ? out.data : calloc(1, 1);
}
