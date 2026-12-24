/* tray.h: the Space look's dock (home.c): a thin slab of smoked glass seen a little from above, its top face going back
 * from a bevelled front edge lit in cyan, brightest in the middle, small HUD marks at the ends of its front face and its
 * shadow under it; the dock's icons stand on its top face, reflected in the glass in front of them. The slab is drawn
 * from one picture made for its size and the icons' reflections from one small picture each, made with their icons, so
 * a frame draws a quad for the slab and two for each icon: nothing is blurred, shaded or worked out as it is drawn. */
#pragma once

#include <gdk-pixbuf/gdk-pixbuf.h>

#include "vibeos.h"

typedef struct {
  float l, r;               /* the front edge's ends, px */
  float back, front;        /* the top face's back and front edges */
  float face;               /* the front face's height */
  float icon;               /* the icons' size, as the slab's measures go by it */
} Tray;

/* the slab: its picture made again when its size changes */
void    tray_draw        (const Tray *t);
/* an icon standing on it at x, y (its box's top left): its reflection on the glass in front of it and its shadow where
 * it stands; drawn before the icon */
void    tray_draw_icon   (const Tray *t, Tile *tile, float x, float y);
/* an icon's reflection on the glass, from its picture (tiles.c keeps it: Tile.mirror) */
guint8 *tray_mirror_new  (GdkPixbuf *pb);
/* the slab's pictures given back, for another look (the icons' go with their tiles) */
void    tray_forget      (void);
