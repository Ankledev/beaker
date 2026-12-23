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

#include "request.h"
#include "beaker_globals.h"
#include <stdint.h>
#include <string.h>
#include <strings.h>

static const char *find_crlf(const char *start, const char *end) {
  for (const char *p = start; p < end; p++) {
    if (*p == '\r' && end - p >= 2 && p[1] == '\n')
      return p;
  }
  return NULL;
}

static bool parse_request_line(const char *line, size_t length,
                               BeakerRequest *request) {
  if (line == NULL || length == 0 || length >= MAX_REQUEST_SIZE)
    return false;
  const char *end = line + length;
  const char *first = memchr(line, ' ', length);
  if (first == NULL || first == line ||
      (size_t)(first - line) >= sizeof(request->method))
    return false;
  const char *second = memchr(first + 1, ' ', (size_t)(end - first - 1));
  if (second == NULL || second == first + 1 || second + 1 == end ||
      end - second - 1 >= 16 ||
      !beaker_is_valid_http_token_span(line, (size_t)(first - line)))
    return false;
  for (const char *p = first + 1; p < end; p++) {
    unsigned char c = (unsigned char)*p;
    if (p != second && (c <= 0x20 || c == 0x7f))
      return false;
  }
  memcpy(request->method, line, (size_t)(first - line));
  request->method[first - line] = '\0';
  request->target =
      (BeakerRequestSpan){first + 1, (size_t)(second - first - 1)};
  request->version =
      (BeakerRequestSpan){second + 1, (size_t)(end - second - 1)};
  return true;
}

static bool parse_header(const char *start, const char *end,
                         BeakerRequestSpan *name, BeakerRequestSpan *value) {
  const char *colon = memchr(start, ':', (size_t)(end - start));
  if (colon == NULL ||
      !beaker_is_valid_http_token_span(start, (size_t)(colon - start)))
    return false;
  for (const char *p = colon + 1; p < end; p++) {
    unsigned char c = (unsigned char)*p;
    if ((c < 0x20 && c != '\t') || c == 0x7f)
      return false;
  }
  *name = (BeakerRequestSpan){start, (size_t)(colon - start)};
  start = colon + 1;
  while (start < end && (*start == ' ' || *start == '\t'))
    start++;
  while (end > start && (end[-1] == ' ' || end[-1] == '\t'))
    end--;
  *value = (BeakerRequestSpan){start, (size_t)(end - start)};
  return true;
}

BeakerRequestReadResult beaker_parse_headers(const char *buffer, size_t length,
                                             BeakerRequest *request) {
  BeakerRequest parsed = {0};
  const char *end = buffer + length;
  const char *line_end = find_crlf(buffer, end);
  if (line_end == NULL ||
      !parse_request_line(buffer, (size_t)(line_end - buffer), &parsed))
    return BEAKER_REQUEST_READ_INVALID;
  const char *start = line_end + 2;
  const char *cursor = start;
  bool has_length = false;
  size_t body_length = 0;
  int hosts = 0;
  while ((line_end = find_crlf(cursor, end)) != NULL) {
    if (line_end == cursor) {
      parsed.headers = (BeakerRequestSpan){start, (size_t)(cursor - start)};
      parsed.body = (BeakerRequestSpan){cursor + 2, body_length};
      *request = parsed;
      return BEAKER_REQUEST_READ_OK;
    }
    BeakerRequestSpan name, value;
    if (!parse_header(cursor, line_end, &name, &value))
      return BEAKER_REQUEST_READ_INVALID;
    if (name.length == 4 && strncasecmp(name.data, "Host", 4) == 0 &&
        ++hosts > 1)
      return BEAKER_REQUEST_READ_INVALID;
    if (name.length == 17 &&
        strncasecmp(name.data, "Transfer-Encoding", 17) == 0)
      return BEAKER_REQUEST_READ_INVALID;
    if (name.length == 14 &&
        strncasecmp(name.data, "Content-Length", 14) == 0) {
      if (has_length || value.length == 0)
        return BEAKER_REQUEST_READ_INVALID;
      has_length = true;
      for (size_t i = 0; i < value.length; i++) {
        unsigned digit = value.data[i] - '0';
        if (digit > 9 || body_length > (SIZE_MAX - digit) / 10)
          return BEAKER_REQUEST_READ_INVALID;
        body_length = body_length * 10 + digit;
      }
    }
    cursor = line_end + 2;
  }
  return BEAKER_REQUEST_READ_INVALID;
}

bool beaker_parse_request(const char *buffer, size_t length,
                          BeakerRequest *request) {
  if (request == NULL)
    return false;
  memset(request, 0, sizeof(*request));
  if (buffer == NULL || length == 0 || length >= MAX_REQUEST_SIZE)
    return false;
  BeakerRequest parsed;
  if (beaker_parse_headers(buffer, length, &parsed) != BEAKER_REQUEST_READ_OK ||
      parsed.body.length > length - (size_t)(parsed.body.data - buffer))
    return false;
  *request = parsed;
  return true;
}

