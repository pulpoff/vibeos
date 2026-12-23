/* vibeos-about: see vibeos-about.h. The sheet's first page is built at once; Credits and Legal are built when they
 * are opened, from a copy of the app's sections kept on the sheet. */
#include "vibeos-about.h"
#include "vibeos-card-list.h"
#include "vibeos-list-row.h"
#include "vibeos-sheet.h"

#include "vibeos-style.h"

#include <glib/gi18n-lib.h>
#include <math.h>
#include <spongy-gtk.h>
#include <string.h>

/* debian/changelog's newest version, without its epoch: meson.build passes it in */
#ifndef VIBEOS_RELEASE
#define VIBEOS_RELEASE ""
#endif

#define DEVELOPER     "VibeOS Project"
#define WEBSITE       "https://vibeos.top"
#define ISSUES        "https://github.com/pulpoff/vibeos/issues"
#define ICON_SIZE     128
#define LINK_ICON     "vibeos-external-link-symbolic"

/* what every app's Credits and Legal say first: title, text, ..., NULL; translated when shown */
static const char *const vibeos_credits[] = {
  N_("Developed by"),
  /* TRANSLATORS: keep the link's markup as it is */
  N_("The VibeOS Project\n<a href=\"https://github.com/pulpoff/vibeos\">github.com/pulpoff/vibeos</a>"),
  N_("Built on"),
  N_("Debian, GNOME and GTK."),
  NULL,
};

static const char *const vibeos_legal[] = {
  "VibeOS",
  /* TRANSLATORS: keep the markup (the link and the line breaks) as it is */
  N_("© 2026 pulpoff and the VibeOS contributors\n\n"
     "Free and open source software: "
     "<a href=\"https://github.com/pulpoff/vibeos/blob/main/LICENSING.md\">GNU GPL 3.0 or later</a>, "
     "and the GNU LGPL 2.1 or later for the libraries apps use. "
     "VibeOS comes with absolutely no warranty.\n\n"
     "Some of its icons and images come from the Android Open Source Project and LineageOS, under the Apache "
     "License 2.0, and so do many of its translations."),
  NULL,
};

/* the app's sections, kept for the pages: title, text, title, text, ... */
typedef struct {
  GPtrArray *credits, *legal;
} About;

static void
about_free (gpointer data)
{
  About *about = data;

  g_ptr_array_unref (about->credits);
  g_ptr_array_unref (about->legal);
  g_free (about);
}

static GPtrArray *
copy_sections (const VibeosAboutSection *sections)
{
  GPtrArray *copy = g_ptr_array_new_with_free_func (g_free);

  for (const VibeosAboutSection *s = sections; s && s->title; s++)
    {
      g_ptr_array_add (copy, g_strdup (g_dgettext (NULL, s->title)));
      g_ptr_array_add (copy, g_strdup (s->text ? g_dgettext (NULL, s->text) : ""));
    }
  return copy;
}

const char *
vibeos_release (void)
{
  return VIBEOS_RELEASE;
}

/* ---- the parts ------------------------------------------------------------------------------------------------- */

static GtkWidget *
scrolled (GtkWidget *child)
{
  GtkWidget *scroll = spongy_scroll_view_new ();

  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), child);
  return scroll;
}

static void
on_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  if (!gtk_uri_launcher_launch_finish (GTK_URI_LAUNCHER (source), result, &error)
      && !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    g_message ("About: %s", error->message);
}

/* a web page, in the browser, over the window `widget` is in */
static void
open_uri (GtkWidget *widget, const char *uri)
{
  g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (uri);
  GtkRoot *root = gtk_widget_get_root (widget);

  gtk_uri_launcher_launch (launcher, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL, NULL, on_launched, NULL);
}

static void
on_link_row (VibeosListRow *row, gpointer uri)
{
  open_uri (GTK_WIDGET (row), uri);
}

