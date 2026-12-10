/* Chunk visibility solver for tools/gen-level.py (chunk_pvs explains the
 * method and why it is conservative). Host tool, built by the Makefile;
 * text in on stdin, text out on stdout:
 *
 *   in:  CW CH SIZE X0 Z0 STEP FAR
 *        N_OCC, then N_OCC lines: x0 z0 x1 z1 top   (already eroded)
 *        CW*CH ceilings (m; below -9999: not solved, every chunk)
 *        N_CHUNKS, then per chunk: N_BOXES, then N_BOXES lines
 *        x0 y0 z0 x1 y1 z1 (box 0 is the whole chunk's)
 *   out: CW*CH lines, each the chunk bits as hex bytes (bit c of byte c/8)
 *   (pvs J0 J1: only the rows of cells J0..J1-1, so several can share
 *   the grid)
 *
 * Eyes at the cell's ceiling and targets on each box's top are sampled
 * every STEP m (edges included). A chunk is visible from a cell if any
 * of its boxes is: box 0 (the whole chunk) is tried first and, if hidden,
 * the chunk is; else each of the others (one per triangle) in turn. Boxes
 * within FAR m of the cell (horizontally) are tested; farther ones count
 * as visible (the fog culls them). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  float x0, z0, x1, z1, top;
} occ_t;
typedef struct {
  float x0, y0, z0, x1, y1, z1;
} box_t;

static occ_t *s_occ;
static int s_n_occ;

static int read_int(void) {
  int v;
  if (scanf("%d", &v) != 1) {
    fprintf(stderr, "pvs: bad input\n");
    exit(2);
  }
  return v;
}

static float read_float(void) {
  float v;
  if (scanf("%f", &v) != 1) {
    fprintf(stderr, "pvs: bad input\n");
    exit(2);
  }
  return v;
}

/* Index into cand of an occluder the segment passes under the top of
 * (inside its footprint), or -1. */
static int blocked(float ex, float ey, float ez, float tx, float ty, float tz,
                   const int *cand, int n) {
  const float dx = tx - ex, dz = tz - ez, dy = ty - ey;
  for (int k = 0; k < n; k++) {
    const occ_t *o = &s_occ[cand[k]];
    float s0 = 0.0f, s1 = 1.0f;
    if (dx == 0.0f) {
      if (!(o->x0 < ex && ex < o->x1)) continue;
    } else {
      float a = (o->x0 - ex) / dx, b = (o->x1 - ex) / dx;
      if (a > b) { float t = a; a = b; b = t; }
      if (a > s0) s0 = a;
      if (b < s1) s1 = b;
    }
    if (dz == 0.0f) {
      if (!(o->z0 < ez && ez < o->z1)) continue;
    } else {
      float a = (o->z0 - ez) / dz, b = (o->z1 - ez) / dz;
      if (a > b) { float t = a; a = b; b = t; }
      if (a > s0) s0 = a;
      if (b < s1) s1 = b;
    }
    if (s0 >= s1) continue;
    const float h0 = ey + dy * s0, h1 = ey + dy * s1;
    if ((h0 < h1 ? h0 : h1) < o->top) return k;
  }
  return -1;
}

static int samples(float a0, float a1, float step, float *out, int max) {
  int n = (int)ceilf((a1 - a0) / step - 1e-4f);
  if (n < 1) n = 1;
  if (n + 1 > max) n = max - 1;
  for (int i = 0; i <= n; i++) out[i] = a0 + (a1 - a0) * (float)i / (float)n;
  return n + 1;
}

#define MAXS 512

