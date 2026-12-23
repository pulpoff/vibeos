/* An app's name under its icon, at the system's Font size (org.gnome.desktop.interface text-scaling-factor), as the
 * apps take it: libvibeos's curve, up to a font size of LABEL_SCALE_MAX. A name that does not fit its room on one line
 * is shown smaller, or on two lines, rather than cut short with "…". */
#pragma once

#include <stdbool.h>

#include "text.h"

/* the largest font size the labels follow (Settings' largest; the shell's status bar and shade stop there too) */
#define LABEL_SCALE_MAX 2.0

/* VibeOS Roboto's cap height, of its em (1456 / 2048): a label's ink top is its first baseline less this */
#define LABEL_CAP_HEIGHT 0.711f

/* the room a label has under an icon, in px */
typedef struct {
  float narrow;      /* Android's launcher's room for a label (at a font size of 1, every name that fits it on one
                      * line is laid out in it, as it always was) */
  float wide;        /* its cell's width less a margin: the room of a name that does not */
  float baseline;    /* the first line's baseline below the icon's top, at a font size of 1 */
  float depth;       /* how far the label may reach below its ink's top at a font size of 1: to the icon under it, less
                      * a margin */
} LabelRoom;

/* the font a label is set in, at a size in px */
typedef TextFont *(*LabelFont) (float px);

typedef struct {
  TextLayout *layout;
  float       room;  /* the width it is laid out in, centred: draw it at the icon's centre less half of this */
  float       top;   /* its first line's top below the icon's top */
  float       px;    /* the size it is in */
  bool        cut;   /* it ends in "…": nothing smaller fitted */
} Label;

/* the font size in effect for the labels: the setting, or VIBEOS_FONT_SCALE (0.5 to 3) as libvibeos takes it for tests,
 * at most LABEL_SCALE_MAX */
double label_scale        (double setting);
/* the px of `sp` (in px at a font size of 1) at the font size `scale`: libvibeos's curve (vibeos-text.c
 * vibeos_sp_at_scale), under which small text grows more than large text */
double label_sp_at_scale  (double sp, double scale);

/* `name` as a label: in one line of the narrow room at `px` where it fits (as at a font size of 1); else at the largest
 * size from `px` down to `base_px` (in steps of `step`) at which it fits the wide room on one line, on two lines broken
 * after a space, or on two lines with a hyphen, two lines no deeper than the room; and only where none does, below
 * base_px down to `min_px`. Two lines count for 95 % of their size against one, and a hyphen for 65 %: "Contacts" on
 * one line rather than "Con-tacts" a little larger. Nothing fitting, two lines at min_px with "…". `base_px`: the size
 * at a font size of 1, where the ink's top stays. */
Label  label_fit          (const char *name, float px, float base_px, float min_px, float step, const LabelRoom *room,
                           LabelFont font_at);
void   label_clear        (Label *l);