static GtkWidget *
add_row (VibeosCardList *list, const char *title, const char *end_icon)
{
  GtkWidget *row = vibeos_list_row_new (title, NULL);

  if (end_icon)
    vibeos_list_row_set_end_icon (VIBEOS_LIST_ROW (row), end_icon);
  else
    vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
  vibeos_card_list_append (list, row);
  return row;
}

/* ---- a section's text, its links tapped without GtkLabel's link handling ----
 *
 * A GtkLabel with links claims every touch that starts on it, at the press: the page's scroll view under it is
 * refused the touch, and a drag on the text did not scroll Credits or Legal. So the <a> become underlined text in
 * the primary colour, their places in the text kept, and a tap on one (a press and release that did not become the
 * page's drag) emits the label's "activate-link", whose default opens the address in the browser. */

typedef struct {
  int   start, end;
  char *uri;
} TextLink;

typedef struct {
  GString *out;
  GArray  *links;
  gsize    offset;
  char    *color;
} TextParse;

static void
text_link_clear (gpointer data)
{
  g_free (((TextLink *) data)->uri);
}

static void
text_start (GMarkupParseContext *context, const char *name, const char **names, const char **values, gpointer data,
            GError **error)
{
  TextParse *t = data;

  if (!strcmp (name, "markup"))
    return;
  if (!strcmp (name, "a"))
    {
      TextLink link = { (int) t->offset, (int) t->offset, NULL };

      for (guint i = 0; names[i]; i++)
        if (!strcmp (names[i], "href"))
          link.uri = g_strdup (values[i]);
      g_array_append_val (t->links, link);
      g_string_append_printf (t->out, "<span underline=\"single\" foreground=\"%s\">", t->color);
      return;
    }
  g_string_append_printf (t->out, "<%s", name);
  for (guint i = 0; names[i]; i++)
    {
      g_autofree char *value = g_markup_escape_text (values[i], -1);

      g_string_append_printf (t->out, " %s=\"%s\"", names[i], value);
    }
  g_string_append_c (t->out, '>');
}

static void
text_end (GMarkupParseContext *context, const char *name, gpointer data, GError **error)
{
  TextParse *t = data;

  if (!strcmp (name, "markup"))
    return;
  if (!strcmp (name, "a"))
    {
      if (t->links->len)
        g_array_index (t->links, TextLink, t->links->len - 1).end = (int) t->offset;
      g_string_append (t->out, "</span>");
      return;
    }
  g_string_append_printf (t->out, "</%s>", name);
}

static void
text_text (GMarkupParseContext *context, const char *text, gsize len, gpointer data, GError **error)
{
  TextParse *t = data;
  g_autofree char *escaped = g_markup_escape_text (text, (gssize) len);

  g_string_append (t->out, escaped);
  t->offset += len;
}

static void
text_apply (GtkLabel *label)
{
  static const GMarkupParser parser = { text_start, text_end, text_text, NULL, NULL };
  const char *markup = g_object_get_data (G_OBJECT (label), "vibeos-about-markup");
  GdkRGBA primary = vibeos_color (VIBEOS_PRIMARY);
  g_autofree char *wrapped = g_strconcat ("<markup>", markup ? markup : "", "</markup>", NULL);
  TextParse t = { g_string_new (NULL), g_array_new (FALSE, TRUE, sizeof (TextLink)), 0, NULL };
  g_autoptr (GMarkupParseContext) context = g_markup_parse_context_new (&parser, 0, &t, NULL);

  g_array_set_clear_func (t.links, text_link_clear);
  t.color = g_strdup_printf ("#%02x%02x%02x", (int) round (primary.red * 255), (int) round (primary.green * 255),
                             (int) round (primary.blue * 255));
  if (g_markup_parse_context_parse (context, wrapped, -1, NULL) && g_markup_parse_context_end_parse (context, NULL))
    gtk_label_set_markup (label, t.out->str);
  else
    {
      g_array_set_size (t.links, 0);
      gtk_label_set_text (label, markup ? markup : "");
    }
  g_object_set_data_full (G_OBJECT (label), "vibeos-about-links", t.links, (GDestroyNotify) g_array_unref);
  g_string_free (t.out, TRUE);
  g_free (t.color);
}

