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

#ifndef BEAKER_GLOBALS_H
#define BEAKER_GLOBALS_H

#include "request.h"
#include <stdint.h>
#include <stdatomic.h>
#include <stddef.h>

#define MAX_REQUEST_SIZE 65536

#ifndef BEAKER_REQUEST_HEADER_TIMEOUT_MS
#define BEAKER_REQUEST_HEADER_TIMEOUT_MS 5000
#endif

#ifndef BEAKER_RESPONSE_WRITE_TIMEOUT_MS
#define BEAKER_RESPONSE_WRITE_TIMEOUT_MS 30000
#endif

typedef enum {
  BEAKER_REQUEST_READ_OK = 0,
  BEAKER_REQUEST_READ_CLOSED,
  BEAKER_REQUEST_READ_TIMEOUT,
  BEAKER_REQUEST_READ_TOO_LARGE,
  BEAKER_REQUEST_READ_INVALID,
  BEAKER_REQUEST_BODY_TOO_LARGE,
  BEAKER_REQUEST_READ_ERROR,
} BeakerRequestReadResult;

void beaker_send_status_allow(const char *status_line, const char *allow);

extern RouteHandler handlers[MAX_HANDLERS];

extern int handler_count;

typedef struct {
  int client_socket;
  char buffer[MAX_REQUEST_SIZE];
  BeakerRequest request;
  RequestInfo info;
  char header_value[MAX_VALUE_LEN];
  Cookie cookies[MAX_COOKIES];
  int cookie_count;
  int response_status;
  size_t response_size;
  int64_t write_deadline_ms;
} BeakerRequestContext;

extern __thread BeakerRequestContext beaker_ctx;

void beaker_reset_request_context(int client_socket);

void beaker_log(const char *level, const char *format, ...);

void beaker_log_errno_format(const char *level, const char *format, ...);

void beaker_log_errno(const char *message);

void beaker_log_request(const char *remote_addr, const char *method,
                        const char *path, int status, size_t response_size,
                        double duration_ms);

bool beaker_send_content_header(const char *status, const char *mime_type,
                                size_t length);
void beaker_send_html(const char *status, const char *html);
void beaker_clear_response_cookies(void);

BeakerRequestReadResult beaker_parse_headers(const char *buffer, size_t length,
                                             BeakerRequest *request);
BeakerRequestReadResult beaker_read_request_headers(int socket, char *buffer,
                                                    size_t buffer_size,
                                                    size_t *bytes_read);

int beaker_configure_client_socket(int socket);

int beaker_send_all(int socket, const void *buffer, size_t length);

void beaker_reset_write_deadline(void);

bool beaker_is_valid_http_token(const char *value);

bool beaker_is_valid_http_token_span(const char *value, size_t length);

bool beaker_is_valid_header_value(const char *value);

extern Locale *locales;

extern int locale_count;

extern int locale_capacity;

#endif
