/* vg-about: VibeGram's About sheet (vg-about.h). */
#include "vg-about.h"

#include "vg-config.h"
#include "vg-pages.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define ICON_SIZE 128

static void
on_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  /* not the error's text: it has the address in it */
  if (!gtk_uri_launcher_launch_finish (GTK_URI_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    g_warning ("About: the page could not be opened (%s %d)", g_quark_to_string (error->domain), error->code);
}

static void
on_link_row (GtkWidget *row, gpointer uri)
{
  g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (uri);

  gtk_uri_launcher_launch (launcher, GTK_WINDOW (gtk_widget_get_root (row)), NULL, on_launched, NULL);
}

static GtkWidget *
scrolled (GtkWidget *child)
{
  GtkWidget *scroll = spongy_scroll_view_new ();

  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), child);
  return scroll;
}

static GtkWidget *
add_row (VibeosCardList *list, const char *title, const char *summary, gboolean link)
{
  GtkWidget *row = vibeos_list_row_new (title, summary);

  if (link)
    vibeos_list_row_set_end_icon (VIBEOS_LIST_ROW (row), "vibeos-external-link-symbolic");
  else
    vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
  vibeos_card_list_append (list, row);
  return row;
}

static GtkWidget *
text_card (const char *text)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_widget_add_css_class (label, "vibeos-sheet-text");
  return label;
}

/* a page of sections: title, text, title, text, ..., NULL */
static GtkWidget *
sections_page (const char *const *sections)
{
  GtkWidget *list = vibeos_card_list_new ();

  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 0, 24);
  for (guint i = 0; sections[i] && sections[i + 1]; i += 2)
    {
      vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), sections[i]);
      vibeos_card_list_append (VIBEOS_CARD_LIST (list), text_card (sections[i + 1]));
    }
  return scrolled (list);
}

static void
on_credits (GtkWidget *row, VibeosSheet *sheet)
{
  const char *const sections[] = {
    _("TDLib"),
    _("VibeGram reaches Telegram through TDLib, the Telegram Database Library, © Aliaksei Levin and Arseny Smirnov, "
      "under the Boost Software License 1.0 (github.com/tdlib/td)."),
    _("QR Code generator"),
    _("QR codes by Project Nayuki's QR Code generator library, under the MIT licence (nayuki.io)."),
    _("Font Awesome"),
    _("Icons from Font Awesome Free by Fonticons, Inc., under CC BY 4.0 (fontawesome.com)."),
    _("VibeOS"),
    _("Made for VibeOS by the VibeOS Project, with GTK and GStreamer (github.com/pulpoff/vibeos)."),
    NULL,
  };

  vibeos_sheet_push (sheet, _("Credits"), sections_page (sections));
}

static void
on_legal (GtkWidget *row, VibeosSheet *sheet)
{
  const char *const sections[] = {
    _("Unofficial"),
    _("VibeGram is an unofficial Telegram client. It uses the Telegram API and your Telegram account, and it is not "
      "made, checked or endorsed by Telegram. Telegram is a trademark of Telegram FZ-LLC."),
    _("Licence"),
    _("VibeGram is free software: you can share and change it under the GNU General Public License, version 3 or (at "
      "your option) any later version. It comes with no warranty. Its source code is at "
      "vibeos.top/apt/sources/vibegram."),
    _("Your data"),
    _("VibeGram talks only to Telegram's own servers. It sends nothing anywhere else: no statistics, no crash "
      "reports, no update checks. What it keeps of deleted and edited messages stays on this device."),
    NULL,
  };

  vibeos_sheet_push (sheet, _("Legal"), sections_page (sections));
}

static GtkWidget *
main_page (VibeosSheet *sheet)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *icon = gtk_image_new_from_icon_name ("vibeos.VibeGram");
  GtkWidget *name = gtk_label_new (_("VibeGram"));
  GtkWidget *what = gtk_label_new (_("An unofficial Telegram client for VibeOS"));
  g_autofree char *version_text = g_strdup_printf (_("Version %s"), VG_VERSION);
  GtkWidget *version = gtk_label_new (version_text);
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
  gtk_label_set_wrap (GTK_LABEL (what), TRUE);
  gtk_label_set_justify (GTK_LABEL (what), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (what, "vibeos-about-developer");
  gtk_widget_add_css_class (what, "vg-about-what");
  gtk_box_append (GTK_BOX (box), what);
  gtk_widget_set_halign (version, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (version, "vibeos-about-version");
  gtk_box_append (GTK_BOX (box), version);

  vibeos_card_list_set_margins (cards, 24, 16);
  row = add_row (cards, _("Source code"), _("GPL-3.0-or-later"), TRUE);
  g_signal_connect (row, "clicked", G_CALLBACK (on_link_row), (gpointer) VG_SOURCE_URL);
  row = add_row (cards, _("Licence"), _("GNU General Public License, version 3 or later"), TRUE);
  g_signal_connect (row, "clicked", G_CALLBACK (on_link_row), (gpointer) VG_LICENCE_URL);
  vibeos_card_list_add_group (cards, NULL);
  row = add_row (cards, _("Report an Issue"), NULL, TRUE);
  g_signal_connect (row, "clicked", G_CALLBACK (on_link_row), (gpointer) VG_ISSUES_URL);
  vibeos_card_list_add_group (cards, NULL);
  row = add_row (cards, _("Credits"), _("TDLib and the rest VibeGram is made with"), FALSE);
  g_signal_connect (row, "clicked", G_CALLBACK (on_credits), sheet);
  row = add_row (cards, _("Legal"), NULL, FALSE);
  g_signal_connect (row, "clicked", G_CALLBACK (on_legal), sheet);
  gtk_box_append (GTK_BOX (box), list);
  return scrolled (box);
}

void
vg_about_present (GtkWidget *from)
{
  GtkWidget *sheet = vibeos_sheet_new (NULL);
  g_autofree char *label = g_strdup_printf (_("About %s"), _("VibeGram"));

  gtk_accessible_update_property (GTK_ACCESSIBLE (sheet), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_add_css_class (sheet, "vibeos-about");
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), main_page (VIBEOS_SHEET (sheet)));
  vibeos_sheet_present (VIBEOS_SHEET (sheet), from);
}

/* ---- the menu's last items ---- */

/* `from` is the page the menu is over: it is there as long as the menu is */
static void
menu_settings (gpointer data)
{
  vg_window_open_settings (data);
}

static void
menu_about (gpointer data)
{
  vg_about_present (data);
}

void
vg_about_menu_append (gpointer menu, GtkWidget *from)
{
  vibeos_menu_append (menu, _("Settings"), menu_settings, from);
  vibeos_menu_append (menu, _("About"), menu_about, from);
}
