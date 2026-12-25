/* vg-tg-cells: Telegram's settings lists (SPEC §1.7.9): UniversalRecyclerView with setSections () and the cells its
 * screens put in it, as the 13.4.6 sources lay them out.
 *
 * The list: a column on windowBackgroundGray, 12 dp of padding at its top and bottom (BaseFragmentSimpleGlass
 * .setListViewParams), scrolled. Sections (RecyclerListView.setSections: padding 12, radius 16): cards of
 * windowBackgroundWhite 12 dp in from the sides, 16 dp corners, the first 4 dp further down. Between them the shadow
 * items (TextInfoPrivacyCell): a 12 dp gap, or a note in 14 sp windowBackgroundWhiteGrayText4 at 24 dp from the sides,
 * 10 dp over it and 17 under it.
 *
 * The cells, in a section:
 *   HeaderCell          40 dp; 14 sp Medium windowBackgroundWhiteBlueHeader at x 20, centred in the 33 dp under 7.
 *   TextCell            50 dp; a 24 dp windowBackgroundWhiteGrayIcon icon at x 21 and the title at 71, or the title
 *                       at 20 alone; 16 sp windowBackgroundWhiteBlackText, its value at the end 14 dp in, 16 sp
 *                       windowBackgroundWhiteValueText. A colourful icon (setColorfulIcon): the 28 dp tile at x 18,
 *                       the title at 65. With a subtitle it is TextDetailSettingsCell: 64 dp, the title at 10 dp down,
 *                       the subtitle (13 sp windowBackgroundWhiteGrayText2) at 35, the icon centred on (34, 32).
 *   SettingCell         SettingsActivity's: 50 dp, 60 with a subtitle; the tile (28 dp, 10 dp corners, a vertical
 *                       gradient, a 24 dp white icon; a 1 dp rim from 0x4dffffff to clear to 0x1affffff in a dark
 *                       theme) at x 18, the title 18 dp after it (16 sp), the subtitle 4 dp under it (13 sp
 *                       windowBackgroundWhiteGrayText), both centred; the value at the end 20 dp in, 16 sp
 *                       windowBackgroundWhiteBlueText. No divider.
 *   TextCheckCell       50 dp; the title at x 21 (70 dp kept at the end), the Switch (37 x 20) 22 dp from the end.
 *                       With a subtitle 64 dp: the title at 10 dp down, the subtitle (13 sp GrayText2) at 35; a
 *                       subtitle that wraps makes it as tall as it needs, 11 dp under it.
 *   SessionCell         SessionsActivity's (type 0): 70 dp; the device's 42 dp circle (a vertical gradient, the icon
 *                       in avatar_text) at (16, 9); the name 15 sp at (72, 6.33), the time 12 sp at the end 15 dp in;
 *                       two lines of 13 sp at 28 (windowBackgroundWhiteBlackText) and 46 (GrayText3).
 *   RadioColorCell      a choice dialog's: 50 dp; the radio (20 dp: a 2 dp ring of radius 9 in dialogRadioBackground,
 *                       dialogRadioBackgroundChecked and a 5 dp dot when chosen) centred on (29, 25), the text 16 sp
 *                       dialogTextBlack at (51, 13).
 *
 * The cells but SettingCell draw a 1 px divider at their bottom when another cell follows in the section
 * (needDivider), from where their text starts to their end.
 *
 * Every cell is a VibeosPressable (its "clicked"), the ripple listSelector. A check cell flips as it is tapped,
 * before the caller's "clicked" handlers run, and writes its key when it has one. */
#pragma once

#include "vg-tg-keys.h"

#include <gio/gio.h>
#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the scrolled list; *column is where its sections and shadows go */
GtkWidget *vg_tg_list_new          (GtkWidget **column);
/* a section at the end of `column`, and its cells' column */
GtkWidget *vg_tg_section_new       (GtkWidget *column);
/* right to left, `label`'s lines go to the right whatever its text's direction, as Telegram's gravity RIGHT; the notes
 * and headers do it already */
void           vg_tg_label_follow_rtl (GtkWidget *label);
/* the alignment that sets `layout`'s lines to the right, its auto-dir's swap taken into account */
PangoAlignment vg_tg_align_right      (PangoLayout *layout);
/* the corners of `cell`'s piece of its section's card (RecyclerListView.getClipBackground): 16 dp at the section's
 * ends, 0 where another cell is next to it */
