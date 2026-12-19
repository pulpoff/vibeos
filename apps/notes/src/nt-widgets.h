/* Small widgets the screens share: a picture kept to its shape, a chip, a checkbox, an icon button with its name,
 * a label in the app's styles. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* a picture as wide as it is given and as tall as its shape (width / height) makes it, at most `max_ratio` times its
 * width; the file read in a thread */
GtkWidget *nt_picture_new          (const char *path, int width, int height, double max_ratio, int load_size);
/* the file read again (a drawing drawn on) */
void       nt_picture_reload       (GtkWidget *picture);

/* a label with `css` classes (space separated), wrapping when `wrap` */
GtkWidget *nt_label_new            (const char *text, const char *css, gboolean wrap);

/* a chip: an icon (or none) and a text in a rounded outline, libvibeos's (vibeos-chip); `struck` draws the text struck
 * through */
GtkWidget *nt_chip_new             (const char *icon_name, const char *text, gboolean struck);
/* the same on a card, where it is no chip but what the note has (its reminder, a label, a recording's length): smaller,
 * as Keep's, or a phone's card had room for "Tomorrow,…" only */
GtkWidget *nt_tag_new              (const char *icon_name, const char *text, gboolean struck);

/* A Font Awesome glyph (nt-fa-*) fills its square, where a Material Symbols one (libvibeos's ⋮ and ☰, the icons of
 * the other apps' bars) keeps inside a 20 dp area of its 24 and is often smaller: drawn this size, in a button or a FAB
 * where libvibeos draws a glyph at 24, the app's glyphs are as large as theirs */
#define NT_FA_GLYPH 20

/* an icon button with its name for a screen reader (and as its tooltip); a Font Awesome glyph NT_FA_GLYPH dp */
GtkWidget *nt_icon_button          (const char *icon_name, const char *name);
/* a libvibeos icon button (vibeos_top_bar_add_action's) with a Font Awesome glyph: the glyph NT_FA_GLYPH dp */
void       nt_icon_button_fit      (GtkWidget *button);

/* the checkbox of a checklist item: a rounded square, ticked when checked; `size` dp. A tap emits "toggled". */
#define NT_TYPE_CHECK (nt_check_get_type ())
G_DECLARE_FINAL_TYPE (NtCheck, nt_check, NT, CHECK, GtkWidget)
GtkWidget *nt_check_new            (gboolean active, int size);
void       nt_check_set_active     (NtCheck *self, gboolean active);
gboolean   nt_check_get_active     (NtCheck *self);
/* neither ticked nor not: a dash (a label on some of the notes chosen) */
void       nt_check_set_mixed      (NtCheck *self, gboolean mixed);
/* a check that only shows (a card's): no taps */
void       nt_check_set_static     (NtCheck *self, gboolean is_static);

/* chips in a line, wrapping to the next when the line is full, each as wide as its text (GtkFlowBox would give them
 * columns); `spacing` dp between them and between the lines */
#define NT_TYPE_WRAP (nt_wrap_get_type ())
G_DECLARE_FINAL_TYPE (NtWrap, nt_wrap, NT, WRAP, GtkWidget)
GtkWidget *nt_wrap_new             (int spacing);
void       nt_wrap_append          (NtWrap *self, GtkWidget *child);
void       nt_wrap_remove_all      (NtWrap *self);

/* a GtkTextView that takes the height of its text again whenever its text or its width changes (GTK leaves a text
 * view laid out inside its parent's allocation at the height it had, 0 for a new one: its own resize is lost) */
#define NT_TYPE_TEXT_VIEW (nt_text_view_get_type ())
G_DECLARE_FINAL_TYPE (NtTextView, nt_text_view, NT, TEXT_VIEW, GtkTextView)
GtkWidget *nt_text_view_new        (void);

/* a centred empty screen: a large icon and a line under it */
GtkWidget *nt_empty_new            (const char *icon_name, const char *text);

G_END_DECLS
