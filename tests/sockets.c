#include <assert.h>
#include "../src/server.c"

static void *write_chunks(void *argument) {
  int socket = *(int *)argument;
  const char *chunks[] = {
      "GET / HTTP/1.1\r\n", "Content-Len", "gth: 4\r\n\r", "\nb", "od", "y"};
  for (size_t i = 0; i < sizeof(chunks) / sizeof(*chunks); i++) {
    assert(beaker_send_all(socket, chunks[i], strlen(chunks[i])) == 0);
    struct timespec delay = {.tv_nsec = 2000000};
    nanosleep(&delay, NULL);
  }
  return NULL;
}

static void open_pair(int pair[2]) {
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  assert(beaker_configure_client_socket(pair[0]) == 0);
  assert(beaker_configure_client_socket(pair[1]) == 0);
}

static void body_reads(void) {
  const char raw[] = "POST / HTTP/1.1\r\nContent-Length: 3\r\n\r\na\0b";
  char buffer[sizeof(raw)];
  size_t count;
  int pair[2];
  const struct {
    size_t sent;
    size_t capacity;
    bool close_write;
    BeakerRequestReadResult expected;
  } cases[] = {
      {sizeof(raw) - 1, sizeof(buffer), false, BEAKER_REQUEST_READ_OK},
      {sizeof(raw) - 1, sizeof(buffer) - 1, false,
       BEAKER_REQUEST_BODY_TOO_LARGE},
      {sizeof(raw) - 2, sizeof(buffer), true, BEAKER_REQUEST_READ_CLOSED},
      {sizeof(raw) - 2, sizeof(buffer), false, BEAKER_REQUEST_READ_TIMEOUT},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
    open_pair(pair);
    beaker_reset_write_deadline();
    assert(beaker_send_all(pair[1], raw, cases[i].sent) == 0);
    if (cases[i].close_write)
      assert(shutdown(pair[1], SHUT_WR) == 0);
    assert(beaker_read_request_headers(pair[0], buffer, cases[i].capacity,
                                       &count) == cases[i].expected);
    if (cases[i].expected == BEAKER_REQUEST_READ_OK)
      assert(count == cases[i].sent && memcmp(buffer, raw, sizeof(raw)) == 0);
    assert(close(pair[0]) == 0 && close(pair[1]) == 0);
  }
}

static void expect_rejection(const char *raw, int status) {
  int pair[2];
  open_pair(pair);
  beaker_reset_request_context(pair[0]);
  assert(beaker_send_all(pair[1], raw, strlen(raw)) == 0);
  assert(shutdown(pair[1], SHUT_WR) == 0);
  assert(!read_client_request(pair[0]));
  assert(beaker_ctx.response_status == status);
  assert(beaker_ctx.request.body.data == NULL);
  beaker_reset_request_context(-1);
  assert(close(pair[0]) == 0 && close(pair[1]) == 0);
}

int main(void) {
  body_reads();
  expect_rejection("POST / HTTP/1.1\r\nContent-Length: -1\r\n\r\n", 400);
  expect_rejection("POST / HTTP/1.1\r\nContent-Length: 2\r\n\r\nx", 400);
  expect_rejection("POST / HTTP/1.1\r\nContent-Length: 65535\r\n\r\n", 413);
  expect_rejection("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n",
                   400);
  int pair[2];
  char buffer[128];
  size_t count;
  open_pair(pair);
  pthread_t writer;
  assert(pthread_create(&writer, NULL, write_chunks, &pair[1]) == 0);
  assert(beaker_read_request_headers(pair[0], buffer, sizeof(buffer), &count) ==
         BEAKER_REQUEST_READ_OK);
  assert(strcmp(buffer, "GET / HTTP/1.1\r\nContent-Length: 4\r\n\r\nbody") ==
         0);
  assert(count == strlen(buffer));
  assert(pthread_join(writer, NULL) == 0);
  assert(close(pair[0]) == 0 && close(pair[1]) == 0);
  open_pair(pair);
  assert(beaker_read_request_headers(pair[0], buffer, sizeof(buffer), &count) ==
         BEAKER_REQUEST_READ_TIMEOUT);
  assert(count == 0);
  assert(beaker_send_all(pair[1], "GET /", 5) == 0);
  assert(shutdown(pair[1], SHUT_WR) == 0);
  assert(beaker_read_request_headers(pair[0], buffer, sizeof(buffer), &count) ==
         BEAKER_REQUEST_READ_CLOSED);
  assert(count == 5);
  assert(close(pair[0]) == 0 && close(pair[1]) == 0);
  open_pair(pair);
  char large[MAX_REQUEST_SIZE];
  memset(large, 'a', sizeof(large));
  beaker_reset_write_deadline();
  assert(beaker_send_all(pair[1], large, sizeof(large)) == 0);
  assert(beaker_read_request_headers(pair[0], large, sizeof(large), &count) ==
         BEAKER_REQUEST_READ_TOO_LARGE);
  assert(count == sizeof(large) - 1);
  assert(close(pair[1]) == 0);
  beaker_reset_write_deadline();
  assert(beaker_send_all(pair[0], "x", 1) == -1);
  assert(close(pair[0]) == 0);
  open_pair(pair);
  int capacity = 4096;
  assert(setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &capacity,
                    sizeof(capacity)) == 0);
  beaker_reset_write_deadline();
  assert(beaker_send_all(pair[0], large, sizeof(large)) == -1);
  assert(errno == ETIMEDOUT);
  assert(close(pair[0]) == 0 && close(pair[1]) == 0);
  assert(beaker_read_request_headers(-1, buffer, sizeof(buffer), &count) ==
         BEAKER_REQUEST_READ_ERROR);
  puts("Socket tests passed");
  return 0;
}