void       vg_tg_cell_get_corners  (GtkWidget *cell, double *top, double *bottom);
/* a shadow item at the end of `column`: the 12 dp gap (text NULL) or the note (its label returned) */
GtkWidget *vg_tg_shadow_new        (GtkWidget *column, const char *text);
/* a HeaderCell at the end of `section` (its label returned) */
GtkWidget *vg_tg_header_new        (GtkWidget *section, const char *text);

/* a TextCell: `icon` one of Telegram's drawables (vg-tg-icon.h) or NULL */
GtkWidget *vg_tg_cell_new          (GtkWidget *section, const char *icon, const char *title);
/* SettingsActivity's SettingCell: the tile's gradient from `top` to `bottom` (0xAARRGGBB, IconBackgroundColors) */
GtkWidget *vg_tg_setting_cell_new  (GtkWidget *section, const char *icon, guint32 top, guint32 bottom,
                                    const char *title, const char *subtitle);
/* a TextCheckCell, bound to the boolean `key` of `settings` when they are given */
GtkWidget *vg_tg_check_cell_new    (GtkWidget *section, const char *title, const char *subtitle,
                                    GSettings *settings, const char *key);
/* a TextDetailCell (horizPadding 18, the profile's): `text` (16 sp) over its `label` (13 sp), 60 dp, no divider */
GtkWidget *vg_tg_detail_cell_new   (GtkWidget *section, const char *text, const char *label);
/* an AboutLinkCell (a bio): `text` in as many lines as it takes over its `label` */
GtkWidget *vg_tg_about_cell_new    (GtkWidget *section, const char *text, const char *label);
/* other people's bios and chats' descriptions (not one's own, setMoreButtonDisabled): from four lines, three and
 * "more" until vg_tg_about_cell_open (its tap: TRUE when it opened); is_folded while it is so */
void       vg_tg_about_cell_set_foldable (GtkWidget *cell, gboolean foldable);
gboolean   vg_tg_about_cell_open         (GtkWidget *cell);
gboolean   vg_tg_about_cell_is_folded    (GtkWidget *cell);
/* a SessionCell: vg_tg_cell_set_title (the device), _set_value (the time), _set_subtitle (the app), _set_detail
 * (the place) and _set_circle (its colours and icon) */
GtkWidget *vg_tg_session_cell_new  (GtkWidget *section);

void        vg_tg_cell_set_title       (GtkWidget *cell, const char *title);
const char *vg_tg_cell_get_title       (GtkWidget *cell);
void        vg_tg_cell_set_subtitle    (GtkWidget *cell, const char *subtitle);
void        vg_tg_cell_set_value       (GtkWidget *cell, const char *value);
const char *vg_tg_cell_get_value       (GtkWidget *cell);
void        vg_tg_cell_set_detail      (GtkWidget *cell, const char *detail);
/* the title's colour (text_RedRegular for Log Out), the icon's too when it has one */
void        vg_tg_cell_set_color       (GtkWidget *cell, VgTgKey key);
void        vg_tg_cell_set_value_color (GtkWidget *cell, VgTgKey key);
/* a TextCell's icon on the colourful tile (setColorfulIcon), from `top` to `bottom` */
void        vg_tg_cell_set_tile        (GtkWidget *cell, guint32 top, guint32 bottom);
/* a SessionCell's circle: `icon` over the gradient of `top` to `bottom` */
void        vg_tg_cell_set_circle      (GtkWidget *cell, const char *icon, VgTgKey top, VgTgKey bottom);
/* a check cell's switch */
gboolean    vg_tg_cell_get_active      (GtkWidget *cell);
void        vg_tg_cell_set_active      (GtkWidget *cell, gboolean active, gboolean animate);

/* Telegram's single choice alert (AlertsCreator.createSingleChoiceDialog): `title`, a RadioColorCell for each of
 * `labels`, Cancel. A tap on one marks it, calls `picked` and closes the alert. */
typedef void (*VgTgPicked) (guint index, gpointer data);
GtkWidget  *vg_tg_choice_new           (GtkWidget *from, const char *title, const char *const *labels,
                                        guint selected, VgTgPicked picked, gpointer data);
/* for tests: the choice open in `window` picks `index` as a tap does; FALSE when none is open */
gboolean    vg_tg_choice_pick          (GtkWidget *window, guint index);

G_END_DECLS
