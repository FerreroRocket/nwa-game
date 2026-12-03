#include "replay.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* Index i names button bit (1 << i); order matches platform.h. */
static const char *const k_names[BTN_COUNT] = {
    "LEFT", "UP", "DOWN", "RIGHT", "OK", "BACK", "SHIFT", "ALPHA", "EXE",
    "0",    "1",  "2",    "3",     "4",  "5",    "6",     "7",     "8", "9"};

const char *replay_key_name(buttons_t button) {
  for (int i = 0; i < BTN_COUNT; i++) {
    if (button == (buttons_t)(1u << i)) return k_names[i];
  }
  return NULL;
}

static bool ieq(const char *a, const char *b) {
  for (; *a && *b; a++, b++) {
    if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) return false;
  }
  return *a == *b;
}

static buttons_t key_from_name(const char *s) {
  for (int i = 0; i < BTN_COUNT; i++) {
    if (ieq(s, k_names[i])) return (buttons_t)(1u << i);
  }
  return 0;
}

static bool parse_frame(const char *s, uint32_t *out) {
  if (!isdigit((unsigned char)*s)) return false;
  char *e;
  unsigned long v = strtoul(s, &e, 10);
  if (*e || v > UINT32_MAX - 1) return false;
  *out = (uint32_t)v;
  return true;
}

bool replay_parse(const char *text, replay_t *out, char *err, size_t err_len) {
  memset(out, 0, sizeof *out);
  size_t cap = 0;
  int line_no = 0;
  bool has_end = false;
  uint32_t end_frame = 0;
  buttons_t held = 0;
  const char *line = text;
  while (*line) {
    line_no++;
    const char *nl = strchr(line, '\n');
    size_t len = nl ? (size_t)(nl - line) : strlen(line);
    char buf[256];
    if (len >= sizeof buf) {
      snprintf(err, err_len, "line %d: too long", line_no);
      goto fail;
    }
    memcpy(buf, line, len);
    buf[len] = '\0';
    line = nl ? nl + 1 : line + len;

    char *hash = strchr(buf, '#');
    if (hash) *hash = '\0';
    char *tok[4];
    int n = 0;
    for (char *t = strtok(buf, " \t\r"); t; t = strtok(NULL, " \t\r")) {
      if (n == 4) break;
      tok[n++] = t;
    }
    if (n == 0) continue;
    if (has_end) {
      snprintf(err, err_len, "line %d: nothing may follow 'end'", line_no);
      goto fail;
    }

    if (n == 2 && ieq(tok[0], "seed")) {
      uint32_t v;
      if (!parse_frame(tok[1], &v)) {
        snprintf(err, err_len, "line %d: bad seed", line_no);
        goto fail;
      }
      out->seed = v;
      out->has_seed = true;
      continue;
    }

    if (n == 2 && ieq(tok[0], "start")) {
      if (strlen(tok[1]) >= sizeof out->start) {
        snprintf(err, err_len, "line %d: level name too long", line_no);
        goto fail;
      }
      strcpy(out->start, tok[1]);
      continue;
    }

    uint32_t frame;
    if (!parse_frame(tok[0], &frame)) {
      snprintf(err, err_len,
               "line %d: expected '<frame> <KEY> down|up' or '<frame> end'",
               line_no);
      goto fail;
    }
    uint32_t last = out->n_events ? out->events[out->n_events - 1].frame : 0;
    if (frame < last) {
      snprintf(err, err_len, "line %d: frame %lu is before frame %lu",
               line_no, (unsigned long)frame, (unsigned long)last);
      goto fail;
    }

    if (n == 2 && ieq(tok[1], "end")) {
      if (out->n_events && frame <= last) {
        snprintf(err, err_len, "line %d: end must be after the last event",
                 line_no);
        goto fail;
      }
      has_end = true;
      end_frame = frame;
      continue;
    }

    if (n == 2 && ieq(tok[1], "strike")) {
      if (out->n_events == cap) {
        cap = cap ? cap * 2 : 32;
        replay_event_t *ev = realloc(out->events, cap * sizeof *ev);
        if (!ev) {
          snprintf(err, err_len, "out of memory");
          goto fail;
        }
        out->events = ev;
      }
      out->events[out->n_events++] = (replay_event_t){frame, 0, true};
      continue;
    }

    if (n != 3) {
      snprintf(err, err_len, "line %d: expected '<frame> <KEY> down|up'",
               line_no);
      goto fail;
    }
    buttons_t key = key_from_name(tok[1]);
    if (!key) {
      snprintf(err, err_len, "line %d: unknown key '%s'", line_no, tok[1]);
      goto fail;
    }
    bool down;
    if (ieq(tok[2], "down")) {
      down = true;
    } else if (ieq(tok[2], "up")) {
      down = false;
    } else {
      snprintf(err, err_len, "line %d: expected 'down' or 'up', got '%s'",
               line_no, tok[2]);
      goto fail;
    }
    if (down == ((held & key) != 0)) {
      snprintf(err, err_len, "line %d: %s is already %s", line_no, tok[1],
               down ? "down" : "up");
      goto fail;
    }
    held = down ? (buttons_t)(held | key) : (buttons_t)(held & ~key);

    if (out->n_events == cap) {
      cap = cap ? cap * 2 : 32;
      replay_event_t *ev = realloc(out->events, cap * sizeof *ev);
      if (!ev) {
        snprintf(err, err_len, "out of memory");
        goto fail;
      }
      out->events = ev;
    }
    out->events[out->n_events++] = (replay_event_t){frame, key, down};
  }
  out->total_frames =
      has_end ? end_frame
      : out->n_events ? out->events[out->n_events - 1].frame + 1
                      : 0;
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
  char *text = size >= 0 ? malloc((size_t)size + 1) : NULL;
  bool ok = text && fread(text, 1, (size_t)size, f) == (size_t)size;
  fclose(f);
  if (!ok) {
    free(text);
    snprintf(err, err_len, "cannot read %s", path);
    return false;
  }
  text[size] = '\0';
  ok = replay_parse(text, out, err, err_len);
  if (!ok) {
    /* Prefix the path so the message is useful on its own. */
    char msg[256];
    snprintf(msg, sizeof msg, "%s", err);
    snprintf(err, err_len, "%s: %s", path, msg);
  }
  free(text);
  return ok;
}

