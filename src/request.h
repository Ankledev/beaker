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

#ifndef BEAKER_REQUEST_H
#define BEAKER_REQUEST_H

#include "../beaker.h"

typedef struct {
  const char *data;
  size_t length;
} BeakerRequestSpan;

typedef struct {
  char method[MAX_METHOD_LEN];
  BeakerRequestSpan target;
  BeakerRequestSpan version;
  BeakerRequestSpan headers;
  BeakerRequestSpan body;
} BeakerRequest;

bool beaker_parse_request(const char *buffer, size_t length,
                          BeakerRequest *request);
bool beaker_request_header(const BeakerRequest *request, const char *name,
                           BeakerRequestSpan *value);
char *beaker_request_path(const BeakerRequest *request, UrlParams *params);

#endif
