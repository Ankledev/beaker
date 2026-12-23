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

#include "../beaker.h"
#include "beaker_globals.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define COOKIE_HEADER_SIZE (MAX_KEY_LEN * 2 + MAX_VALUE_LEN * 2 + 128)
#define COOKIE_HEADERS_SIZE (MAX_COOKIES * COOKIE_HEADER_SIZE)
#define RESPONSE_HEADER_OVERHEAD 256
#define RESPONSE_HEADER_SIZE                                                   \
  (COOKIE_HEADERS_SIZE + MAX_REQUEST_SIZE + RESPONSE_HEADER_OVERHEAD)

static bool is_http_token_char(unsigned char c) {
  if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
      (c >= 'a' && c <= 'z')) {
    return true;
  }

  return c == '!' || c == '#' || c == '$' || c == '%' || c == '&' ||
         c == '\'' || c == '*' || c == '+' || c == '-' || c == '.' ||
         c == '^' || c == '_' || c == '`' || c == '|' || c == '~';
}

bool beaker_is_valid_http_token(const char *value) {
  if (value == NULL) {
    return false;
  }

  return beaker_is_valid_http_token_span(value, strlen(value));
}

bool beaker_is_valid_http_token_span(const char *value, size_t length) {
  if (value == NULL || length == 0)
    return false;

  for (size_t i = 0; i < length; i++) {
    if (!is_http_token_char((unsigned char)value[i])) {
      return false;
    }
  }
  return true;
}

bool beaker_is_valid_header_value(const char *value) {
  if (value == NULL) {
    return false;
  }

  for (size_t i = 0; value[i] != '\0'; i++) {
    unsigned char c = (unsigned char)value[i];
    if (c < 0x20 || c == 0x7f) {
      return false;
    }
  }
  return true;
}

static bool is_valid_cookie_value(const char *value) {
  if (value == NULL) {
    return false;
  }

  for (size_t i = 0; value[i] != '\0'; i++) {
    unsigned char c = (unsigned char)value[i];
    if (!(c == 0x21 || (c >= 0x23 && c <= 0x2b) || (c >= 0x2d && c <= 0x3a) ||
          (c >= 0x3c && c <= 0x5b) || (c >= 0x5d && c <= 0x7e))) {
      return false;
    }
  }
  return true;
}

static bool is_valid_cookie_attribute(const char *value) {
  return value == NULL ||
         (beaker_is_valid_header_value(value) && strchr(value, ';') == NULL);
}

static bool parse_status_line(const char *status_line, int *status_code) {
  if (status_line == NULL || status_code == NULL)
    return false;

  size_t status_line_len = strlen(status_line);
  if (status_line_len < 5 || status_line_len >= 128 || status_line[0] < '0' ||
      status_line[0] > '9' || status_line[1] < '0' || status_line[1] > '9' ||
      status_line[2] < '0' || status_line[2] > '9' || status_line[3] != ' ' ||
      status_line[4] == '\0' || !beaker_is_valid_header_value(status_line)) {
    return false;
  }

  int code = (status_line[0] - '0') * 100 + (status_line[1] - '0') * 10 +
             (status_line[2] - '0');
  if (code < 100 || code > 599) {
    return false;
  }

  *status_code = code;
  return true;
}

static int format_cookie_header(char *buffer, size_t size,
                                const Cookie *cookie) {
  return snprintf(
      buffer, size, "Set-Cookie: %s=%s%s%s%s%s%s%s\r\n", cookie->name,
      cookie->value, cookie->expires[0] ? "; Expires=" : "", cookie->expires,
      cookie->path[0] ? "; Path=" : "", cookie->path,
      cookie->http_only ? "; HttpOnly" : "", cookie->secure ? "; Secure" : "");
}

typedef struct {
  const char *status;
  const char *mime_type;
  size_t length;
  const char *location;
} Response;

static int format_response_prefix(char *buffer, size_t size,
                                  const Response *response) {
  if (response->location != NULL)
    return snprintf(buffer, size, "HTTP/1.1 %s\r\nLocation: %s\r\n",
                    response->status, response->location);

  return snprintf(buffer, size,
                  "HTTP/1.1 %s\r\n"
                  "Content-Type: %s\r\n"
                  "Content-Length: %zu\r\n",
                  response->status, response->mime_type, response->length);
}

