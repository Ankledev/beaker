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

#include "beaker_globals.h"

RouteHandler handlers[MAX_HANDLERS];

int handler_count = 0;

__thread BeakerRequestContext beaker_ctx = {.client_socket = -1};

void beaker_reset_request_context(int client_socket) {
  beaker_ctx.client_socket = client_socket;
  beaker_ctx.buffer[0] = '\0';
  beaker_ctx.request = (BeakerRequest){0};
  beaker_ctx.info = (RequestInfo){0};
  beaker_ctx.header_value[0] = '\0';
  beaker_clear_response_cookies();
  beaker_ctx.response_status = 0;
  beaker_ctx.response_size = 0;
  beaker_ctx.write_deadline_ms = 0;
}

Locale *locales = NULL;

int locale_count = 0;

int locale_capacity = 0;
