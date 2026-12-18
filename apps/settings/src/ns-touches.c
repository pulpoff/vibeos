/* Fingers on a pad of keys, each its own: see ns-touches.h.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "ns-touches.h"

#include <string.h>

void
ns_touches_clear (NsTouches *t)
{
  memset (t, 0, sizeof *t);
}

static NsTouch *
find (NsTouches *t, gconstpointer id)
{
  for (guint i = 0; i < NS_TOUCHES_MAX; i++)
    if (t->touch[i].down && t->touch[i].id == id)
      return &t->touch[i];
  return NULL;
}

gboolean
ns_touches_down (NsTouches *t, gconstpointer id, int key)
{
  NsTouch *f = find (t, id);

  for (guint i = 0; !f && i < NS_TOUCHES_MAX; i++)
    if (!t->touch[i].down)
      f = &t->touch[i];
  if (!f) {
    f = &t->touch[0];
    for (guint i = 1; i < NS_TOUCHES_MAX; i++)
      if (t->touch[i].age < f->age)
        f = &t->touch[i];
  }
  f->id = id;
  f->key = key;
  f->age = t->next++;
  f->down = TRUE;
  return key >= 0;
}

int
ns_touches_up (NsTouches *t, gconstpointer id, int key)
{
  NsTouch *f = find (t, id);
  int landed;

  if (!f)
    return -1;
  landed = f->key;
  f->down = FALSE;
  return landed >= 0 && landed == key ? landed : -1;
}

void
ns_touches_cancel (NsTouches *t, gconstpointer id)
{
  NsTouch *f = find (t, id);

  if (f)
    f->down = FALSE;
}

gboolean
ns_touches_pressed (const NsTouches *t, int key)
{
  for (guint i = 0; i < NS_TOUCHES_MAX; i++)
    if (t->touch[i].down && t->touch[i].key == key && key >= 0)
      return TRUE;
  return FALSE;
}
