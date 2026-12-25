/* vg-record-ui: Telegram Android's recording controls in a chat (ChatActivityEnterView), D9.
 *
 * VgRecordButton is the island's mic, input_mic or input_video (44 dp, glass_defaultIcon): a tap switches between
 * the two, a press held 150 ms starts recording ("hold"); while held it reports the finger's travel ("moved", dx and
 * dy from the press) and its lifting ("released").
 *
 * VgRecordOverlay draws over the chat what Telegram draws while it records: RecordCircle at the button (41 dp of
 * chat_messagePanelVoiceBackground, its waves 47 to 55 dp with the sound, input_mic / input_video in white, the send
 * plane once locked), the lock over it (slid up 57 dp it locks, and the finger may go), and for a round video the
 * camera's picture in a circle with its progress ring, the chat dimmed. Locked, a tap on the circle sends ("send");
 * otherwise it takes no input. */
#pragma once

#include "vg-recorder.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_RECORD_HOLD_MS     150
#define VG_RECORD_CANCEL_DIST 80     /* dp to the left that cancels (distCanMove) */
#define VG_RECORD_LOCK_DIST   57     /* dp up that locks */

#define VG_TYPE_RECORD_BUTTON (vg_record_button_get_type ())
G_DECLARE_FINAL_TYPE (VgRecordButton, vg_record_button, VG, RECORD_BUTTON, GtkWidget)

GtkWidget    *vg_record_button_new      (void);
void          vg_record_button_set_kind (VgRecordButton *self, VgRecordKind kind, gboolean animate);
VgRecordKind  vg_record_button_get_kind (VgRecordButton *self);

#define VG_TYPE_RECORD_OVERLAY (vg_record_overlay_get_type ())
G_DECLARE_FINAL_TYPE (VgRecordOverlay, vg_record_overlay, VG, RECORD_OVERLAY, GtkWidget)

/* drawn about `anchor`'s centre (the record button) */
GtkWidget    *vg_record_overlay_new          (GtkWidget *anchor);
void          vg_record_overlay_set_anchor   (VgRecordOverlay *self, GtkWidget *anchor);
void          vg_record_overlay_begin        (VgRecordOverlay *self, VgRecordKind kind, GdkPaintable *preview);
void          vg_record_overlay_end          (VgRecordOverlay *self);
void          vg_record_overlay_set_level    (VgRecordOverlay *self, double level);
void          vg_record_overlay_set_drag     (VgRecordOverlay *self, double dx, double dy);
void          vg_record_overlay_set_locked   (VgRecordOverlay *self, gboolean locked);
/* a round video's progress ring, 0..1 */
void          vg_record_overlay_set_progress (VgRecordOverlay *self, double progress);

G_END_DECLS