void replay_free(replay_t *r) {
  free(r->events);
  memset(r, 0, sizeof *r);
}

bool replay_strike_at(const replay_t *r, uint32_t frame) {
  for (size_t i = 0; i < r->n_events && r->events[i].frame <= frame; i++)
    if (r->events[i].frame == frame && !r->events[i].button) return true;
  return false;
}

buttons_t replay_buttons_at(const replay_t *r, uint32_t frame) {
  buttons_t held = 0;
  for (size_t i = 0; i < r->n_events && r->events[i].frame <= frame; i++) {
    const replay_event_t *e = &r->events[i];
    held = e->down ? (buttons_t)(held | e->button)
                   : (buttons_t)(held & ~e->button);
  }
  return held;
}

bool replay_writer_open(replay_writer_t *w, const char *path, uint32_t seed,
                        const char *start) {
  memset(w, 0, sizeof *w);
  w->f = fopen(path, "w");
  if (!w->f) return false;
  fprintf(w->f, "# recorded input\nseed %lu\n", (unsigned long)seed);
  if (start) fprintf(w->f, "start %s\n", start);
  return true;
}

void replay_writer_push(replay_writer_t *w, buttons_t held) {
  if (!w->f) return;
  buttons_t changed = held ^ w->held;
  for (int i = 0; i < BTN_COUNT; i++) {
    buttons_t bit = (buttons_t)(1u << i);
    if (changed & bit) {
      fprintf(w->f, "%lu %s %s\n", (unsigned long)w->frame, k_names[i],
              (held & bit) ? "down" : "up");
    }
  }
  w->held = held;
  w->frame++;
}

void replay_writer_strike(replay_writer_t *w) {
  if (w->f) fprintf(w->f, "%lu strike\n", (unsigned long)w->frame);
}

void replay_writer_close(replay_writer_t *w) {
  if (!w->f) return;
  /* An empty recording has no length worth replaying. */
  if (w->frame) fprintf(w->f, "%lu end\n", (unsigned long)w->frame);
  fclose(w->f);
  w->f = NULL;
}