static const char *
text_link_at (GtkLabel *label, double x, double y)
{
  GArray *links = g_object_get_data (G_OBJECT (label), "vibeos-about-links");
  int lx, ly, index, trailing;

  if (!links || !links->len)
    return NULL;
  gtk_label_get_layout_offsets (label, &lx, &ly);
  if (!pango_layout_xy_to_index (gtk_label_get_layout (label), (int) ((x - lx) * PANGO_SCALE),
                                 (int) ((y - ly) * PANGO_SCALE), &index, &trailing))
    return NULL;
  for (guint i = 0; i < links->len; i++)
    {
      TextLink *link = &g_array_index (links, TextLink, i);

      if (link->uri && index >= link->start && index < link->end)
        return link->uri;
    }
  return NULL;
}

static void
on_text_released (GtkGestureClick *click, int n_press, double x, double y, GtkLabel *label)
{
  g_autofree char *uri = n_press == 1 ? g_strdup (text_link_at (label, x, y)) : NULL;
  gboolean handled = FALSE;

  if (!uri)
    return;
  gtk_gesture_set_state (GTK_GESTURE (click), GTK_EVENT_SEQUENCE_CLAIMED);
  g_signal_emit_by_name (label, "activate-link", uri, &handled);
}

static void
on_text_motion (GtkEventControllerMotion *motion, double x, double y, GtkLabel *label)
{
  gtk_widget_set_cursor_from_name (GTK_WIDGET (label), text_link_at (label, x, y) ? "pointer" : NULL);
}

/* a section's text on its card; its links open in the browser (GtkLabel's "activate-link" default) */
static GtkWidget *
text_card (const char *markup)
{
  GtkWidget *label = gtk_label_new (NULL);
  GtkGesture *click = gtk_gesture_click_new ();
  GtkEventController *motion = gtk_event_controller_motion_new ();

  g_object_set_data_full (G_OBJECT (label), "vibeos-about-markup", g_strdup (markup), g_free);
  text_apply (GTK_LABEL (label));
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (text_apply), label, G_CONNECT_SWAPPED);
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (click), GDK_BUTTON_PRIMARY);
  g_signal_connect (click, "released", G_CALLBACK (on_text_released), label);
  gtk_widget_add_controller (label, GTK_EVENT_CONTROLLER (click));
  g_signal_connect (motion, "motion", G_CALLBACK (on_text_motion), label);
  gtk_widget_add_controller (label, motion);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_widget_add_css_class (label, "vibeos-sheet-text");
  return label;
}

/* Credits or Legal: VibeOS's sections, then the app's, each a header over a card */
static GtkWidget *
sections_page (const char *const *own, GPtrArray *app)
{
  GtkWidget *list = vibeos_card_list_new ();

  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 0, 24);
  for (guint i = 0; own[i] && own[i + 1]; i += 2)
    {
      vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), _(own[i]));
      vibeos_card_list_append (VIBEOS_CARD_LIST (list), text_card (_(own[i + 1])));
    }
  for (guint i = 0; i + 1 < app->len; i += 2)
    {
      vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), g_ptr_array_index (app, i));
      vibeos_card_list_append (VIBEOS_CARD_LIST (list), text_card (g_ptr_array_index (app, i + 1)));
    }
  return scrolled (list);
}

static About *
about_of (GtkWidget *row)
{
  return g_object_get_data (G_OBJECT (gtk_widget_get_ancestor (row, VIBEOS_TYPE_SHEET)), "vibeos-about");
}

static void
on_credits (VibeosListRow *row, VibeosSheet *sheet)
{
  vibeos_sheet_push (sheet, _("Credits"), sections_page (vibeos_credits, about_of (GTK_WIDGET (row))->credits));
}

