/* VgMessageView: a chat's messages on screen, as the other VibeOS lists are: a GtkScrollable in the page's
 * SpongyScrollView, that gives bubbles to the rows on screen and half a screen around them, and to no other.
 *
 * GtkListView kept 200 rows bound around a row it anchored to, spread over both sides by where that row was on screen;
 * as a chat scrolled that spread moved, and each frame bound and laid out again some ten bubbles far off screen. Here a
 * row's height is measured once at a width and kept; a row not measured yet counts as the measured ones' mean height.
 * The view keeps one row in place on screen (the one at its top, or the newest at its bottom after
 * vg_message_view_scroll_to), so rows put in or measured above it move nothing that shows. Each day's first message
 * has the day's pill over it. */
#pragma once

#include "vg-bubble.h"
#include "vg-message-list.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_MESSAGE_VIEW (vg_message_view_get_type ())
G_DECLARE_FINAL_TYPE (VgMessageView, vg_message_view, VG, MESSAGE_VIEW, GtkWidget)

GtkWidget *vg_message_view_new       (VgMessageList *messages, VgBubbleHost *host);
/* shows message `index`: its top (its day's pill, if it has one) at the view's top (`top`), or its bottom at the
 * view's bottom; kept so while rows are put in or measured, until the list is scrolled */
void       vg_message_view_scroll_to (VgMessageView *self, guint index, gboolean top);
/* room kept over the oldest message and under the newest, past the view's own few dp: what floats over the list
 * there (the chat's glass header and input island, which it scrolls under) */
void       vg_message_view_set_insets (VgMessageView *self, double top, double bottom);
/* a widget under the newest message, scrolled with the rows (a channel's sponsored message), taken; NULL: none. It
 * shows once the newest message is loaded only as the rows do: the page sets it when it has the newest */
void       vg_message_view_set_footer (VgMessageView *self, GtkWidget *footer);
GtkWidget *vg_message_view_get_footer (VgMessageView *self);
/* the footer's top on screen as last laid out, from the view's top; G_MAXDOUBLE while it is not on screen */
double     vg_message_view_get_footer_top (VgMessageView *self);
/* the text's size or font changed (VgApp's text_layouts): every view's rows measured again, as they show */
void       vg_message_view_text_changed (void);

G_END_DECLS
