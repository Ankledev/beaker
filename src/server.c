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
#include "request.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define MAX_PENDING_CONNECTIONS 128
#define MAX_WORKERS 1024

static volatile sig_atomic_t g_shutdown_requested = 0;

static void signal_handler(int sig) {
  (void)sig;
  g_shutdown_requested = 1;
}

typedef struct {
  _Atomic(size_t) sequence;
  int socket;
} WorkSlot;

typedef struct {
  _Atomic(size_t) head;
  _Atomic(size_t) tail;
  _Atomic(int) shutdown;
  WorkSlot slots[MAX_PENDING_CONNECTIONS];
  pthread_mutex_t mutex;
  pthread_cond_t cond;
} WorkQueue;

static WorkQueue g_work_queue;

static void work_queue_init(WorkQueue *queue) {
  atomic_store(&queue->head, 0);
  atomic_store(&queue->tail, 0);
  atomic_store(&queue->shutdown, 0);
  for (int i = 0; i < MAX_PENDING_CONNECTIONS; i++) {
    atomic_store(&queue->slots[i].sequence, (size_t)i);
  }
  pthread_mutex_init(&queue->mutex, NULL);
  pthread_cond_init(&queue->cond, NULL);
}

static void work_queue_destroy(WorkQueue *queue) {
  pthread_mutex_destroy(&queue->mutex);
  pthread_cond_destroy(&queue->cond);
}

static int work_queue_push(WorkQueue *queue, int client_socket) {
  size_t tail = atomic_load(&queue->tail);

  for (;;) {
    WorkSlot *slot = &queue->slots[tail % MAX_PENDING_CONNECTIONS];
    size_t seq = atomic_load(&slot->sequence);
    intptr_t diff = (intptr_t)seq - (intptr_t)tail;

    if (diff == 0) {
      if (atomic_compare_exchange_weak(&queue->tail, &tail, tail + 1)) {
        slot->socket = client_socket;
        atomic_store(&slot->sequence, tail + 1);
        pthread_cond_signal(&queue->cond);
        return 0;
      }
    } else if (diff < 0) {
      return -1;
    } else {
      tail = atomic_load(&queue->tail);
    }
  }
}

static int work_queue_pop(WorkQueue *queue) {
  size_t head = atomic_load(&queue->head);

  for (;;) {
    if (atomic_load(&queue->shutdown))
      return -1;

    WorkSlot *slot = &queue->slots[head % MAX_PENDING_CONNECTIONS];
    size_t seq = atomic_load(&slot->sequence);
    intptr_t diff = (intptr_t)seq - (intptr_t)(head + 1);

    if (diff == 0) {
      if (atomic_compare_exchange_weak(&queue->head, &head, head + 1)) {
        int fd = slot->socket;
        atomic_store(&slot->sequence, head + MAX_PENDING_CONNECTIONS);
        return fd;
      }
    } else if (diff < 0) {
      pthread_mutex_lock(&queue->mutex);
      if (!atomic_load(&queue->shutdown) && atomic_load(&queue->head) == head) {
        pthread_cond_wait(&queue->cond, &queue->mutex);
      }
      pthread_mutex_unlock(&queue->mutex);
      head = atomic_load(&queue->head);
    } else {
      head = atomic_load(&queue->head);
    }
  }
}

static int get_optimal_thread_count(void) {
  long cores = sysconf(_SC_NPROCESSORS_ONLN);
  if (cores < 1)
    cores = 1;
  return (int)(cores * 2);
}

void handle_client_connection(int new_socket);

static void *worker_thread(void *arg) {
  (void)arg;
  while (1) {
    int client_socket = work_queue_pop(&g_work_queue);
    if (client_socket < 0) {
      break;
    }
    handle_client_connection(client_socket);
  }
  return NULL;
}

static int initialize_server_socket(const char *ip, int port,
                                    int *server_fd_out,
                                    struct sockaddr_in *address_out) {

  if ((*server_fd_out = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
    beaker_log_errno_format(
        "ERROR", "initialize_server_socket: Failed to create socket.\n");
    return -1;
  }

  int opt = 1;

  if (setsockopt(*server_fd_out, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt))) {
    beaker_log_errno("setsockopt SO_REUSEADDR failed");
  }

// Needed for FreeBSD support. On macOS this allows multiple processes to
// bind the same TCP port, which is surprising for a single-instance server.
#if defined(__FreeBSD__) && defined(SO_REUSEPORT)
  if (setsockopt(*server_fd_out, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt))) {
    beaker_log_errno_format(
        "ERROR", "initialize_server_socket: Failed to set SO_REUSEPORT.\n");
    close(*server_fd_out);
    return -1;
  }
