#include "string_view.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../src/server.c"

static void expect_render(TemplateContext *ctx, const char *file,
                          const char *expected) {
  char *result = render_template(file, ctx);
  assert(result != NULL);
  assert(strcmp(result, expected) == 0);
  free(result);
}

static void views(void) {
  const char bytes[] = {' ', 'a', 'b', ' ', '|', 's', 'a', 'f', 'e'};
  StringView tag = string_view_trim((StringView){bytes, 4});
  assert(tag.data == bytes + 1 && tag.length == 2);
  assert(string_view_equals(tag, "ab"));
  assert(!string_view_starts_with(tag, "ab "));
  assert(!string_view_find(tag, "b "));
  assert(string_view_find(tag, "b") == bytes + 2);
  assert(string_view_equals(string_view_trim((StringView){0}), ""));

  TemplateContext ctx = new_context();
  char *items[] = {"<x>"};
  context_set_string_array(&ctx, "items", items, 1);
  expect_render(&ctx, "views.html", "&lt;x&gt;<x>|||\n");
  free_context(&ctx);
}

static void substitution(void) {
  TemplateContext ctx = new_context();
  context_set(&ctx, "name", "<&>\"'");
  context_set(&ctx, "empty", "");
  expect_render(
      &ctx, "values.html",
      "&lt;&amp;&gt;&quot;&apos;|<&>\"'||&lt;&amp;&gt;&quot;&apos;\n");
  context_set(&ctx, "name", "Ada");
  expect_render(&ctx, "values.html", "Ada|Ada||Ada\n");
  free_context(&ctx);
}

static void buffer_growth(void) {
  TemplateContext ctx = new_context();
  char input[MAX_VALUE_LEN];
  size_t count = sizeof(input) - 1;
  memset(input, '"', count);
  input[count] = '\0';
  context_set(&ctx, "name", input);
  context_set(&ctx, "empty", "");

  char *result = render_template("values.html", &ctx);
  assert(result && strlen(result) == 13 * count + 4);
  const char *pos = result;
  for (size_t i = 0; i < count; ++i, pos += 6)
    assert(memcmp(pos, "&quot;", 6) == 0);
  assert(*pos == '|');
  assert(memcmp(pos + 1, input, count) == 0);
  pos += count + 1;
  assert(memcmp(pos, "||", 2) == 0);
  assert(memcmp(pos + 2, result, 6 * count) == 0);
  assert(pos[2 + 6 * count] == '\n');
  free(result);
  free_context(&ctx);
}

static void conditions(void) {
  TemplateContext ctx = new_context();
  context_set(&ctx, "other", "user");
  expect_render(&ctx, "conditions.html", "G\nempty\nabsent\n");
  context_set(&ctx, "role", "");
  expect_render(&ctx, "conditions.html", "G\nempty\npresent\n");
  context_set(&ctx, "role", "admin");
  expect_render(&ctx, "conditions.html", "A\ndifferent\npresent\n");
  context_set(&ctx, "role", "user");
  expect_render(&ctx, "conditions.html", "U\nsame\npresent\n");
  free_context(&ctx);
}

static void loops(void) {
  TemplateContext ctx = new_context();
  char *items[] = {"<a>", "b&"};
  char *first[] = {"1", "one"};
  char *second[] = {"2", "two"};
  char **rows[] = {first, second};
  int widths[] = {2, 2};
  context_set(&ctx, "prefix", "+");
  context_set(&ctx, "item", "outer");
  context_set_string_array(&ctx, "items", items, 2);
  context_set_array_of_arrays(&ctx, "rows", rows, 2, widths);
  expect_render(&ctx, "loops.html",
                "+&lt;a&gt;;+b&amp;;outer\none=1;two=2;\nb&amp;|<a>|\n");
  items[1] = NULL;
  assert(context_set_string_array(&ctx, "items", items, 2));
  assert(render_template("loops.html", &ctx) == NULL);
  context_set_string_array(&ctx, "items", items, 0);
  expect_render(&ctx, "loops.html", "outer\none=1;two=2;\n||\n");
  free_context(&ctx);
}

static void localization(void) {
  TemplateContext ctx = new_context();
  assert(beaker_load_locales() == 2);
  beaker_set_fallback_locale("en");
  context_set(&ctx, "name", "Ada");
  beaker_set_locale(&ctx, "fr");
  expect_render(&ctx, "localized.html",
                "[Salut &amp; bonjour, Ada\n]\nSalut & bonjour|Bye|unknown\n");
  beaker_set_locale(&ctx, "en");
  expect_render(&ctx, "localized.html", "[Hello, Ada\n]\nHello|Bye|unknown\n");
  free_context(&ctx);
  beaker_free_locales();
}

static void malformed(void) {
  TemplateContext ctx = new_context();
  context_set(&ctx, "name", "Ada");
  assert(render_template("invalid-loop.html", &ctx) == NULL);
  assert(render_template("open-loop.html", &ctx) == NULL);
  assert(render_template("missing-include.html", &ctx) == NULL);
  expect_render(&ctx, "incomplete.html",
                "abAdac\n{{include unquoted}}\ntail{{unfinished\n");
  free_context(&ctx);
}

int main(void) {
  assert(chdir("tests/fixtures") == 0);
  views();
  substitution();
  buffer_growth();
  conditions();
  loops();
  localization();
  malformed();
  puts("Template tests passed");
  return 0;
}
