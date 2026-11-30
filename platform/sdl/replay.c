#include "replay.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const char k_letters[BTN_COUNT] = {'L', 'U', 'D', 'R', 'O',
                                          'B', 'S', 'A', 'E'};

static int button_index(char c) {
  for (int i = 0; i < BTN_COUNT; i++) {
    if (k_letters[i] == c) return i;
  }
  return -1;
}

void replay_format_buttons(buttons_t b, char *buf) {
  char *p = buf;
  for (int i = 0; i < BTN_COUNT; i++) {
    if (b & (1u << i)) *p++ = k_letters[i];
  }
  if (p == buf) *p++ = '-';
  *p = '\0';
}

bool replay_parse(const char *text, replay_t *out, char *err, size_t err_len) {
  memset(out, 0, sizeof *out);
  size_t cap = 0;
  int line_no = 0;
  const char *line = text;
  while (*line) {
    line_no++;
    const char *end = strchr(line, '\n');
    size_t len = end ? (size_t)(end - line) : strlen(line);
    char buf[256];
    if (len >= sizeof buf) {
      snprintf(err, err_len, "line %d: too long", line_no);
      goto fail;
    }
    memcpy(buf, line, len);
    buf[len] = '\0';
    line = end ? end + 1 : line + len;

    char *hash = strchr(buf, '#');
    if (hash) *hash = '\0';
    char *s = buf;
    while (isspace((unsigned char)*s)) s++;
    if (!*s) continue;

    if (strncmp(s, "seed", 4) == 0 && isspace((unsigned char)s[4])) {
      char *e;
      unsigned long v = strtoul(s + 4, &e, 10);
      while (isspace((unsigned char)*e)) e++;
      if (*e) {
        snprintf(err, err_len, "line %d: bad seed", line_no);
        goto fail;
      }
      out->seed = (uint32_t)v;
      out->has_seed = true;
      continue;
    }

    char *e;
    long count = strtol(s, &e, 10);
    if (e == s || count <= 0 || !isspace((unsigned char)*e)) {
      snprintf(err, err_len, "line %d: expected '<frames> <buttons>'",
               line_no);
      goto fail;
    }
    while (isspace((unsigned char)*e)) e++;
    buttons_t b = 0;
    if (*e == '-') {
      e++;
    } else {
      while (*e && !isspace((unsigned char)*e)) {
        int idx = button_index(*e);
        if (idx < 0) {
          snprintf(err, err_len, "line %d: unknown button '%c'", line_no, *e);
          goto fail;
        }
        b |= (buttons_t)(1u << idx);
        e++;
      }
      if (b == 0) {
        snprintf(err, err_len, "line %d: missing buttons", line_no);
        goto fail;
      }
    }
    while (isspace((unsigned char)*e)) e++;
    if (*e) {
      snprintf(err, err_len, "line %d: trailing text", line_no);
      goto fail;
    }

    if (out->n_runs == cap) {
      cap = cap ? cap * 2 : 16;
      replay_run_t *runs = realloc(out->runs, cap * sizeof *runs);
      if (!runs) {
        snprintf(err, err_len, "out of memory");
        goto fail;
      }
      out->runs = runs;
    }
    out->runs[out->n_runs].count = (uint32_t)count;
    out->runs[out->n_runs].buttons = b;
    out->n_runs++;
    out->total_frames += (uint32_t)count;
  }
  return true;

fail:
  replay_free(out);
  return false;
}

bool replay_load(const char *path, replay_t *out, char *err, size_t err_len) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(err, err_len, "cannot open %s", path);
    return false;
  }
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *text = malloc((size_t)size + 1);
  bool ok = text && fread(text, 1, (size_t)size, f) == (size_t)size;
  fclose(f);
  if (!ok) {
    free(text);
    snprintf(err, err_len, "cannot read %s", path);
    return false;
  }
  text[size] = '\0';
  ok = replay_parse(text, out, err, err_len);
  free(text);
  return ok;
}

void replay_free(replay_t *r) {
  free(r->runs);
  memset(r, 0, sizeof *r);
}

buttons_t replay_buttons_at(const replay_t *r, uint32_t frame) {
  for (size_t i = 0; i < r->n_runs; i++) {
    if (frame < r->runs[i].count) return r->runs[i].buttons;
    frame -= r->runs[i].count;
  }
  return 0;
}

bool replay_writer_open(replay_writer_t *w, const char *path, uint32_t seed) {
  memset(w, 0, sizeof *w);
  w->f = fopen(path, "w");
  if (!w->f) return false;
  fprintf(w->f, "# recorded input\nseed %lu\n", (unsigned long)seed);
  return true;
}

static void writer_flush(replay_writer_t *w) {
  if (w->count == 0) return;
  char buf[BTN_COUNT + 1];
  replay_format_buttons(w->current, buf);
  fprintf(w->f, "%lu %s\n", (unsigned long)w->count, buf);
}

void replay_writer_push(replay_writer_t *w, buttons_t b) {
  if (!w->f) return;
  if (w->count && b == w->current) {
    w->count++;
    return;
  }
  writer_flush(w);
  w->current = b;
  w->count = 1;
}

void replay_writer_close(replay_writer_t *w) {
  if (!w->f) return;
  writer_flush(w);
  fclose(w->f);
  w->f = NULL;
}