#endif

  address_out->sin_family = AF_INET;
  address_out->sin_addr.s_addr = inet_addr(ip);
  address_out->sin_port = htons(port);

  if (bind(*server_fd_out, (struct sockaddr *)address_out,
           sizeof(*address_out)) < 0) {
    beaker_log_errno_format(
        "ERROR", "initialize_server_socket: Failed to bind socket to %s:%d.\n",
        ip, port);
    close(*server_fd_out);
    return -1;
  }

  if (listen(*server_fd_out, 10) < 0) {
    beaker_log_errno_format(
        "ERROR", "initialize_server_socket: Failed to listen on socket.\n");
    close(*server_fd_out);
    return -1;
  }

  int flags = fcntl(*server_fd_out, F_GETFL, 0);
  if (flags < 0 || fcntl(*server_fd_out, F_SETFL, flags | O_NONBLOCK) < 0) {
    beaker_log_errno("fcntl O_NONBLOCK failed");
    close(*server_fd_out);
    return -1;
  }

  beaker_log("INFO", "listening on %s:%d", ip, port);
  return 0;
}

static void finish_client_connection(const char *method, char *path,
                                     const struct timespec *started_at) {
  struct timespec finished_at;
  clock_gettime(CLOCK_MONOTONIC, &finished_at);
  double duration_ms = (finished_at.tv_sec - started_at->tv_sec) * 1000.0 +
                       (finished_at.tv_nsec - started_at->tv_nsec) / 1000000.0;
  beaker_log_request(beaker_ctx.info.remote_addr, method, path ? path : "-",
                     beaker_ctx.response_status, beaker_ctx.response_size,
                     duration_ms);
  free(path);
  close(beaker_ctx.client_socket);
  beaker_reset_request_context(-1);
}

static void set_remote_address(int new_socket) {
  struct sockaddr_in client_addr = {0};
  socklen_t client_len = sizeof(client_addr);
  if (getpeername(new_socket, (struct sockaddr *)&client_addr, &client_len) !=
          0 ||
      inet_ntop(AF_INET, &client_addr.sin_addr, beaker_ctx.info.remote_addr,
                sizeof(beaker_ctx.info.remote_addr)) == NULL) {
    beaker_ctx.info.remote_addr[0] = '-';
    beaker_ctx.info.remote_addr[1] = '\0';
  }
}

static bool read_client_request(int new_socket) {
  char *buffer = beaker_ctx.buffer;
  size_t bytes_read = 0;
  BeakerRequestReadResult read_result = beaker_read_request_headers(
      new_socket, buffer, sizeof(beaker_ctx.buffer), &bytes_read);
  if (read_result == BEAKER_REQUEST_READ_TIMEOUT) {
    beaker_log("WARN", "handle_client_connection: Request timed out.\n");
    send_status("408 Request Timeout");
    return false;
  }
  if (read_result == BEAKER_REQUEST_BODY_TOO_LARGE) {
    send_status("413 Payload Too Large");
    return false;
  }
  if (read_result == BEAKER_REQUEST_READ_TOO_LARGE) {
    beaker_log("WARN",
               "handle_client_connection: Request headers too large.\n");
    send_status("431 Request Header Fields Too Large");
    return false;
  }
  if (read_result == BEAKER_REQUEST_READ_CLOSED) {
    if (bytes_read > 0) {
      send_status("400 Bad Request");
    }
    return false;
  }
  if (read_result == BEAKER_REQUEST_READ_ERROR) {
    beaker_log_errno_format(
        "ERROR",
        "handle_client_connection: Failed to read from client socket.\n");
    return false;
  }
  if (read_result == BEAKER_REQUEST_READ_INVALID ||
      !beaker_parse_request(buffer, bytes_read, &beaker_ctx.request)) {
    beaker_log("SECURITY",
               "handle_client_connection: Rejected malformed request.");
    send_status("400 Bad Request");
    return false;
  }
  return true;
}

static void send_not_found(void) {
  const char *not_found_html = "<h1>404 Not Found</h1><p>The requested URL "
                               "was not located on this server.</p>";
  beaker_send_html("404 Not Found", not_found_html);
}

static RequestHandler find_request_handler(const char *path, char *allow) {
  RequestHandler best = NULL, fallback = NULL;
  size_t best_len = 0;
  size_t used = 0;
  allow[0] = '\0';
  for (int i = 0; i < handler_count; i++) {
    const RouteHandler *route = &handlers[i];
    size_t len = strlen(route->path);
    if (!len || len < best_len || strncmp(path, route->path, len) != 0 ||
        (path[len] != '\0' && path[len] != '/'))
      continue;

    if (len > best_len) {
      best_len = len;
      best = fallback = NULL;
      used = 0;
      allow[0] = '\0';
    }
    if (best)
      continue;
    if (!route->method[0]) {
      if (!fallback)
        fallback = route->handler;
    } else if (strcmp(route->method, beaker_ctx.request.method) == 0) {
      best = route->handler;
    } else {
      used += snprintf(allow + used, MAX_METHOD_LEN + 2, "%s%s",
                       used ? ", " : "", route->method);
    }
  }
  return best ? best : fallback;
}

