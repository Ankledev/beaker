#include <assert.h>
#include <sys/stat.h>
#include "../src/server.c"

static int pair[2];
static char response[8192];

static void begin(void) {
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  assert(beaker_configure_client_socket(pair[0]) == 0);
  beaker_reset_request_context(pair[0]);
}

static void finish(const char *status, const char *body) {
  assert(shutdown(pair[0], SHUT_WR) == 0);
  size_t used = 0;
  ssize_t n;
  while ((n = recv(pair[1], response + used, sizeof(response) - used - 1, 0)) >
         0) {
    used += (size_t)n;
    assert(used < sizeof(response) - 1);
  }
  assert(n == 0);
  response[used] = '\0';
  assert(strncmp(response, status, strlen(status)) == 0);
  char *payload = strstr(response, "\r\n\r\n");
  assert(payload != NULL);
  payload += 4;
  char length[64];
  assert(snprintf(length, sizeof(length), "Content-Length: %zu\r\n",
                  strlen(payload)) > 0);
  assert(strstr(response, length) != NULL);
  if (body != NULL)
    assert(strcmp(payload, body) == 0);
  assert(close(pair[0]) == 0);
  assert(close(pair[1]) == 0);
}

static int hello(UrlParams *params) {
  assert(params->count == 0);
  send_response("hello");
  return 0;
}

static int submit(UrlParams *query) {
  UrlParams fields;
  assert(beaker_parse_form(&fields));
  assert(query->count == 1 && strcmp(query->params[0].key, "q") == 0);
  assert(strcmp(query->params[0].value, "url") == 0);
  assert(fields.count == 2 && strcmp(fields.params[0].key, "q") == 0);
  assert(strcmp(fields.params[0].value, "a b&") == 0);
  assert(strcmp(fields.params[1].key, "x") == 0);
  assert(strcmp(fields.params[1].value, "") == 0);
  size_t length;
  const char *body = beaker_get_body(&length);
  assert(length == 11 && memcmp(body, "q=a+b%26&x=", length) == 0);
  send_status("201 Created");
  return 0;
}

static int create(UrlParams *params) {
  (void)params;
  send_status("201 Created");
  return 0;
}

static void request(const char *raw, const char *status, const char *body) {
  begin();
  beaker_set_request_buffer(raw);
  free(process_request());
  finish(status, body);
}

static void method_routes(void) {
  set_method_handler("POST", "/submit", submit);
  request("POST /submit?q=url HTTP/1.1\r\n"
          "Content-Type: Application/X-WWW-Form-Urlencoded ; charset=UTF-8\r\n"
          "Content-Length: 11\r\n\r\nq=a+b%26&x=&ignored=yes",
          "HTTP/1.1 201 Created\r\n", "");
  set_handler("/api", hello);
  set_method_handler("POST", "/api", create);
  set_method_handler("POST", "/api", hello);
  request("POST /api HTTP/1.1\r\n\r\n", "HTTP/1.1 201 Created\r\n", "");
  request("GET /api HTTP/1.1\r\n\r\n", "HTTP/1.1 200 OK\r\n", "hello");
  set_method_handler("GET", "/api/items", hello);
  set_method_handler("POST", "/api/items", create);
  request("GET /api/items HTTP/1.1\r\n\r\n", "HTTP/1.1 200 OK\r\n", "hello");
  request("POST /api/items HTTP/1.1\r\n\r\n", "HTTP/1.1 201 Created\r\n", "");
  request("DELETE /api/items/42 HTTP/1.1\r\n\r\n",
          "HTTP/1.1 405 Method Not Allowed\r\n", "");
  assert(strstr(response, "\r\nAllow: GET, POST\r\n") != NULL);
  request("POST /unknown HTTP/1.1\r\n\r\n", "HTTP/1.1 404 Not Found\r\n", NULL);
}