static void
on_legal (VibeosListRow *row, VibeosSheet *sheet)
{
  vibeos_sheet_push (sheet, _("Legal"), sections_page (vibeos_legal, about_of (GTK_WIDGET (row))->legal));
}

/* the first page: the app, then the rows, in libadwaita's groups (its website; its issues; credits and legal) */
static GtkWidget *
main_page (VibeosSheet *sheet, const VibeosAboutInfo *info)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *icon = gtk_image_new_from_icon_name (info->icon_name);
  GtkWidget *name = gtk_label_new (g_dgettext (NULL, info->name));
  GtkWidget *developer = gtk_label_new (DEVELOPER);
  GtkWidget *version = gtk_label_new (vibeos_release ());
  GtkWidget *list = vibeos_card_list_new ();
  VibeosCardList *cards = VIBEOS_CARD_LIST (list);
  GtkWidget *row;

  gtk_image_set_pixel_size (GTK_IMAGE (icon), ICON_SIZE);
  gtk_widget_add_css_class (icon, "vibeos-about-icon");
  gtk_box_append (GTK_BOX (box), icon);

  gtk_label_set_wrap (GTK_LABEL (name), TRUE);
  gtk_label_set_justify (GTK_LABEL (name), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (name, "vibeos-about-name");
  gtk_accessible_update_property (GTK_ACCESSIBLE (name), GTK_ACCESSIBLE_PROPERTY_LEVEL, 1, -1);
  gtk_box_append (GTK_BOX (box), name);

  gtk_label_set_wrap (GTK_LABEL (developer), TRUE);
  gtk_label_set_justify (GTK_LABEL (developer), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (developer, "vibeos-about-developer");
  gtk_box_append (GTK_BOX (box), developer);

  /* the version in a pill, as libadwaita's */
  gtk_widget_set_halign (version, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (version, "vibeos-about-version");
  gtk_widget_set_visible (version, *vibeos_release () != '\0');
  gtk_box_append (GTK_BOX (box), version);

  vibeos_card_list_set_margins (cards, 24, 16);
  row = add_row (cards, _("Website"), LINK_ICON);
  g_signal_connect (row, "clicked", G_CALLBACK (on_link_row), (gpointer) WEBSITE);
  vibeos_card_list_add_group (cards, NULL);
  row = add_row (cards, _("Report an Issue"), LINK_ICON);
  g_signal_connect (row, "clicked", G_CALLBACK (on_link_row), (gpointer) ISSUES);
  vibeos_card_list_add_group (cards, NULL);
  row = add_row (cards, _("Credits"), NULL);
  g_signal_connect (row, "clicked", G_CALLBACK (on_credits), sheet);
  row = add_row (cards, _("Legal"), NULL);
  g_signal_connect (row, "clicked", G_CALLBACK (on_legal), sheet);
  gtk_box_append (GTK_BOX (box), list);

  return scrolled (box);
}

GtkWidget *
vibeos_about_present (GtkWidget *parent, const VibeosAboutInfo *info)
{
  g_autofree char *label = NULL;
  GtkWidget *sheet;
  About *about;

  g_return_val_if_fail (GTK_IS_WIDGET (parent), NULL);
  g_return_val_if_fail (info != NULL && info->name != NULL, NULL);

  sheet = vibeos_sheet_new (NULL);
  /* TRANSLATORS: the About sheet's name for a screen reader; %s is the app's name */
  label = g_strdup_printf (_("About %s"), g_dgettext (NULL, info->name));
  gtk_accessible_update_property (GTK_ACCESSIBLE (sheet), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  about = g_new0 (About, 1);
  about->credits = copy_sections (info->credits);
  about->legal = copy_sections (info->legal);
  g_object_set_data_full (G_OBJECT (sheet), "vibeos-about", about, about_free);
  gtk_widget_add_css_class (sheet, "vibeos-about");
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), main_page (VIBEOS_SHEET (sheet), info));
  vibeos_sheet_present (VIBEOS_SHEET (sheet), parent);
  return sheet;
}
