/* Fingers on a pad of keys, each its own (Settings' PIN pad, ns-pattern.c). A click gesture follows one at a time: a
 * second finger landing before the first lifted was lost, a digit short of what was typed. Here each finger presses
 * the key it lands on and enters it as it lifts there, whatever the others do, as on the lock screen's pad
 * (extension/bouncer.js, pressable) (owner, 2026-12-05: a fast second finger is never lost on any PIN pad).
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#pragma once

#include <glib.h>

#define NS_TOUCHES_MAX 10

typedef struct {
  gconstpointer id;     /* the finger: its event sequence, or the mouse's own */
  int           key;    /* the key it landed on, -1 between keys */
  guint64       age;    /* when it landed, in order */
  gboolean      down;
} NsTouch;

typedef struct {
  NsTouch touch[NS_TOUCHES_MAX];
  guint64 next;
} NsTouches;

/* no finger down (a pad made, or put out of reach: a finger down then never lifts on it) */
void ns_touches_clear (NsTouches *t);

/* finger @id lands on @key (-1: between keys). TRUE when that is a key (a click as it lands). A finger already down
 * with the same id lands again (its end was lost); with every place taken the one down longest makes room */
gboolean ns_touches_down (NsTouches *t, gconstpointer id, int key);

/* finger @id lifts over @key (-1: between keys): the key to enter, the one it landed on when it lifts there, else -1
 * (it slid off, or it is no finger of ours) */
int ns_touches_up (NsTouches *t, gconstpointer id, int key);

/* finger @id taken away without a press (its touch cancelled) */
void ns_touches_cancel (NsTouches *t, gconstpointer id);

/* whether a finger is down on @key: it looks pressed */
gboolean ns_touches_pressed (const NsTouches *t, int key);
