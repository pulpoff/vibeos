/* dictate-settings-rows: what Vibe's Settings pages are made of, shared by the first page (dictate-settings.h) and
 * its sub-pages (Voice and sounds, Language, Making apps, and the small ones in dictate-settings.c): a sub-page with
 * its top bar and Back, a switch row bound to a key, a row that opens something, and Android's single-choice dialog,
 * which writes the choice itself, so that its answer needs no page (the page may have gone by then). */
#pragma once

#include <gtk/gtk.h>
#include <vibeos.h>

G_BEGIN_DECLS

/* a sub-page titled `title`: the small top bar with Back, which pops `pages`, over a scrolled column in the
 * settings' clamp. The rows go in `*cards`, a card list already in the column; `*column` (or NULL) is the column, for
 * a note under the cards */
GtkWidget *dictate_settings_subpage_new (VibeosPageStack *pages, const char *title, GtkWidget **column,
                                         GtkWidget **cards);
/* a row with a switch that follows `key`, a boolean of `settings`, both ways */
GtkWidget *dictate_settings_switch_row  (GSettings *settings, GtkWidget *cards, const char *title,
                                         const char *summary, const char *key);
/* a row with a switch the caller keeps in step (a key read with an override, or two keys): its switch is returned in
 * `*toggle`, and the row is not bound */
GtkWidget *dictate_settings_toggle_row  (GtkWidget *cards, const char *title, const char *summary,
                                         GtkWidget **toggle);
/* a row that opens a page or a dialog: a chevron, and `clicked` with `data` */
GtkWidget *dictate_settings_link_row    (GtkWidget *cards, const char *title, const char *summary, GCallback clicked,
                                         gpointer data);
/* a line of text that is no button: what something means, where something goes */
GtkWidget *dictate_settings_info_row    (GtkWidget *cards, const char *title, const char *summary);

/* what dictate_settings_ask runs once the user agreed */
typedef void (*DictateSettingsThen) (gpointer data);
/* a question over `window` (`title`, `message`, and Cancel beside `ok`), which runs `then` with `data` on `ok`, while
 * `page` is still there. `destroy` (or NULL) frees `data` once the dialog has gone, answered or not */
void       dictate_settings_ask         (GtkWidget *window, GtkWidget *page, const char *title, const char *message,
                                         const char *ok, DictateSettingsThen then, gpointer data,
                                         GDestroyNotify destroy);
/* The same, asked only while Vision help is on; off, `then` runs at once. For what a blind user relies on, which one
 * stray tap would otherwise change (normal-r1 P1-7): the language, power twice, the calls and the messages */
void       dictate_settings_ask_if_vision (GtkWidget *window, GtkWidget *page, const char *title,
                                           const char *message, const char *ok, DictateSettingsThen then,
                                           gpointer data, GDestroyNotify destroy);
/* a dialog that says what went wrong (`title`, the reason under it) over `window`, and a screen reader says it too
 * (normal-r1 P2-24) */
void       dictate_settings_failed      (GtkWidget *window, const char *title, const char *reason);

/* `index` of the labels was chosen in dictate_settings_choose: written into `settings` here */
typedef void (*DictateSettingsChosen) (GSettings *settings, guint index);
/* Android's single-choice list over `window`: a radio row for each of the `n` labels, `current` checked, with
 * `summaries` (or NULL) under them, and Cancel. A tap calls `chosen` with `settings`, which the dialog holds */
void       dictate_settings_choose      (GtkWidget *window, GSettings *settings, const char *title,
                                         const char *const *labels, const char *const *summaries, guint n,
                                         guint current, DictateSettingsChosen chosen);

G_END_DECLS
