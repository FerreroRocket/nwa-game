#include "level.h"

static bool str_eq(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return *a == *b;
}

const level_t *level_by_name(const char *name) {
  if (str_eq(name, k_level_lab.name)) return &k_level_lab;
  if (str_eq(name, k_level_city.name)) return &k_level_city;
  return 0;
}

int level_spawn(const level_t *lv, const char *name) {
  for (int i = 0; i < lv->n_spawns; i++)
    if (str_eq(lv->spawns[i].name, name)) return i;
  return -1;
}