static size_t build_response_header(char *header, size_t capacity,
                                    const Response *response) {
  static const char ending[] = "Connection: close\r\n\r\n";
  int length = format_response_prefix(header, capacity, response);
  if (length < 0 || (size_t)length >= capacity)
    return 0;

  size_t offset = (size_t)length;
  for (int i = 0; i < beaker_ctx.cookie_count; i++) {
    length = format_cookie_header(header + offset, capacity - offset,
                                  &beaker_ctx.cookies[i]);
    if (length < 0 || (size_t)length >= capacity - offset)
      return 0;
    offset += (size_t)length;
  }

  if (sizeof(ending) > capacity - offset)
    return 0;
  memcpy(header + offset, ending, sizeof(ending));
  return offset + sizeof(ending) - 1;
}

void beaker_clear_response_cookies(void) {
  memset(beaker_ctx.cookies, 0, sizeof(beaker_ctx.cookies));
  beaker_ctx.cookie_count = 0;
}

void send_status(const char *status_line) {
  beaker_send_status_allow(status_line, NULL);
}

void beaker_send_status_allow(const char *status_line, const char *allow) {
  if (beaker_ctx.client_socket == -1) {
    beaker_log("ERROR",
               "send_status: No client socket set. Cannot send response.\n");
    return;
  }

  int status_code;
  if (!parse_status_line(status_line, &status_code)) {
    beaker_log("SECURITY", "send_status: Rejected invalid HTTP status line.");
    status_line = "500 Internal Server Error";
    status_code = 500;
  }

  char http_response[BUFFER_SIZE];
  beaker_ctx.response_status = status_code;
  beaker_ctx.response_size = 0;
  int response_length = snprintf(http_response, sizeof(http_response),
                                 "HTTP/1.1 %s\r\n"
                                 "%s%s%s"
                                 "Content-Length: 0\r\n"
                                 "Connection: close\r\n"
                                 "\r\n",
                                 status_line, allow ? "Allow: " : "",
                                 allow ? allow : "", allow ? "\r\n" : "");
  if (response_length < 0 || (size_t)response_length >= sizeof(http_response)) {
    beaker_log("ERROR", "send_status: Failed to construct HTTP status.");
    return;
  }

  if (beaker_send_all(beaker_ctx.client_socket, http_response,
                      strlen(http_response)) < 0) {
    beaker_log_errno_format("ERROR",
                            "send_status: Failed to send HTTP status.\n");
  }
}

static bool send_header(const Response *response) {
  if (beaker_ctx.client_socket == -1) {
    beaker_log("ERROR", "No client socket set. Cannot send response.");
    return false;
  }

  int status_code;
  if (!parse_status_line(response->status, &status_code) ||
      (response->location == NULL &&
       (!beaker_is_valid_header_value(response->mime_type) ||
        response->mime_type[0] == '\0' ||
        strlen(response->mime_type) >= MAX_VALUE_LEN))) {
    beaker_log("SECURITY", "Rejected invalid response status or MIME type.");
    beaker_clear_response_cookies();
    send_status("500 Internal Server Error");
    return false;
  }

  char local_header[512];
  size_t value_length =
      strlen(response->location ? response->location : response->mime_type);
  int count = beaker_ctx.cookie_count;
  if (count < 0 || count > MAX_COOKIES ||
      value_length >= RESPONSE_HEADER_SIZE) {
    beaker_clear_response_cookies();
    send_status("500 Internal Server Error");
    return false;
  }

  size_t capacity =
      RESPONSE_HEADER_OVERHEAD + value_length + count * COOKIE_HEADER_SIZE;
  if (capacity > RESPONSE_HEADER_SIZE)
    capacity = RESPONSE_HEADER_SIZE;
  char *header =
      capacity <= sizeof(local_header) ? local_header : malloc(capacity);
  size_t length =
      header ? build_response_header(header, capacity, response) : 0;
  beaker_clear_response_cookies();
  if (length == 0) {
    if (header != local_header)
      free(header);
    beaker_log("ERROR", "Failed to construct HTTP header.");
    send_status("500 Internal Server Error");
    return false;
  }

  beaker_ctx.response_status = status_code;
  beaker_ctx.response_size = response->length;
  int result = beaker_send_all(beaker_ctx.client_socket, header, length);
  if (header != local_header)
    free(header);
  if (result < 0) {
    beaker_log_errno_format("ERROR", "Failed to send HTTP header.");
    return false;
  }
  return true;
}

