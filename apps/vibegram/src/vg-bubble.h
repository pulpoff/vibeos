/* VgBubble: one message of a chat's list, drawn by itself: the bubble (or a service message's line, or a sticker on
 * its own), and in it who sent it, where it was forwarded from, the message it replies to, its picture, voice note
 * or file, its text with its bold, italics and links, and its time with the ticks of one sent. A message kept after
 * its deletion has a mark, one edited the word "edited".
 *
 * The text's layout is kept with the message (VgMessage's layout) at the width it was made for, so that scrolling
 * back to a message lays nothing out again. Pictures come from VgMedia; until one is there, its tiny blurred version
 * shows. */
#pragma once

#include "vg-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_BUBBLE (vg_bubble_get_type ())
G_DECLARE_FINAL_TYPE (VgBubble, vg_bubble, VG, BUBBLE, GtkWidget)

typedef enum {
  VG_AREA_NONE,
  VG_AREA_BUBBLE,             /* the bubble, nothing in particular */
  VG_AREA_REPLY,              /* the message replied to: go to it */
  VG_AREA_MEDIA,              /* the picture: show it */
  VG_AREA_PLAY,               /* a voice note's button */
  VG_AREA_FILE,               /* a file: download it, or open it */
  VG_AREA_LINK,               /* a link in the text */
} VgArea;

typedef struct _VgBubbleHost VgBubbleHost;

/* what the bubbles of one chat page share: set up by the page, alive as long as it */
struct _VgBubbleHost {
  VgChat    *chat;
  gboolean   show_senders;    /* a group: the names over others' bubbles, their avatars beside */
  gint64     highlight;       /* a message gone to: drawn highlighted until highlight_until */
  gint64     highlight_until;
  /* the message `message` replies to (in this chat or another), or NULL: then the page asks for it, and redraws the
   * bubbles when it comes */
  VgMessage *(*reply)    (VgBubbleHost *host, VgMessage *message);
  /* a tap on a part of a bubble; `url` for a link */
  void       (*activate) (VgBubbleHost *host, VgBubble *bubble, VgArea area, const char *url);
  /* a voice note's playing: 0 not the one playing, 1 playing, 2 paused; `progress` how far (0..1) */
  int        (*voice)    (VgBubbleHost *host, VgMessage *message, double *progress);
};

/* the width a bubble asks for: at least, and natural */
#define VG_BUBBLE_MIN_WIDTH     160
#define VG_BUBBLE_NATURAL_WIDTH 360

GtkWidget *vg_bubble_new         (VgBubbleHost *host);
void       vg_bubble_bind        (VgBubble *self, VgMessage *message);
void       vg_bubble_unbind      (VgBubble *self);
VgMessage *vg_bubble_get_message (VgBubble *self);
/* what is at x, y (in the bubble's coordinates); `url` set for a link */
VgArea     vg_bubble_pick        (VgBubble *self, double x, double y, char **url);
/* the bubble's rectangle in its widget (for a menu's anchor) */
void       vg_bubble_get_rect    (VgBubble *self, graphene_rect_t *rect);

/* a day's pill, for the list's section headers */
GtkWidget *vg_day_header_new     (void);
void       vg_day_header_set     (GtkWidget *header, gint64 unix_time);

/* every bubble drawn again (the speed test's VIBEGRAM_DRAW changed) */
void vg_bubble_redraw_all (void);
/* every bubble laid out again: the text's size or font changed (VgApp's text_layouts) */
void vg_bubble_text_changed (void);

G_END_DECLS