int main(void) {
  method_routes();
  UrlParams params = {0};
  set_handler("/hello", hello);
  begin();
  set_cookie("session", "abc", NULL, "/", true, true);
  dispatch_request("/hello", &params);
  finish("HTTP/1.1 200 OK\r\n", "hello");
  assert(strstr(response, "Content-Type: text/html; charset=UTF-8\r\n") !=
         NULL);
  assert(strstr(response,
                "Set-Cookie: session=abc; Path=/; HttpOnly; Secure\r\n") !=
         NULL);
  begin();
  assert(beaker_ctx.cookie_count == 0);
  dispatch_request("/missing", &params);
  finish("HTTP/1.1 404 Not Found\r\n", NULL);
  assert(strstr(response, "Set-Cookie:") == NULL);
  begin();
  send_status("200 OK\r\nInjected: yes");
  finish("HTTP/1.1 500 Internal Server Error\r\n", "");
  assert(strstr(response, "Injected:") == NULL);
  begin();
  assert(!serve_data("x", 1, "text/plain\r\nInjected: yes"));
  finish("HTTP/1.1 500 Internal Server Error\r\n", "");
  int cwd = open(".", O_RDONLY);
  assert(cwd >= 0);
  char directory[] = "/tmp/beaker-tests-XXXXXX";
  assert(mkdtemp(directory) != NULL);
  assert(chdir(directory) == 0);
  assert(mkdir("static", 0700) == 0);
  FILE *file = fopen("static/test.txt", "wb");
  assert(file != NULL);
  assert(fwrite("fixture", 1, 7, file) == 7);
  assert(fclose(file) == 0);
  file = fopen("static/empty.txt", "wb");
  assert(file != NULL && fclose(file) == 0);
  begin();
  dispatch_request("/static/test.txt", &params);
  finish("HTTP/1.1 200 OK\r\n", "fixture");
  assert(strstr(response, "Content-Type: text/plain\r\n") != NULL);
  begin();
  assert(serve_static_file("empty.txt"));
  finish("HTTP/1.1 200 OK\r\n", "");
  begin();
  dispatch_request("/static/missing.txt", &params);
  finish("HTTP/1.1 404 Not Found\r\n", NULL);
  const char *unsafe[] = {"../secret", "/absolute", "a//b"};
  for (size_t i = 0; i < sizeof(unsafe) / sizeof(*unsafe); i++) {
    begin();
    assert(serve_static_file(unsafe[i]));
    finish("HTTP/1.1 403 Forbidden\r\n", "");
  }
  assert(strcmp(get_mime_type("a.json"), "application/json") == 0);
  assert(strcmp(get_mime_type("unknown"), "application/octet-stream") == 0);
  assert(unlink("static/test.txt") == 0);
  assert(unlink("static/empty.txt") == 0);
  assert(rmdir("static") == 0);
  assert(fchdir(cwd) == 0 && close(cwd) == 0);
  assert(rmdir(directory) == 0);
  beaker_set_request_buffer(
      "GET / HTTP/1.1\r\n"
      "Cookie: a=one;; \t; ab; abc=x; ab=two=2; empty=\r\nX: old\r\n\r\n");
  char *cookie = get_cookie("ab");
  assert(cookie != NULL && strcmp(cookie, "two=2") == 0);
  free(cookie);
  cookie = get_cookie("empty");
  assert(cookie != NULL && cookie[0] == '\0');
  free(cookie);
  assert(get_cookie("missing") == NULL);
  assert(strcmp(beaker_get_header("X"), "old") == 0);
  set_cookie("pending", "value", NULL, NULL, false, false);
  beaker_reset_request_context(-1);
  assert(beaker_ctx.cookie_count == 0 && beaker_ctx.response_status == 0);
  assert(beaker_ctx.response_size == 0 && beaker_ctx.write_deadline_ms == 0);
  assert(get_cookie("ab") == NULL && beaker_get_header("X")[0] == '\0');
  puts("Response and isolation tests passed");
  return 0;
}