static void dispatch_request(const char *path, UrlParams *params) {
  static const char prefix[] = "/static/";
  if (strncmp(path, prefix, sizeof(prefix) - 1) == 0 &&
      serve_static_file(path + sizeof(prefix) - 1)) {
    return;
  }

  char allow[MAX_HANDLERS * (MAX_METHOD_LEN + 2)];
  RequestHandler handler = find_request_handler(path, allow);
  if (handler != NULL) {
    handler(params);
  } else if (allow[0]) {
    beaker_send_status_allow("405 Method Not Allowed", allow);
  } else {
    send_not_found();
  }
}

static char *process_request(void) {
  UrlParams *params = malloc(sizeof(*params));
  if (params == NULL) {
    send_status("500 Internal Server Error");
    return NULL;
  }

  char *path = beaker_request_path(&beaker_ctx.request, params);
  if (path == NULL) {
    beaker_log("ERROR", "handle_client_connection: Could not parse request "
                        "path. Sending 400 Bad Request.\n");
    send_status("400 Bad Request");
  } else {
    dispatch_request(path, params);
  }
  free(params);
  return path;
}

void handle_client_connection(int new_socket) {
  beaker_reset_request_context(new_socket);
  struct timespec started_at;
  clock_gettime(CLOCK_MONOTONIC, &started_at);
  set_remote_address(new_socket);

  char method[sizeof(beaker_ctx.request.method)] = "-";
  char *path = NULL;
  if (read_client_request(new_socket)) {
    memcpy(method, beaker_ctx.request.method, sizeof(method));
    path = process_request();
  }
  finish_client_connection(method, path, &started_at);
}

static int env_number(const char *name, int fallback, int maximum) {
  const char *value = getenv(name);
  if (!value || !*value)
    return fallback;

  char *end;
  long number = strtol(value, &end, 10);
  if (*end || number < 1 || number > maximum) {
    beaker_log("WARN", "ignoring invalid %s", name);
    return fallback;
  }
  return (int)number;
}

static void apply_server_env(const char **ip, int *port, int *workers) {
  const char *host = getenv("BEAKER_HOST");
  if (host && *host) {
    struct in_addr parsed;
    if (inet_pton(AF_INET, host, &parsed) == 1)
      *ip = host;
    else
      beaker_log("WARN", "ignoring invalid BEAKER_HOST");
  }
  *port = env_number("BEAKER_PORT", *port, 65535);
  *workers = env_number("BEAKER_WORKERS", *workers, MAX_WORKERS);
}

int beaker_run(const char *ip, int port) {
  beaker_run_with_threads(ip, port, 0);
  return 0;
}

void beaker_run_with_threads(const char *ip, int port, int num_workers) {
  int server_fd;
  struct sockaddr_in address;
  int addrlen = sizeof(address);

  g_shutdown_requested = 0;

  struct sigaction sa;
  sa.sa_handler = signal_handler;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0;
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);

  apply_server_env(&ip, &port, &num_workers);
  if (num_workers <= 0) {
    num_workers = get_optimal_thread_count();
  } else if (num_workers > MAX_WORKERS) {
    num_workers = MAX_WORKERS;
  }

  if (initialize_server_socket(ip, port, &server_fd, &address) != 0) {
    return;
  }

  work_queue_init(&g_work_queue);

  pthread_t threads[num_workers];
  for (int i = 0; i < num_workers; i++) {
    int error = pthread_create(&threads[i], NULL, worker_thread, NULL);
    if (error) {
      beaker_log("ERROR", "worker creation failed: %s", strerror(error));
      num_workers = i;
      break;
    }
  }

  beaker_log("DEBUG", "started %d worker threads", num_workers);

  struct pollfd pfd = {.fd = server_fd, .events = POLLIN};

  while (num_workers && !g_shutdown_requested) {
    int ret = poll(&pfd, 1, 1000);
    if (ret < 0) {
      if (errno == EINTR)
        continue;
      beaker_log_errno("poll failed");
      break;
    }
    if (ret == 0)
      continue;

    int new_socket;
    while ((new_socket = accept(server_fd, (struct sockaddr *)&address,
                                (socklen_t *)&addrlen)) >= 0) {
      if (beaker_configure_client_socket(new_socket) < 0) {
        beaker_log_errno("failed to configure client socket");
        close(new_socket);
        continue;
      }
      if (work_queue_push(&g_work_queue, new_socket) < 0) {
        beaker_log("WARN", "work queue full; rejecting connection");
        const char *busy_response =
            "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\n\r\n";
        beaker_reset_write_deadline();
        if (beaker_send_all(new_socket, busy_response, strlen(busy_response)) <
            0) {
          beaker_log_errno("failed to send busy response");
        }
        close(new_socket);
      }
    }
  }

  beaker_log("INFO", "shutting down");

  atomic_store(&g_work_queue.shutdown, 1);
  pthread_cond_broadcast(&g_work_queue.cond);

  for (int i = 0; i < num_workers; i++) {
    pthread_join(threads[i], NULL);
  }

  work_queue_destroy(&g_work_queue);
  close(server_fd);
}

const char *beaker_get_remote_addr(void) { return beaker_ctx.info.remote_addr; }