const char *beaker_get_body(size_t *length) {
  if (length != NULL)
    *length = beaker_ctx.request.body.length;
  return beaker_ctx.request.body.data;
}

bool beaker_request_header(const BeakerRequest *request, const char *name,
                           BeakerRequestSpan *value) {
  if (value == NULL)
    return false;
  *value = (BeakerRequestSpan){0};
  if (request == NULL || request->headers.data == NULL ||
      !beaker_is_valid_http_token(name))
    return false;
  size_t length = strlen(name);
  const char *cursor = request->headers.data;
  const char *end = cursor + request->headers.length;
  bool found = false;
  while (cursor < end) {
    const char *line_end = find_crlf(cursor, end);
    BeakerRequestSpan header_name, header;
    if (line_end == NULL ||
        !parse_header(cursor, line_end, &header_name, &header)) {
      *value = (BeakerRequestSpan){0};
      return false;
    }
    if (header_name.length == length &&
        strncasecmp(header_name.data, name, length) == 0) {
      if (found) {
        *value = (BeakerRequestSpan){0};
        return false;
      }
      *value = header;
      found = true;
    }
    cursor = line_end + 2;
  }
  return found;
}

const char *beaker_get_header(const char *name) {
  beaker_ctx.header_value[0] = '\0';
  BeakerRequestSpan value;
  if (beaker_request_header(&beaker_ctx.request, name, &value) &&
      value.length < sizeof(beaker_ctx.header_value)) {
    memcpy(beaker_ctx.header_value, value.data, value.length);
    beaker_ctx.header_value[value.length] = '\0';
  }
  return beaker_ctx.header_value;
}

void beaker_set_request_buffer(const char *buffer) {
  if (buffer == NULL)
    return;
  snprintf(beaker_ctx.buffer, sizeof(beaker_ctx.buffer), "%s", buffer);
  beaker_parse_request(beaker_ctx.buffer, strlen(beaker_ctx.buffer),
                       &beaker_ctx.request);
}

