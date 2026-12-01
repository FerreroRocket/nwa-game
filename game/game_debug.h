/* Read-only access to game state, for tests only (backends don't use it). */
#ifndef GAME_DEBUG_H
#define GAME_DEBUG_H

#include "skater.h"
#include "rig.h"
#include "tricks.h"

const skater_t *game_skater(void);
const tricks_t *game_tricks(void);
const rig_t *game_rig(void);

#endif
