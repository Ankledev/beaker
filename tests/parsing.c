#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../src/server.c"

static void parsing_boundaries(void) {
  BeakerRequest request;
  BeakerRequestSpan value;
  const char minimal[] = "GET / HTTP/1.1\r\n\r\n";
  for (size_t n = 0; n < sizeof(minimal) - 1; n++)
    assert(!beaker_parse_request(minimal, n, &request));
  assert(beaker_parse_request(minimal, sizeof(minimal) - 1, &request));
  assert(!beaker_parse_request(minimal, sizeof(minimal) - 1, NULL));
  const char binary[] = "POST / HTTP/1.1\r\ncOnTeNt-LeNgTh: \t003 \r\n\r\na\0b";
  assert(beaker_parse_request(binary, sizeof(binary) - 1, &request));
  assert(request.body.length == 3 && memcmp(request.body.data, "a\0b", 3) == 0);
  for (size_t i = 1; i <= 3; i++) {
    assert(!beaker_parse_request(binary, sizeof(binary) - 1 - i, &request));
    assert(request.body.data == NULL && request.body.length == 0);
  }
  const char *invalid[] = {"",
                           " ",
                           "+1",
                           "-1",
                           "1x",
                           "1 0",
                           "1, 1",
                           "18446744073709551616",
                           "1\r\ncontent-length: 1",
                           "1\r\nTransfer-Encoding: chunked"};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
    char raw[128];
    int n =
        snprintf(raw, sizeof(raw),
                 "POST / HTTP/1.1\r\nContent-Length: %s\r\n\r\nx", invalid[i]);
    assert(n > 0 && (size_t)n < sizeof(raw));
    assert(!beaker_parse_request(raw, (size_t)n, &request));
  }
  size_t length;
  beaker_set_request_buffer("POST / HTTP/1.1\r\nContent-Length: 2\r\n\r\nabc");
  assert(memcmp(beaker_get_body(&length), "ab", 2) == 0 && length == 2);
  beaker_set_request_buffer("POST / HTTP/1.1\r\nContent-Length: 0\r\n\r\nx");
  assert(beaker_get_body(&length) != NULL && length == 0);
  const char headers[] = "GET / HTTP/1.1\r\nEmpty: \t\r\nX: a\r\nx: b\r\n\r\n";
  assert(beaker_parse_request(headers, sizeof(headers) - 1, &request));
  assert(beaker_request_header(&request, "Empty", &value) && value.length == 0);
  assert(!beaker_request_header(&request, "X", &value));
  assert(value.data == NULL && value.length == 0);
  assert(!beaker_request_header(&request, "bad name", &value));
  const char nul_header[] = "GET / HTTP/1.1\r\nX: a\0b\r\n\r\n";
  assert(!beaker_parse_request(nul_header, sizeof(nul_header) - 1, &request));
  char large[MAX_REQUEST_SIZE];
  memset(large, 'a', sizeof(large));
  memcpy(large, minimal, sizeof(minimal) - 1);
  assert(beaker_parse_request(large, sizeof(large) - 1, &request));
  assert(request.body.length == 0);
  assert(!beaker_parse_request(large, sizeof(large), &request));
}

static void url_boundaries(void) {
  const char *targets[] = {"/", "/a/", "/a%2fb", "/a+b", "/a/..", "/%2e/a"};
  const char *expected[] = {"/", "/a", "/a/b", "/a+b", "/", "/a"};
  UrlParams params;
  for (size_t i = 0; i < sizeof(targets) / sizeof(*targets); i++) {
    BeakerRequest request = {.target = {targets[i], strlen(targets[i])}};
    char *path = beaker_request_path(&request, &params);
    assert(path != NULL && strcmp(path, expected[i]) == 0);
    free(path);
  }
  char *path =
      parse_request_url("GET /?q=one&q=two&flag&x=%0D%0A HTTP/1.1", &params);
  assert(path != NULL && params.count == 3);
  assert(strcmp(params.params[0].value, "one") == 0);
  assert(strcmp(params.params[1].value, "two") == 0);
  assert(strcmp(params.params[2].value, "\r\n") == 0);
  free(path);
  char target[MAX_PATH_LEN + 1];
  memset(target, 'a', sizeof(target));
  target[0] = '/';
  BeakerRequest request = {.target = {target, MAX_PATH_LEN - 1}};
  path = beaker_request_path(&request, &params);
  assert(path != NULL && strlen(path) == MAX_PATH_LEN - 1);
  free(path);
  request.target.length++;
  assert(beaker_request_path(&request, &params) == NULL);
  char query[2 + (MAX_URL_PARAMS + 1) * 4] = "/?";
  for (int i = 0; i <= MAX_URL_PARAMS; i++) {
    memcpy(query + 2 + i * 4, "q=x&", 4);
    request.target = (BeakerRequestSpan){query, 2 + (size_t)(i + 1) * 4};
    path = beaker_request_path(&request, &params);
    if (i < MAX_URL_PARAMS) {
      assert(path != NULL && params.count == i + 1);
      free(path);
    } else {
      assert(path == NULL && params.count == 0);
    }
  }
}

