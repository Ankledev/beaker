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
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

void set_handler(const char *path, RequestHandler handler) {

  set_method_handler(NULL, path, handler);
}

void set_method_handler(const char *method, const char *path,
                        RequestHandler handler) {
  if (method &&
      (!beaker_is_valid_http_token(method) || strlen(method) >= MAX_METHOD_LEN))
    return;

  if (handler_count < MAX_HANDLERS) {
    snprintf(handlers[handler_count].method, MAX_METHOD_LEN, "%s",
             method ? method : "");

    strncpy(handlers[handler_count].path, path, MAX_PATH_LEN - 1);
    handlers[handler_count].path[MAX_PATH_LEN - 1] = '\0';

    handlers[handler_count].handler = handler;

    handler_count++;
  } else {

    beaker_log("WARN",
               "set_handler: Maximum number of handlers reached. Cannot "
               "register handler for '%s'.\n",
               path);
  }
}

const char *get_mime_type(const char *file_path) {

  const char *ext = strrchr(file_path, '.');
  if (!ext) {
    return "application/octet-stream";
  }
  ext++;

  if (strcmp(ext, "html") == 0 || strcmp(ext, "htm") == 0)
    return "text/html";
  if (strcmp(ext, "css") == 0)
    return "text/css";
  if (strcmp(ext, "js") == 0)
    return "application/javascript";
  if (strcmp(ext, "json") == 0)
    return "application/json";
  if (strcmp(ext, "jpg") == 0 || strcmp(ext, "jpeg") == 0)
    return "image/jpeg";
  if (strcmp(ext, "png") == 0)
    return "image/png";
  if (strcmp(ext, "gif") == 0)
    return "image/gif";
  if (strcmp(ext, "ico") == 0)
    return "image/x-icon";
  if (strcmp(ext, "svg") == 0)
    return "image/svg+xml";
  if (strcmp(ext, "pdf") == 0)
    return "application/pdf";
  if (strcmp(ext, "txt") == 0)
    return "text/plain";

  return "application/octet-stream";
}

bool serve_static_file_with_mime(const char *request_path_relative_to_static,
                                 const char *mime_type) {
  char full_static_path[MAX_PATH_LEN];

  if (request_path_relative_to_static == NULL ||
      strlen(request_path_relative_to_static) == 0) {
    beaker_log("ERROR", "serve_static_file_with_mime: Empty path provided\n");
    return false;
  }

  if (strstr(request_path_relative_to_static, "..") != NULL ||
      strstr(request_path_relative_to_static, "//") != NULL ||
      request_path_relative_to_static[0] == '/') {
    beaker_log("SECURITY", "Attempted directory traversal: %s\n",
               request_path_relative_to_static);
    send_status("403 Forbidden");
    return true;
  }

  snprintf(full_static_path, sizeof(full_static_path), "%s%s", STATIC_DIR,
           request_path_relative_to_static);

  FILE *fp = fopen(full_static_path, "rb");
  if (fp == NULL) {
    beaker_log("ERROR",
               "serve_static_file_with_mime: File '%s' not found or could not "
               "be opened. %s\n",
               full_static_path, strerror(errno));
    return false;
  }

  struct stat st;

  if (fstat(fileno(fp), &st) < 0) {
    beaker_log_errno_format(
        "ERROR", "serve_static_file_with_mime: fstat failed for '%s'.\n",
        full_static_path);
    fclose(fp);
    send_status("500 Internal Server Error");
    return true;
  }

  if (!mime_type || mime_type[0] == '\0') {
    mime_type = get_mime_type(full_static_path);
  }

  if (!beaker_send_content_header("200 OK", mime_type, st.st_size)) {
    fclose(fp);
    return true;
  }

  char file_buffer[BUFFER_SIZE];
  size_t bytes_read;
  bool send_error = false;

  while (!send_error && !feof(fp) && !ferror(fp) &&
         (bytes_read = fread(file_buffer, 1, sizeof(file_buffer), fp)) > 0) {
    if (beaker_send_all(beaker_ctx.client_socket, file_buffer, bytes_read) <
        0) {
      beaker_log_errno_format(
          "ERROR",
          "serve_static_file_with_mime: Failed to send content for '%s'.\n",
          full_static_path);
      send_error = true;
    }
  }

  if (ferror(fp)) {
    beaker_log_errno_format(
        "ERROR", "serve_static_file_with_mime: Failed to read '%s'.\n",
        full_static_path);
    fclose(fp);
    return true;
  }

  fclose(fp);
  return true;
}

bool serve_static_file(const char *request_path_relative_to_static) {
  return serve_static_file_with_mime(request_path_relative_to_static, NULL);
}