static int box_visible(const box_t *b, float cx0, float cz0, float cx1,
                       float cz1, float ceil, float step, float far,
                       const float *ex, int nex, const float *ez, int nez,
                       int *cand) {
  if (b->x0 <= cx1 && cx0 <= b->x1 && b->z0 <= cz1 && cz0 <= b->z1) return 1;
  float gx = fmaxf(fmaxf(b->x0 - cx1, cx0 - b->x1), 0.0f);
  float gz = fmaxf(fmaxf(b->z0 - cz1, cz0 - b->z1), 0.0f);
  if (sqrtf(gx * gx + gz * gz) > far) return 1;
  const float lo = ceil < b->y1 ? ceil : b->y1;
  const float ux0 = fminf(cx0, b->x0), uz0 = fminf(cz0, b->z0);
  const float ux1 = fmaxf(cx1, b->x1), uz1 = fmaxf(cz1, b->z1);
  int n = 0;
  for (int k = 0; k < s_n_occ; k++) {
    const occ_t *o = &s_occ[k];
    if (o->top > lo && o->x0 < ux1 && ux0 < o->x1 && o->z0 < uz1 &&
        uz0 < o->z1)
      cand[n++] = k;
  }
  if (!n) return 1;
  float tx[MAXS], tz[MAXS];
  const int ntx = samples(b->x0, b->x1, step, tx, MAXS);
  const int ntz = samples(b->z0, b->z1, step, tz, MAXS);
  for (int i = 0; i < nex; i++)
    for (int j = 0; j < nez; j++)
      for (int a = 0; a < ntx; a++)
        for (int c = 0; c < ntz; c++) {
          int h = blocked(ex[i], ceil, ez[j], tx[a], b->y1, tz[c], cand, n);
          if (h < 0) return 1;
          if (h) { /* the blocker first next time */
            int t = cand[h];
            memmove(cand + 1, cand, (size_t)h * sizeof *cand);
            cand[0] = t;
          }
        }
  return 0;
}

int main(int argc, char **argv) {
  const int cw = read_int(), ch = read_int();
  const float size = read_float(), x0 = read_float(), z0 = read_float(),
              step = read_float(), far = read_float();
  s_n_occ = read_int();
  s_occ = malloc(sizeof *s_occ * (size_t)(s_n_occ + 1));
  for (int i = 0; i < s_n_occ; i++) {
    s_occ[i].x0 = read_float();
    s_occ[i].z0 = read_float();
    s_occ[i].x1 = read_float();
    s_occ[i].z1 = read_float();
    s_occ[i].top = read_float();
  }
  float *ceil = malloc(sizeof *ceil * (size_t)(cw * ch));
  for (int i = 0; i < cw * ch; i++) ceil[i] = read_float();
  const int n_chunks = read_int();
  int *nb = malloc(sizeof *nb * (size_t)n_chunks);
  box_t **boxes = malloc(sizeof *boxes * (size_t)n_chunks);
  for (int c = 0; c < n_chunks; c++) {
    nb[c] = read_int();
    boxes[c] = malloc(sizeof **boxes * (size_t)(nb[c] + 1));
    for (int k = 0; k < nb[c]; k++) {
      box_t *b = &boxes[c][k];
      b->x0 = read_float(), b->y0 = read_float(), b->z0 = read_float();
      b->x1 = read_float(), b->y1 = read_float(), b->z1 = read_float();
    }
  }
  int *cand = malloc(sizeof *cand * (size_t)(s_n_occ + 1));
  const int stride = (n_chunks + 7) / 8;
  unsigned char *bits = malloc((size_t)stride);
  /* pvs J0 J1: only the cells in rows J0..J1-1 (gen-level.py runs
   * several at once, each a band of rows). */
  const int j0 = argc > 2 ? atoi(argv[1]) : 0;
  const int j1 = argc > 2 ? atoi(argv[2]) : ch;
  for (int j = j0 < 0 ? 0 : j0; j < j1 && j < ch; j++)
    for (int i = 0; i < cw; i++) {
      const float cx0 = x0 + (float)i * size, cz0 = z0 + (float)j * size;
      const float cx1 = cx0 + size, cz1 = cz0 + size;
      float ex[MAXS], ez[MAXS];
      const int nex = samples(cx0, cx1, step, ex, MAXS);
      const int nez = samples(cz0, cz1, step, ez, MAXS);
      const float cl = ceil[j * cw + i];
      if (cl < -9999.0f) { /* not solved: every chunk */
        for (int b = 0; b < stride; b++) printf("FF");
        printf("\n");
        continue;
      }
      memset(bits, 0, (size_t)stride);
      for (int c = 0; c < n_chunks; c++) {
        int vis = nb[c] > 0 &&
                  box_visible(&boxes[c][0], cx0, cz0, cx1, cz1, cl, step, far,
                              ex, nex, ez, nez, cand);
        if (vis && nb[c] > 1) {
          vis = 0;
          for (int k = 1; k < nb[c] && !vis; k++)
            vis = box_visible(&boxes[c][k], cx0, cz0, cx1, cz1, cl, step,
                              far, ex, nex, ez, nez, cand);
        }
        if (vis || nb[c] == 0) bits[c >> 3] |= (unsigned char)(1u << (c & 7));
      }
      for (int b = 0; b < stride; b++) printf("%02X", bits[b]);
      printf("\n");
    }
  return 0;
}
