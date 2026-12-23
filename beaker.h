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

#ifndef BEAKER_H
#define BEAKER_H

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CONTEXT_VARS 32
#define MAX_KEY_LEN 64
#define MAX_VALUE_LEN 4096
#define MAX_PATH_LEN 256
#define MAX_METHOD_LEN 16
#define MAX_HANDLERS 32
#define BUFFER_SIZE 4096
#define MAX_URL_PARAMS 16
#define MAX_COOKIES 10
#define MAX_OUTER_ARRAY_ITEMS 100
#define MAX_INNER_ARRAY_ITEMS 200

#define TEMPLATES_DIR "templates/"
#define STATIC_DIR "static/"
#define LOCALES_DIR "locales/"

#define INITIAL_LOCALES_CAPACITY 8
#define INITIAL_LOCALE_KEYS_CAPACITY 16
#define MAX_LOCALES_HARD 1024
#define MAX_LOCALE_KEYS_HARD 65536
#define MAX_LOCALE_ID_LEN 64
#define MAX_LOCALE_VALUE_LEN 512

typedef enum {
  CONTEXT_TYPE_STRING,
  CONTEXT_TYPE_STRING_ARRAY,
  CONTEXT_TYPE_STRING_2D_ARRAY,
} ContextType;

typedef struct {
  char key[MAX_KEY_LEN];
  ContextType type;
  union {
    char *string_val;
    struct {
      char **values;
      int count;
    } string_array_data;
    struct {
      char ***values;
      int outer_count;
      int *inner_counts;
    } string_2d_array_data;
  } value;
} ContextVar;

typedef struct {
  ContextVar vars[MAX_CONTEXT_VARS];
  int count;
} TemplateContext;

typedef struct {
  char key[MAX_KEY_LEN];
  char value[MAX_VALUE_LEN];
} UrlParam;

typedef struct {
  UrlParam params[MAX_URL_PARAMS];
  int count;
} UrlParams;

typedef struct {
  char name[MAX_KEY_LEN];
  char value[MAX_VALUE_LEN];
  char expires[MAX_VALUE_LEN];
  char path[MAX_KEY_LEN];
  bool http_only;
  bool secure;
} Cookie;

typedef struct {
  char id[MAX_LOCALE_ID_LEN];
  char name[MAX_VALUE_LEN];
  char direction[16];
} LocaleMeta;

typedef struct {
  char key[MAX_KEY_LEN];
  char value[MAX_LOCALE_VALUE_LEN];
} LocaleKV;

typedef struct {
  LocaleMeta meta;
  LocaleKV *keys;
  int key_count;
  int key_capacity;
} Locale;

typedef struct {
  LocaleMeta meta;
} LocaleInfo;

typedef int (*RequestHandler)(UrlParams *params);

typedef struct {
  char path[MAX_PATH_LEN];
  RequestHandler handler;
  char method[MAX_METHOD_LEN];
} RouteHandler;

typedef struct {
  char remote_addr[32];
} RequestInfo;

TemplateContext new_context();
bool context_set(TemplateContext *ctx, const char *key, const char *value);
bool context_set_string_array(TemplateContext *ctx, const char *key,
                              char *values[], int count);
bool context_set_array_of_arrays(TemplateContext *ctx, const char *key,
                                 char **values_2d[], int outer_count,
                                 int inner_counts[]);
void free_context(TemplateContext *ctx);
char *render_template(const char *template_file, TemplateContext *ctx);

int beaker_load_locales(void);
void beaker_set_fallback_locale(const char *locale_id);
void beaker_set_locale(TemplateContext *ctx, const char *locale_id);
int beaker_get_all_locales(LocaleInfo *out, int max_count);
const LocaleMeta *beaker_get_locale_meta(const char *locale_id);
const char *beaker_get_locale_value(const char *locale_id, const char *key);
void beaker_free_locales(void);

void send_response(const char *html);
void send_redirect(const char *location);
void send_status(const char *status_line);
void set_cookie(const char *name, const char *value, const char *expires,
                const char *path, bool http_only, bool secure);
char *get_cookie(const char *cookie_name);

void set_method_handler(const char *method, const char *path,
                        RequestHandler handler);
void set_handler(const char *path, RequestHandler handler);
char *parse_request_url(const char *request_buffer, UrlParams *params);
const char *get_mime_type(const char *file_path);
bool serve_static_file(const char *request_path_relative_to_static);
bool serve_static_file_with_mime(const char *request_path_relative_to_static,
                                 const char *mime_type);
bool serve_data(const char *data, size_t size, const char *mime_type);

int beaker_run(const char *ip, int port);
void beaker_run_with_threads(const char *ip, int port, int num_workers);

const char *beaker_get_remote_addr(void);
const char *beaker_get_header(const char *name);

const char *beaker_get_body(size_t *length);
bool beaker_parse_form(UrlParams *fields);
void beaker_set_request_buffer(const char *buffer);

#endif