static int hex_value(unsigned char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

static int url_decode(char *dst, size_t dst_size, const char *src,
                      size_t src_len, bool plus_as_space, bool allow_newlines) {
  size_t src_index = 0;
  size_t dst_index = 0;

  if (dst == NULL || dst_size == 0 || src == NULL)
    return -1;

  while (src_index < src_len) {
    unsigned char decoded;
    bool encoded = src[src_index] == '%';
    if (encoded) {
      if (src_index + 2 >= src_len) {
        beaker_log("SECURITY", "url_decode: Incomplete percent encoding.");
        return -1;
      }
      int high = hex_value((unsigned char)src[src_index + 1]);
      int low = hex_value((unsigned char)src[src_index + 2]);
      if (high < 0 || low < 0) {
        beaker_log("SECURITY", "url_decode: Invalid percent encoding.");
        return -1;
      }
      decoded = (unsigned char)((high << 4) | low);
      src_index += 3;
    } else {
      decoded = (unsigned char)src[src_index++];
      if (plus_as_space && decoded == '+')
        decoded = ' ';
    }

    if ((decoded < 0x20 || decoded == 0x7f) &&
        !(allow_newlines && encoded && (decoded == '\r' || decoded == '\n'))) {
      beaker_log("SECURITY", "url_decode: Rejected control character.");
      return -1;
    }
    if (dst_index + 1 >= dst_size) {
      beaker_log("SECURITY", "url_decode: Decoded value is too long.");
      return -1;
    }
    dst[dst_index++] = (char)decoded;
  }

  dst[dst_index] = '\0';
  return 0;
}

static int canonicalize_path(char *canonical, const char *path,
                             size_t max_len) {
  if (canonical == NULL || path == NULL || max_len < 2 || path[0] != '/') {
    return -1;
  }

  size_t output_len = 1;
  canonical[0] = '/';
  canonical[1] = '\0';

  const char *cursor = path + 1;
  while (*cursor != '\0') {
    while (*cursor == '/')
      cursor++;
    if (*cursor == '\0')
      break;

    const char *component = cursor;
    while (*cursor != '\0' && *cursor != '/')
      cursor++;
    size_t component_len = (size_t)(cursor - component);

    if (component_len == 1 && component[0] == '.') {
      continue;
    }
    if (component_len == 2 && component[0] == '.' && component[1] == '.') {
      if (output_len == 1) {
        beaker_log("SECURITY", "canonicalize_path: Path escapes root.");
        return -1;
      }
      while (output_len > 1 && canonical[output_len - 1] != '/')
        output_len--;
      if (output_len > 1)
        output_len--;
      canonical[output_len] = '\0';
      continue;
    }

    for (size_t i = 0; i < component_len; i++) {
      unsigned char c = (unsigned char)component[i];
      if (c == '\\' || c < 0x20 || c == 0x7f) {
        beaker_log("SECURITY",
                   "canonicalize_path: Rejected unsafe path character.");
        return -1;
      }
    }

    size_t separator_len = output_len > 1 ? 1 : 0;
    if (output_len + separator_len + component_len >= max_len) {
      beaker_log("SECURITY", "canonicalize_path: Path is too long.");
      return -1;
    }
    if (separator_len != 0)
      canonical[output_len++] = '/';
    memcpy(canonical + output_len, component, component_len);
    output_len += component_len;
    canonical[output_len] = '\0';
  }

  return 0;
}

static int parse_urlencoded(const char *data, size_t length,
                            UrlParams *params) {
  const char *cursor = data;
  const char *end = data + length;
  while (cursor < end) {
    const char *pair_end = memchr(cursor, '&', (size_t)(end - cursor));
    if (pair_end == NULL)
      pair_end = end;

    const char *equals = memchr(cursor, '=', (size_t)(pair_end - cursor));
    if (equals != NULL) {
      if (params->count >= MAX_URL_PARAMS) {
        beaker_log("SECURITY", "parse_urlencoded: Too many parameters.");
        return -1;
      }

      UrlParam *param = &params->params[params->count];
      if (url_decode(param->key, sizeof(param->key), cursor,
                     (size_t)(equals - cursor), true, false) != 0 ||
          url_decode(param->value, sizeof(param->value), equals + 1,
                     (size_t)(pair_end - (equals + 1)), true, true) != 0) {
        return -1;
      }
      params->count++;
    }

    if (pair_end == end)
      break;
    cursor = pair_end + 1;
  }
  return 0;
}

bool beaker_parse_form(UrlParams *fields) {
  if (fields == NULL)
    return false;
  fields->count = 0;
  const BeakerRequest *request = &beaker_ctx.request;
  BeakerRequestSpan type;
  if (strcmp(request->method, "POST") != 0 ||
      !beaker_request_header(request, "Content-Type", &type))
    return false;

  static const char media_type[] = "application/x-www-form-urlencoded";
  const char *separator = memchr(type.data, ';', type.length);
  size_t length = separator ? (size_t)(separator - type.data) : type.length;
  while (length &&
         (type.data[length - 1] == ' ' || type.data[length - 1] == '\t'))
    length--;
  if (length != sizeof(media_type) - 1 ||
      strncasecmp(type.data, media_type, length) != 0)
    return false;

  if (parse_urlencoded(request->body.data, request->body.length, fields) != 0) {
    fields->count = 0;
    return false;
  }
  return true;
}

char *beaker_request_path(const BeakerRequest *request, UrlParams *params) {
  if (params == NULL)
    return NULL;
  params->count = 0;
  if (request == NULL || request->target.data == NULL)
    return NULL;
  const char *raw_target = request->target.data;
  size_t target_len = request->target.length;

  const char *query_start = memchr(raw_target, '?', target_len);
  size_t raw_path_len =
      query_start == NULL ? target_len : (size_t)(query_start - raw_target);
  if (raw_path_len == 0 || raw_target[0] != '/') {
    beaker_log("SECURITY", "parse_request_url: Invalid request target.");
    return NULL;
  }

  char decoded_path[MAX_PATH_LEN];
  if (url_decode(decoded_path, sizeof(decoded_path), raw_target, raw_path_len,
                 false, false) != 0) {
    return NULL;
  }

  char canonical_path[MAX_PATH_LEN];
  if (canonicalize_path(canonical_path, decoded_path, sizeof(canonical_path)) !=
      0) {
    return NULL;
  }

  if (query_start != NULL &&
      parse_urlencoded(query_start + 1, target_len - raw_path_len - 1,
                       params) != 0) {
    params->count = 0;
    return NULL;
  }

  char *final_path = strdup(canonical_path);
  if (final_path == NULL)
    beaker_log_errno("parse_request_url: Failed to allocate result path");
  return final_path;
}

char *parse_request_url(const char *request_line, UrlParams *params) {
  if (params == NULL)
    return NULL;
  params->count = 0;
  BeakerRequest request = {0};
  if (request_line == NULL ||
      !parse_request_line(request_line, strnlen(request_line, MAX_REQUEST_SIZE),
                          &request))
    return NULL;
  return beaker_request_path(&request, params);
}

char *get_cookie(const char *cookie_name) {
  BeakerRequestSpan header;
  if (!beaker_is_valid_http_token(cookie_name) ||
      !beaker_request_header(&beaker_ctx.request, "Cookie", &header))
    return NULL;
  const char *cursor = header.data;
  const char *end = cursor + header.length;
  size_t name_length = strlen(cookie_name);
  while (cursor < end) {
    const char *pair_end = memchr(cursor, ';', (size_t)(end - cursor));
    if (pair_end == NULL)
      pair_end = end;
    while (cursor < pair_end && (*cursor == ' ' || *cursor == '\t'))
      cursor++;
    if ((size_t)(pair_end - cursor) > name_length &&
        cursor[name_length] == '=' &&
        memcmp(cursor, cookie_name, name_length) == 0) {
      const char *value = cursor + name_length + 1;
      return strndup(value, (size_t)(pair_end - value));
    }
    cursor = pair_end == end ? end : pair_end + 1;
  }
  return NULL;
}
