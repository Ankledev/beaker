#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../src/server.c"

static RequestHandler lookup(const char *path) {
  char allow[MAX_HANDLERS * (MAX_METHOD_LEN + 2)];
  return find_request_handler(path, allow);
}

static int first(UrlParams *params) {
  (void)params;
  return 0;
}
static int second(UrlParams *params) {
  (void)params;
  return 0;
}

static int dispatched;
static int capture(UrlParams *params) {
  assert(params->count == 0);
  dispatched++;
  return 0;
}

static void routing_boundaries(void) {
  handler_count = 0;
  set_handler("/items/new", second);
  set_handler("/items", first);
  set_handler("/", capture);
  assert(lookup("/items/new/42") == second);
  assert(lookup("/") == capture);
  assert(lookup("/unknown") == NULL);
  UrlParams params = {0};
  dispatch_request("/", &params);
  assert(dispatched == 1);
  for (int i = handler_count; i < MAX_HANDLERS; i++)
    set_handler("/filled", first);
  assert(handler_count == MAX_HANDLERS);
  set_handler("/overflow", second);
  assert(handler_count == MAX_HANDLERS);
  assert(lookup("/overflow") == NULL);
  assert(lookup("/items/new") == second);
  handler_count = 0;
}

int main(void) {
  handler_count = 0;
  set_handler("/items", first);
  set_handler("/items/new", second);
  assert(handler_count == 2);
  assert(lookup("/items") == first);
  assert(lookup("/items/42") == first);
  assert(lookup("/items/new") == second);
  assert(lookup("/items/new/42") == second);
  assert(lookup("/itemshop") == NULL);
  assert(lookup("/missing") == NULL);
  set_handler("/items", second);
  assert(lookup("/items") == first);
  routing_boundaries();
  puts("Routing tests passed");
  return 0;
}
