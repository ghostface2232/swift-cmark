#include <stdbool.h>

#include "strikethrough.h"
#include <parser.h>
#include <render.h>
#include <utf8.h>

cmark_node_type CMARK_NODE_STRIKETHROUGH;

/* Hangul, kana and Han: what Korean, Japanese and Chinese write straight after a word. */
static int is_cjk_letter(int32_t ch) {
  return (ch >= 0xac00 && ch <= 0xd7a3) || (ch >= 0x3041 && ch <= 0x30ff) || (ch >= 0x3400 && ch <= 0x9fff) ||
         (ch >= 0x20000 && ch <= 0x3ffff);
}

/* Whether the lone `~` before `end`, inside a word, closes the one before it, for a particle written
 * against what is struck through: `~내일~은`. The one before must open, with no space since, or a range
 * after an `until` would be taken for it: `~10시, 월~금`. The text is read back to the nearest `~` that
 * no backslash escapes, and the delimiters no further, so a line of them is read once. */
static int closes_before_particle(cmark_inline_parser *inline_parser, bufsize_t end) {
  cmark_chunk *text = cmark_inline_parser_get_chunk(inline_parser);
  delimiter *delim;
  int32_t ch;
  bufsize_t start = end - 1, at, slash;

  if (cmark_utf8proc_iterate(text->data + end, text->len - end, &ch) <= 0 || !is_cjk_letter(ch))
    return false;
  for (;; start = at) {
    at = start - 1;
    while (at > 0 && (text->data[at] & 0xc0) == 0x80)
      at--;
    if (at < 0 || cmark_utf8proc_iterate(text->data + at, start - at, &ch) <= 0 || cmark_utf8proc_is_space(ch))
      return false;
    if (ch != '~')
      continue;
    for (slash = at; slash > 0 && text->data[slash - 1] == '\\'; slash--)
      ;
    if ((at - slash) % 2 == 0)
      break;
  }
  delim = cmark_inline_parser_get_last_delimiter(inline_parser);
  while (delim && delim->position > start)
    delim = delim->previous;
  return delim && delim->position == start && delim->delim_char == '~' && delim->length == 1 && delim->can_open;
}

static cmark_node *match(cmark_syntax_extension *self, cmark_parser *parser,
                         cmark_node *parent, unsigned char character,
                         cmark_inline_parser *inline_parser) {
  cmark_node *res = NULL;
  int left_flanking, right_flanking, punct_before, punct_after, delims;
  char buffer[101];

  if (character != '~')
    return NULL;

  delims = cmark_inline_parser_scan_delimiters(
      inline_parser, sizeof(buffer) - 1, '~',
      &left_flanking,
      &right_flanking, &punct_before, &punct_after);

  memset(buffer, '~', delims);
  buffer[delims] = 0;

  res = cmark_node_new_with_mem(CMARK_NODE_TEXT, parser->mem);
  cmark_node_set_literal(res, buffer);
  res->start_line = res->end_line = cmark_inline_parser_get_line(inline_parser);
  res->start_column = cmark_inline_parser_get_column(inline_parser) - delims;

  /* A lone `~` in Korean and Japanese text is a range far more often than a strikethrough (`3~4시,
   * 5~6시`): it opens and closes as `_` does, not between two letters or digits, but for a particle. */
  if (delims == 1 && (parser->options & CMARK_OPT_CJK_FRIENDLY_EMPHASIS)) {
    int opens = left_flanking && (!right_flanking || punct_before);
    right_flanking = right_flanking && (!left_flanking || punct_after ||
                                        closes_before_particle(inline_parser, cmark_inline_parser_get_offset(inline_parser)));
    left_flanking = opens;
  }

  if ((left_flanking || right_flanking) &&
      (delims == 2 || (!(parser->options & CMARK_OPT_STRIKETHROUGH_DOUBLE_TILDE) && delims == 1))) {
    cmark_inline_parser_push_delimiter(inline_parser, character, left_flanking,
                                       right_flanking, res);
  }

  return res;
}

