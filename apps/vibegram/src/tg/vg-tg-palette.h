/* vg-tg-palette: the table tg/tools/gen-palette.py makes (vg-tg-palette.c), read by vg-tg-theme.c only. */
#pragma once

#include <glib.h>
#include <vibeos.h>
#include "vg-tg-keys.h"

typedef struct {
  const char *name;      /* Telegram's key, without key_ */
  guint32     day;       /* 0xAARRGGBB: Telegram's "Blue" theme */
  guint32     night;     /* 0xAARRGGBB: Telegram's "Dark Blue" theme */
  int         role;      /* under the Business UI theme: a VibeosColor, or -1 for `business` */
  guint32     business;  /* 0xAARRGGBB when role is -1 */
  float       alpha;     /* the role's alpha multiplied by this */
} VgTgEntry;

extern const VgTgEntry vg_tg_palette[VG_TG_N_KEYS];
