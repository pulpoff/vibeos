/* vg-sponsored: a channel's sponsored message, as Telegram Android draws one (SPEC §4.3, A2 §15, owner decision D2;
 * the API's terms require them in channels).
 *
 * An incoming bubble with no text of its own and no time, holding one card (a link preview's: radius 8, a bar and a
 * fill at 10 % of the advertiser's accent colour): the picture first when it has one, then "Ad" with its "what's
 * this?" pill (a reportable ad), or "Sponsored", or "Recommended"; the advertiser's name; the ad's text, up to six
 * lines; and the server's button under a line. Beside the bubble a pill of the service colour holds ✕ and, for a
 * reportable ad, ⋯.
 *
 * It only draws and says what was pressed: the page reports the view and the click to TDLib, opens the link and the
 * menu. */
#pragma once

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

G_BEGIN_DECLS

#define VG_TYPE_SPONSORED (vg_sponsored_get_type ())
G_DECLARE_FINAL_TYPE (VgSponsored, vg_sponsored, VG, SPONSORED, GtkWidget)

/* `message` a TDLib sponsoredMessage; `picture` its photo or its video's still (NULL for a text ad) */
GtkWidget   *vg_sponsored_new             (JsonObject *message, GdkTexture *picture);
gint64       vg_sponsored_get_id          (VgSponsored *self);
const char  *vg_sponsored_get_url         (VgSponsored *self);
const char  *vg_sponsored_get_title       (VgSponsored *self);
/* the sponsor's info and the ad's additional info ("" when none) */
const char  *vg_sponsored_get_info        (VgSponsored *self);
const char  *vg_sponsored_get_additional  (VgSponsored *self);
gboolean     vg_sponsored_can_report      (VgSponsored *self);
/* the label it shows: "Ad", "Sponsored" or "Recommended" */
const char  *vg_sponsored_get_label       (VgSponsored *self);
/* the side pill's ✕ and ⋯, for the menu's anchor and the tests */
void         vg_sponsored_get_side        (VgSponsored *self, graphene_rect_t *close, graphene_rect_t *more);

/* Signals:
 *   "open" (gboolean media): the card, its name, its button or its picture (media) pressed
 *   "menu" (): ✕, ⋯, or a long press
 *   "about" (): the "what's this?" pill */

G_END_DECLS