static delimiter *insert(cmark_syntax_extension *self, cmark_parser *parser,
                         cmark_inline_parser *inline_parser, delimiter *opener,
                         delimiter *closer) {
  cmark_node *strikethrough;
  cmark_node *tmp, *next;
  delimiter *delim, *tmp_delim;
  delimiter *res = closer->next;

  strikethrough = opener->inl_text;

  if (opener->inl_text->as.literal.len != closer->inl_text->as.literal.len)
    goto done;

  if (!cmark_node_set_type(strikethrough, CMARK_NODE_STRIKETHROUGH))
    goto done;

  cmark_node_set_syntax_extension(strikethrough, self);

  tmp = cmark_node_next(opener->inl_text);

  while (tmp) {
    if (tmp == closer->inl_text)
      break;
    next = cmark_node_next(tmp);
    cmark_node_append_child(strikethrough, tmp);
    tmp = next;
  }

  strikethrough->end_line = closer->inl_text->end_line;
  strikethrough->end_column = closer->inl_text->start_column + closer->inl_text->as.literal.len - 1;
  cmark_node_free(closer->inl_text);

done:
  delim = closer;
  while (delim != NULL && delim != opener) {
    tmp_delim = delim->previous;
    cmark_inline_parser_remove_delimiter(inline_parser, delim);
    delim = tmp_delim;
  }

  cmark_inline_parser_remove_delimiter(inline_parser, opener);

  return res;
}

static const char *get_type_string(cmark_syntax_extension *extension,
                                   cmark_node *node) {
  return node->type == CMARK_NODE_STRIKETHROUGH ? "strikethrough" : "<unknown>";
}

static int can_contain(cmark_syntax_extension *extension, cmark_node *node,
                       cmark_node_type child_type) {
  if (node->type != CMARK_NODE_STRIKETHROUGH)
    return false;

  return CMARK_NODE_TYPE_INLINE_P(child_type);
}

static void commonmark_render(cmark_syntax_extension *extension,
                              cmark_renderer *renderer, cmark_node *node,
                              cmark_event_type ev_type, int options) {
  renderer->out(renderer, node, "~~", false, LITERAL);
}

static void latex_render(cmark_syntax_extension *extension,
                         cmark_renderer *renderer, cmark_node *node,
                         cmark_event_type ev_type, int options) {
  // requires \usepackage{ulem}
  bool entering = (ev_type == CMARK_EVENT_ENTER);
  if (entering) {
    renderer->out(renderer, node, "\\sout{", false, LITERAL);
  } else {
    renderer->out(renderer, node, "}", false, LITERAL);
  }
}

static void man_render(cmark_syntax_extension *extension,
                       cmark_renderer *renderer, cmark_node *node,
                       cmark_event_type ev_type, int options) {
  bool entering = (ev_type == CMARK_EVENT_ENTER);
  if (entering) {
    renderer->cr(renderer);
    renderer->out(renderer, node, ".ST \"", false, LITERAL);
  } else {
    renderer->out(renderer, node, "\"", false, LITERAL);
    renderer->cr(renderer);
  }
}

static void html_render(cmark_syntax_extension *extension,
                        cmark_html_renderer *renderer, cmark_node *node,
                        cmark_event_type ev_type, int options) {
  bool entering = (ev_type == CMARK_EVENT_ENTER);
  if (entering) {
    cmark_strbuf_puts(renderer->html, "<del>");
  } else {
    cmark_strbuf_puts(renderer->html, "</del>");
  }
}

static void plaintext_render(cmark_syntax_extension *extension,
                             cmark_renderer *renderer, cmark_node *node,
                             cmark_event_type ev_type, int options) {
  renderer->out(renderer, node, "~", false, LITERAL);
}

cmark_syntax_extension *create_strikethrough_extension(void) {
  cmark_syntax_extension *ext = cmark_syntax_extension_new("strikethrough");
  cmark_llist *special_chars = NULL;

  cmark_syntax_extension_set_get_type_string_func(ext, get_type_string);
  cmark_syntax_extension_set_can_contain_func(ext, can_contain);
  cmark_syntax_extension_set_commonmark_render_func(ext, commonmark_render);
  cmark_syntax_extension_set_latex_render_func(ext, latex_render);
  cmark_syntax_extension_set_man_render_func(ext, man_render);
  cmark_syntax_extension_set_html_render_func(ext, html_render);
  cmark_syntax_extension_set_plaintext_render_func(ext, plaintext_render);
  CMARK_NODE_STRIKETHROUGH = cmark_syntax_extension_add_node(1);

  cmark_syntax_extension_set_match_inline_func(ext, match);
  cmark_syntax_extension_set_inline_from_delim_func(ext, insert);

  cmark_mem *mem = cmark_get_default_mem_allocator();
  special_chars = cmark_llist_append(mem, special_chars, (void *)'~');
  cmark_syntax_extension_set_special_inline_chars(ext, special_chars);

  cmark_syntax_extension_set_emphasis(ext, 1);

  return ext;
}