bool beaker_send_content_header(const char *status, const char *mime_type,
                                size_t length) {
  Response response = {
      .status = status, .mime_type = mime_type, .length = length};
  return send_header(&response);
}

static bool send_content(const char *status, const char *mime_type,
                         const char *data, size_t length) {
  if (!beaker_send_content_header(status, mime_type, length))
    return false;

  if (beaker_send_all(beaker_ctx.client_socket, data, length) < 0) {
    beaker_log_errno_format("ERROR", "Failed to send HTTP body.");
    return false;
  }
  return true;
}

bool serve_data(const char *data, size_t size, const char *mime_type) {
  if (data == NULL || size == 0) {
    beaker_log("ERROR", "serve_data: Invalid data or size.");
    return false;
  }
  return send_content("200 OK", mime_type, data, size);
}

void beaker_send_html(const char *status, const char *html) {
  send_content(status, "text/html; charset=UTF-8", html, strlen(html));
}

void send_response(const char *html) { beaker_send_html("200 OK", html); }

void send_redirect(const char *location) {

  if (beaker_ctx.client_socket == -1) {
    beaker_log("ERROR",
               "send_redirect: No client socket set. Cannot send redirect.\n");
    return;
  }

  if (location == NULL || location[0] == '\0' ||
      !beaker_is_valid_header_value(location)) {
    beaker_log("SECURITY", "send_redirect: Rejected invalid Location value.");
    beaker_clear_response_cookies();
    send_status("500 Internal Server Error");
    return;
  }

  Response response = {.status = "302 Found", .location = location};
  send_header(&response);
}

void set_cookie(const char *name, const char *value, const char *expires,
                const char *path, bool http_only, bool secure) {

  if (!beaker_is_valid_http_token(name) || !is_valid_cookie_value(value) ||
      !is_valid_cookie_attribute(expires) || !is_valid_cookie_attribute(path) ||
      strlen(name) >= MAX_KEY_LEN || strlen(value) >= MAX_VALUE_LEN ||
      (expires != NULL && strlen(expires) >= MAX_VALUE_LEN) ||
      (path != NULL && strlen(path) >= MAX_KEY_LEN)) {
    beaker_log("SECURITY", "set_cookie: Rejected invalid cookie data.");
    return;
  }

  if (beaker_ctx.cookie_count >= MAX_COOKIES) {
    beaker_log("WARN",
               "set_cookie: Maximum number of cookies to set reached. Cannot "
               "set cookie '%s'.\n",
               name);
    return;
  }

  Cookie *new_cookie = &beaker_ctx.cookies[beaker_ctx.cookie_count];

  strncpy(new_cookie->name, name, MAX_KEY_LEN - 1);
  new_cookie->name[MAX_KEY_LEN - 1] = '\0';

  strncpy(new_cookie->value, value, MAX_VALUE_LEN - 1);
  new_cookie->value[MAX_VALUE_LEN - 1] = '\0';

  if (expires && strlen(expires) > 0) {
    strncpy(new_cookie->expires, expires, MAX_VALUE_LEN - 1);
    new_cookie->expires[MAX_VALUE_LEN - 1] = '\0';
  } else {
    new_cookie->expires[0] = '\0';
  }

  if (path && strlen(path) > 0) {
    strncpy(new_cookie->path, path, MAX_KEY_LEN - 1);
    new_cookie->path[MAX_KEY_LEN - 1] = '\0';
  } else {
    new_cookie->path[0] = '\0';
  }

  new_cookie->http_only = http_only;
  new_cookie->secure = secure;

  beaker_ctx.cookie_count++;
}