static void parameter_lengths(void) {
  char target[MAX_VALUE_LEN + MAX_KEY_LEN + 8];
  UrlParams params;
  for (int key = 0; key < 2; key++) {
    size_t limit = key ? MAX_KEY_LEN : MAX_VALUE_LEN;
    for (size_t length = limit - 1; length <= limit; length++) {
      memcpy(target, "/?", 2);
      size_t used = 2;
      if (!key) {
        memcpy(target + used, "q=", 2);
        used += 2;
      }
      memset(target + used, 'a', length);
      used += length;
      if (key)
        target[used++] = '=';
      BeakerRequest request = {.target = {target, used}};
      char *path = beaker_request_path(&request, &params);
      if (length < limit) {
        assert(path != NULL && params.count == 1);
        assert(strlen(key ? params.params[0].key : params.params[0].value) ==
               length);
        free(path);
      } else {
        assert(path == NULL && params.count == 0);
      }
    }
  }
  const char *invalid[] = {"G@T / HTTP/1.1\r\n\r\n", "GET\t / HTTP/1.1\r\n\r\n",
                           "ABCDEFGHIJKLMNOP / HTTP/1.1\r\n\r\n"};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
    BeakerRequest request;
    assert(!beaker_parse_request(invalid[i], strlen(invalid[i]), &request));
  }
}

static void form_boundaries(void) {
  UrlParams fields;
  assert(!beaker_parse_form(NULL));
  beaker_set_request_buffer(
      "POST / HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\n"
      "Content-Length: 0\r\n\r\n");
  assert(beaker_parse_form(&fields) && fields.count == 0);
  beaker_set_request_buffer(
      "POST / HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\n"
      "Content-Length: 7\r\n\r\na=b&c=%");
  assert(!beaker_parse_form(&fields) && fields.count == 0);
  beaker_set_request_buffer(
      "POST / HTTP/1.1\r\nContent-Type: application/json\r\n"
      "Content-Length: 3\r\n\r\na=b");
  assert(!beaker_parse_form(&fields) && fields.count == 0);
}

int main(void) {
  form_boundaries();
  BeakerRequest request;
  BeakerRequestSpan value;
  const char raw[] =
      "POST /items?q=a+b HTTP/1.1\r\nHost: example.test\r\nX-Test: \t value "
      "\t\r\nContent-Length: 4\r\n\r\nbody";
  assert(beaker_parse_request(raw, sizeof(raw) - 1, &request));
  assert(strcmp(request.method, "POST") == 0);
  assert(request.body.length == 4);
  assert(memcmp(request.body.data, "body", 4) == 0);
  assert(beaker_request_header(&request, "x-test", &value));
  assert(value.length == 5 && memcmp(value.data, "value", 5) == 0);
  assert(!beaker_request_header(&request, "missing", &value));
  const char *invalid[] = {"GET / HTTP/1.1\n\n", "GET  HTTP/1.1\r\n\r\n",
                           "GET / HTTP/1.1\r\nBad Header: x\r\n\r\n",
                           "GET / HTTP/1.1\r\nHost: a\r\nhost: b\r\n\r\n",
                           "GET / HTTP/1.1\r\nHost: a\r\n"};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++)
    assert(!beaker_parse_request(invalid[i], strlen(invalid[i]), &request));
  assert(!beaker_parse_request(NULL, 0, &request));
  UrlParams params;
  char *path =
      parse_request_url("GET /a//b/../c%20d?q=a+b&empty= HTTP/1.1", &params);
  assert(path != NULL && strcmp(path, "/a/c d") == 0);
  assert(params.count == 2);
  assert(strcmp(params.params[0].key, "q") == 0);
  assert(strcmp(params.params[0].value, "a b") == 0);
  assert(strcmp(params.params[1].value, "") == 0);
  free(path);
  const char *bad_paths[] = {
      "GET /../secret HTTP/1.1", "GET /%00 HTTP/1.1",
      "GET /%zz HTTP/1.1",       "GET /% HTTP/1.1",
      "GET /?q=%00 HTTP/1.1",    "GET relative HTTP/1.1"};
  for (size_t i = 0; i < sizeof(bad_paths) / sizeof(*bad_paths); i++)
    assert(parse_request_url(bad_paths[i], &params) == NULL);
  parameter_lengths();
  parsing_boundaries();
  url_boundaries();
  puts("Parsing tests passed");
  return 0;
}
