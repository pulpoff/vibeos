/* dictate-download-dialog: see dictate-download-dialog.h.
 *
 * One Offer goes through the dialogs: asked, downloading, failed (and retried). Each dialog holds a reference to it
 * until it is gone; the progress dialog going (it is answered, or the window closes) stops its download.
 *
 * When the recogniser's library is missing, its package is looked up as soon as the user is asked (for its size),
 * installed first in the progress dialog (PackageKit's steps and percentage), and the files come after it. Once
 * installed, the library is loaded the first time the language is heard (dlopen): no restart. */
#include "dictate-download-dialog.h"
#include "dictate-download.h"
#include "dictate-models.h"
#include "dictate-package.h"
#include "dictate-recogniser.h"
#include "dictate-voice-find.h"

#include <glib/gi18n-lib.h>
#include <string.h>
#include <vibeos.h>

/* what is wanted: a language, heard and spoken; a language's voice alone (an app that only speaks); or the other voice
 * Vibe may speak it in (dictate_voice_find_other) */
typedef enum { WANT_LANGUAGE, WANT_VOICE, WANT_OTHER_VOICE } Want;

/* what a language lacks */
typedef struct {
  const DictatePack *packs[2];
  guint n;
  const DictateRecogniserClass *library;        /* its recogniser, whose library is not installed */
  const char *package;                          /* the library's package, to install */
  gboolean nothing;                             /* something it lacks has no download */
} Needs;

/* what Vibe handed in (dictate_download_set_talk): its conversation's part in a download */
static const DictateDownloadTalk *talk_hooks;

void
dictate_download_set_talk (const DictateDownloadTalk *talk)
{
  talk_hooks = talk;
}

/* Vibe's voice: one in its voices, or the one chosen in its settings */
static gboolean
talk_has_voice (DictateTalk *talk, const char *language)
{
  /* a conversation passed in by an app that has not said what it needs of one: its voice is not asked for */
  g_return_val_if_fail (talk_hooks && talk_hooks->has_voice, TRUE);
  return talk_hooks->has_voice (talk, language);
}

/* WANT_VOICE: an app that only speaks (Navi), which needs the language's voice and nothing else; WANT_OTHER_VOICE: the
 * other voice alone */
static void
find_needs (const char *language, DictateTalk *talk, Want want, Needs *needs)
{
  g_autoptr (DictateModel) model = NULL;
  const DictatePack *model_pack = NULL;
  const DictateModelPackage *model_package = NULL;
  const DictateRecogniserClass *recogniser;

  memset (needs, 0, sizeof *needs);
  if (want == WANT_OTHER_VOICE)
    {
      g_autofree char *voice = dictate_voice_find_other (language);
      const DictatePack *pack = voice ? NULL : dictate_pack_find (language, DICTATE_PACK_OTHER_VOICE);

      if (pack)
        needs->packs[needs->n++] = pack;
      else if (!voice)
        needs->nothing = TRUE;
      return;
    }
  if (want == WANT_VOICE)
    {
      g_autofree char *voice = dictate_voice_find (language);
      const DictatePack *pack = voice ? NULL : dictate_pack_find (language, DICTATE_PACK_VOICE);

      if (pack)
        needs->packs[needs->n++] = pack;
      else if (!voice)
        needs->nothing = TRUE;
      return;
    }
  model = dictate_model_find (language);
  model_pack = dictate_pack_find (language, DICTATE_PACK_MODEL);
  model_package = model ? NULL : dictate_model_package (language);
  recogniser = dictate_recogniser_class (model ? model->kind : model_pack ? model_pack->recogniser
                                         : model_package ? model_package->recogniser : DICTATE_MOONSHINE);
  /* code only from its package, installed by the system's package manager */
  if (!recogniser->installed ())
    {
      needs->library = recogniser;
      needs->package = recogniser->package;
    }
  /* a model that is a package of its own: installed as a recogniser's library is (the dialog says so with the
   * recogniser's name, "GigaAM to install", and the package's size) */
  if (!model && model_package && !needs->package)
    {
      needs->library = recogniser;
      needs->package = model_package->package;
    }
  else if (!model)
    {
      if (model_pack)
        needs->packs[needs->n++] = model_pack;
      else
        needs->nothing = TRUE;
    }
  if (talk && !talk_has_voice (talk, language))
    {
      const DictatePack *voice = dictate_pack_find (language, DICTATE_PACK_VOICE);

      if (voice)
        needs->packs[needs->n++] = voice;
      else
        needs->nothing = TRUE;
    }
}

static guint64
needs_size (const Needs *needs)
{
  guint64 size = 0;

  for (guint i = 0; i < needs->n; i++)
    size += dictate_pack_size (needs->packs[i]);
  return size;
}

static const char *
language_name (const char *language)
{
  const DictateLanguage *known = dictate_language_lookup (language);

  return known ? known->name : language;
}

static char *
note (const char *language, DictateTalk *talk, Want want)
{
  Needs needs;

  find_needs (language, talk, want, &needs);
  if (needs.library && !needs.package)
    /* TRANSLATORS: under a language in the list; %s is a speech recogniser (Vosk) */
    return g_strdup_printf (_("Needs %s, which is not installed"), needs.library->name);
  if (needs.nothing)
    return g_strdup (_("Not available on this phone"));
  if (needs.library && needs.n)
    {
      g_autofree char *size = g_format_size (needs_size (&needs));
      /* TRANSLATORS: under a language in the list; the first %s is a speech recogniser (Vosk), the second a size */
      return g_strdup_printf (_("%s and %s to download"), needs.library->name, size);
    }
  if (needs.library)
    /* TRANSLATORS: under a language in the list; %s is a speech recogniser (Vosk) */
    return g_strdup_printf (_("%s to install"), needs.library->name);
  if (needs.nothing)
    return g_strdup (_("Not available on this phone"));
  if (needs.n)
    {
      g_autofree char *size = g_format_size (needs_size (&needs));
      /* TRANSLATORS: under a language in the list; %s is a size: 90.4 MB */
      return g_strdup_printf (_("%s to download"), size);
    }
  return NULL;
}

char *
dictate_download_note (const char *language, DictateTalk *talk)
{
  return note (language, talk, WANT_LANGUAGE);
}

char *
dictate_download_voice_note (const char *language)
{
  return note (language, NULL, WANT_VOICE);
}

/* ---------------- the offer ---------------- */

typedef struct {
  GtkWidget *window;            /* weak */
  char *language;
  DictateTalk *talk;
  char *app;                    /* an app that only speaks (dictate_download_ensure_voice): its name */
  gboolean other;               /* the other voice (dictate_download_ensure_other_voice) */
  Needs needs;
  DictateLanguageReady ready;
  gpointer data;
  DictateDownload *download;
  DictatePackage *package;      /* the recogniser's, when its library is missing */
  gboolean installed_now;       /* the package was installed in this offer */
  VibeosDialog *progress;       /* weak */
  GtkWidget *status, *percent, *bar, *sizes;
  GtkWidget *package_size, *total;      /* weak: the question's, filled in once the package is found */
  guint quarters;               /* G5: of the download, the quarters said so far */
} Offer;

static void
offer_clear (Offer *offer)
{
  if (offer->download)
    {
      g_signal_handlers_disconnect_by_data (offer->download, offer);
      dictate_download_cancel (offer->download);
      g_clear_object (&offer->download);
    }
  if (offer->package)
    {
      g_signal_handlers_disconnect_by_data (offer->package, offer);
      g_clear_object (&offer->package);
    }
  g_clear_weak_pointer (&offer->window);
  g_clear_weak_pointer (&offer->progress);
  g_clear_weak_pointer (&offer->package_size);
  g_clear_weak_pointer (&offer->total);
  g_clear_object (&offer->talk);
  g_free (offer->app);
  g_free (offer->language);
}

static void
offer_release (Offer *offer)
{
  g_rc_box_release_full (offer, (GDestroyNotify) offer_clear);
}

static Want
offer_want (Offer *offer)
{
  return offer->other ? WANT_OTHER_VOICE : offer->app ? WANT_VOICE : WANT_LANGUAGE;
}

/* the other voice's name (Chotu-TTS), for the dialogs' titles */
static const char *
other_name (Offer *offer)
{
  const DictatePack *pack = dictate_pack_find (offer->language, DICTATE_PACK_OTHER_VOICE);

  return pack ? pack->title : offer->language;
}

/* `dialog` holds the offer while it is there */
static void
hold (VibeosDialog *dialog, Offer *offer, GDestroyNotify release)
{
  g_object_set_data_full (G_OBJECT (dialog), "dictate-offer", g_rc_box_acquire (offer), release);
}

static void start (Offer *offer);

/* a title, a detail under it, and a size at the end */
static GtkWidget *
item (const char *title, const char *detail, const char *size)
{
  GtkWidget *row = gtk_grid_new ();
  GtkWidget *name = gtk_label_new (title), *under = gtk_label_new (detail), *bytes = gtk_label_new (size);

  gtk_widget_add_css_class (row, "dictate-download-item");
  gtk_widget_add_css_class (name, "dictate-download-name");
  gtk_widget_add_css_class (under, "dictate-download-detail");
  gtk_widget_add_css_class (bytes, "dictate-download-size");
  gtk_label_set_xalign (GTK_LABEL (name), 0);
  gtk_label_set_xalign (GTK_LABEL (under), 0);
  gtk_label_set_wrap (GTK_LABEL (under), TRUE);
  gtk_label_set_wrap (GTK_LABEL (name), TRUE);
  gtk_widget_set_hexpand (name, TRUE);
  gtk_widget_set_valign (bytes, GTK_ALIGN_START);
  gtk_grid_attach (GTK_GRID (row), name, 0, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (row), bytes, 1, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (row), under, 0, 1, 2, 1);
  return row;
}

static void
message_dialog (Offer *offer, const char *title, const char *message, const char *ok)
{
  VibeosDialog *dialog;

  if (!offer->window)
    return;
  dialog = vibeos_dialog_new (title);
  vibeos_dialog_set_message (dialog, message);
  vibeos_dialog_add_button (dialog, ok, VIBEOS_RESPONSE_OK);
  vibeos_dialog_present (dialog, offer->window);
}

/* --- failed */

static void
on_failed_response (VibeosDialog *dialog, int response, Offer *offer)
{
  if (response == VIBEOS_RESPONSE_OK)
    start (offer);
}

static void
show_failure (Offer *offer, const char *why)
{
  g_autofree char *title = offer->other
    /* TRANSLATORS: a dialog's title; %s is a voice's name (Chotu-TTS) */
    ? g_strdup_printf (_("The voice %s was not downloaded"), other_name (offer))
    /* TRANSLATORS: a dialog's title; %s is the language's name for itself (Deutsch) */
    : g_strdup_printf (_("%s was not downloaded"), language_name (offer->language));
  g_autofree char *message = NULL;
  VibeosDialog *dialog;

  if (offer->installed_now)
    /* TRANSLATORS: the first %s is what went wrong, the second a speech recogniser (Vosk) */
    message = g_strdup_printf (_("%s. %s was installed, but none of the files were kept on the phone."), why,
                               offer->needs.library->name);
  else
    /* TRANSLATORS: %s is what went wrong */
    message = g_strdup_printf (_("%s. Nothing of it was kept on the phone."), why);

  if (!offer->window)
    return;
  dialog = vibeos_dialog_new (title);
  vibeos_dialog_set_message (dialog, message);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Retry"), VIBEOS_RESPONSE_OK);
  hold (dialog, offer, (GDestroyNotify) offer_release);
  g_signal_connect (dialog, "response", G_CALLBACK (on_failed_response), offer);
  vibeos_dialog_present (dialog, offer->window);
}

/* --- downloading */

static guint running;           /* progress dialogs up: downloads and installations going on */

static void
progress_up_gone (gpointer data, GObject *dialog)
{
  running--;
}

gboolean
dictate_download_running (void)
{
  return running > 0;
}

/* G5: in Vibe, how far the download is, at each quarter (Vibe says it, when it may: dictate_download_set_talk) */
static void
say_quarter (Offer *offer, guint64 received, guint64 size)
{
  guint quarter = size ? (guint) (received * 4 / size) : 0;

  if (!offer->talk || offer->app || quarter <= offer->quarters || quarter > 3)
    return;
  offer->quarters = quarter;
  if (talk_hooks && talk_hooks->downloading)
    talk_hooks->downloading (offer->talk, offer->language, quarter);
}

static void
show_progress (DictateDownload *download, Offer *offer)
{
  guint64 size = dictate_download_get_size (download), received = dictate_download_get_received (download);
  const DictatePack *pack = dictate_download_get_pack (download);
  g_autofree char *percent = g_strdup_printf ("%d%%", size ? (int) (received * 100 / size) : 0);
  g_autofree char *got = g_format_size (received), *all = g_format_size (size);
  /* TRANSLATORS: the progress, two sizes: 12.3 MB of 90.4 MB */
  g_autofree char *sizes = g_strdup_printf (_("%s of %s"), got, all);
  const char *status;

  if (!offer->progress)
    return;
  say_quarter (offer, received, size);
  if (dictate_download_get_state (download) == DICTATE_DOWNLOAD_INSTALLING)
    status = pack->archive_top ? _("Unpacking and installing…") : _("Installing…");
  else
    status = pack->kind != DICTATE_PACK_MODEL ? _("Voice") : _("Speech recognition");
  gtk_label_set_text (GTK_LABEL (offer->status), status);
  gtk_label_set_text (GTK_LABEL (offer->percent), percent);
  gtk_label_set_text (GTK_LABEL (offer->sizes), sizes);
  gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (offer->bar), size ? (double) received / size : 0);
}

static void
on_finished (DictateDownload *download, Offer *offer)
{
  DictateDownloadState state = dictate_download_get_state (download);
  /* the progress dialog goes, and with it its hold on the offer: this one keeps it for what follows */
  Offer *keep = g_rc_box_acquire (offer);
  Needs left;

  if (offer->progress)
    vibeos_dialog_respond (offer->progress, VIBEOS_RESPONSE_OK);
  if (state == DICTATE_DOWNLOAD_FAILED)
    show_failure (offer, dictate_download_get_error (download));
  else if (state == DICTATE_DOWNLOAD_DONE && offer->window)
    {
      find_needs (offer->language, offer->talk, offer_want (offer), &left);
      if ((left.n || left.library || left.nothing) && offer->other)
        show_failure (offer, _("The files came, but the voice is still not ready"));
      else if (left.n || left.library || left.nothing)
        show_failure (offer, _("The files came, but the language is still not ready"));
      else
        offer->ready (offer->language, offer->data);
    }
  offer_release (keep);
}

static void
on_progress_response (VibeosDialog *dialog, int response, Offer *offer)
{
  /* Cancel, a tap outside or Back: the download stops, and what came of it goes; so does an installation that has
   * not got as far as dpkg */
  if (response != VIBEOS_RESPONSE_OK && offer->download)
    dictate_download_cancel (offer->download);
  if (response != VIBEOS_RESPONSE_OK && offer->package)
    dictate_package_cancel (offer->package);
}

/* the progress dialog gone, answered or with its window: an installation still running is asked to stop */
static void
package_gone (DictatePackage *package)
{
  if (dictate_package_get_state (package) == DICTATE_PACKAGE_INSTALLING)
    dictate_package_cancel (package);
  g_object_unref (package);
}

/* the files after the package: the second half of the progress dialog */
static void start_files (Offer *offer);

static void
show_package (DictatePackage *package, Offer *offer)
{
  double fraction = dictate_package_get_fraction (package);
  g_autofree char *percent = fraction >= 0 ? g_strdup_printf ("%d%%", (int) (fraction * 100)) : g_strdup ("");
  g_autofree char *name = NULL;

  if (!offer->progress)
    return;
  /* TRANSLATORS: in the progress dialog; %s is a speech recogniser (Vosk) */
  name = g_strdup_printf (_("%s speech recogniser"), offer->needs.library->name);
  gtk_label_set_text (GTK_LABEL (offer->status), name);
  gtk_label_set_text (GTK_LABEL (offer->percent), percent);
  gtk_label_set_text (GTK_LABEL (offer->sizes), dictate_package_get_status (package));
  if (fraction >= 0)
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (offer->bar), fraction);
  else
    gtk_progress_bar_pulse (GTK_PROGRESS_BAR (offer->bar));
}

/* the package's step in the progress dialog */
static void
on_package_progress (DictatePackage *package, Offer *offer)
{
  DictatePackageState state = dictate_package_get_state (package);

  if (!offer->progress)
    return;
  if (state == DICTATE_PACKAGE_INSTALLED)
    {
      g_signal_handlers_disconnect_by_func (package, on_package_progress, offer);
      offer->installed_now = TRUE;
      start_files (offer);
    }
  else if (state == DICTATE_PACKAGE_FAILED)
    {
      Offer *keep = g_rc_box_acquire (offer);

      g_signal_handlers_disconnect_by_func (package, on_package_progress, offer);
      vibeos_dialog_respond (offer->progress, VIBEOS_RESPONSE_OK);
      show_failure (offer, dictate_package_get_error (package));
      offer_release (keep);
    }
  else
    show_package (package, offer);
}

/* a progress dialog gone, answered or with its window: its download (not a retry's) stops if it has not finished */
static void
progress_gone (DictateDownload *download)
{
  dictate_download_cancel (download);
  g_object_unref (download);
}

static void
start (Offer *offer)
{
  g_autofree char *title = offer->other
    /* TRANSLATORS: a dialog's title; %s is a voice's name (Chotu-TTS) */
    ? g_strdup_printf (_("Downloading the voice %s"), other_name (offer))
    /* TRANSLATORS: a dialog's title; %s is the language's name for itself (Deutsch) */
    : g_strdup_printf (_("Downloading %s"), language_name (offer->language));
  VibeosDialog *dialog;
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  if (!offer->window)
    return;
  if (offer->download)
    {
      g_signal_handlers_disconnect_by_data (offer->download, offer);
      g_clear_object (&offer->download);
    }
  offer->quarters = 0;
  dialog = vibeos_dialog_new (title);
  offer->status = gtk_label_new (NULL);
  offer->percent = gtk_label_new (NULL);
  offer->sizes = gtk_label_new (NULL);
  offer->bar = gtk_progress_bar_new ();
  gtk_widget_add_css_class (offer->status, "dictate-download-status");
  gtk_widget_add_css_class (offer->percent, "dictate-download-percent");
  gtk_widget_add_css_class (offer->sizes, "dictate-download-detail");
  gtk_widget_add_css_class (offer->bar, "dictate-progress");
  gtk_label_set_xalign (GTK_LABEL (offer->status), 0);
  gtk_label_set_xalign (GTK_LABEL (offer->sizes), 0);
  gtk_label_set_ellipsize (GTK_LABEL (offer->status), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (offer->status, TRUE);
  gtk_box_append (GTK_BOX (head), offer->status);
  gtk_box_append (GTK_BOX (head), offer->percent);
  gtk_box_append (GTK_BOX (content), head);
  gtk_box_append (GTK_BOX (content), offer->bar);
  gtk_box_append (GTK_BOX (content), offer->sizes);
  vibeos_dialog_set_content (dialog, content);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  hold (dialog, offer, (GDestroyNotify) offer_release);
  g_set_weak_pointer (&offer->progress, dialog);
  running++;
  g_object_weak_ref (G_OBJECT (dialog), progress_up_gone, NULL);
  g_signal_connect (dialog, "response", G_CALLBACK (on_progress_response), offer);

  /* the package first, when there is one to install; the files once it is in */
  if (offer->needs.package && !offer->package)
    offer->package = dictate_package_new (offer->needs.package);
  if (offer->package && dictate_package_get_state (offer->package) != DICTATE_PACKAGE_INSTALLED)
    {
      g_object_set_data_full (G_OBJECT (dialog), "dictate-package", g_object_ref (offer->package),
                              (GDestroyNotify) package_gone);
      g_signal_handlers_disconnect_by_data (offer->package, offer);
      g_signal_connect (offer->package, "changed", G_CALLBACK (on_package_progress), offer);
      vibeos_dialog_present (dialog, offer->window);
      dictate_package_install (offer->package);
      show_package (offer->package, offer);
      return;
    }
  vibeos_dialog_present (dialog, offer->window);
  start_files (offer);
}

static void
start_files (Offer *offer)
{
  VibeosDialog *dialog = offer->progress;
  Needs left;

  if (!dialog)
    return;
  /* nothing to download (the package was all it lacked): ready */
  if (offer->needs.n == 0)
    {
      Offer *keep = g_rc_box_acquire (offer);

      vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
      find_needs (offer->language, offer->talk, offer_want (offer), &left);
      if (offer->window && !left.library && !left.n && !left.nothing)
        offer->ready (offer->language, offer->data);
      else if (offer->window)
        show_failure (offer, _("The package was installed, but the language is still not ready"));
      offer_release (keep);
      return;
    }
  offer->download = dictate_download_new (offer->needs.packs, offer->needs.n);
  g_object_set_data_full (G_OBJECT (dialog), "dictate-download", g_object_ref (offer->download),
                          (GDestroyNotify) progress_gone);
  g_signal_connect (offer->download, "progress", G_CALLBACK (show_progress), offer);
  g_signal_connect (offer->download, "finished", G_CALLBACK (on_finished), offer);
  show_progress (offer->download, offer);
  dictate_download_start (offer->download);
}

/* --- asked */

static void
on_offer_response (VibeosDialog *dialog, int response, Offer *offer)
{
  if (response == VIBEOS_RESPONSE_OK)
    start (offer);
}

/* "1.2 MB in all": the files and the package, once its size is known */
static char *
total_text (Offer *offer)
{
  guint64 size = needs_size (&offer->needs);
  g_autofree char *total = NULL;

  if (offer->package)
    size += dictate_package_get_size (offer->package);
  total = g_format_size (size);
  /* TRANSLATORS: the sum of the sizes in the download dialog; %s is a size: 90.4 MB */
  return g_strdup_printf (_("%s in all"), total);
}

/* the question's package row, as the lookup goes */
static void
on_package_found (DictatePackage *package, Offer *offer)
{
  DictatePackageState state = dictate_package_get_state (package);
  g_autofree char *size = NULL, *total = NULL;

  if (!offer->package_size)
    return;
  if (state == DICTATE_PACKAGE_FOUND && dictate_package_get_size (package))
    size = g_format_size (dictate_package_get_size (package));
  else if (state == DICTATE_PACKAGE_LOOKING_UP)
    size = g_strdup ("…");
  else
    size = g_strdup ("");
  gtk_label_set_text (GTK_LABEL (offer->package_size), size);
  if (offer->total)
    {
      total = total_text (offer);
      gtk_label_set_text (GTK_LABEL (offer->total), total);
    }
}

static void
ask (Offer *offer)
{
  const char *name = language_name (offer->language);
  g_autofree char *title = offer->other
    /* TRANSLATORS: a dialog's title; %s is a voice's name (Chotu-TTS) */
    ? g_strdup_printf (_("Download the voice %s?"), other_name (offer))
    /* TRANSLATORS: a dialog's title; %s is the language's name for itself (Deutsch) */
    : g_strdup_printf (_("Download %s?"), name);
  g_autofree char *message = NULL, *total_line = NULL;
  VibeosDialog *dialog = vibeos_dialog_new (title);
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *sum;

  /* the title names the language, in its own name, which a sentence could not decline: the message refers to it */
  if (offer->other)
    /* TRANSLATORS: under the title "Download the voice Chotu-TTS?" */
    message = g_strdup (_("To speak in this voice, Vibe needs it on the phone:"));
  else if (offer->app)
    /* TRANSLATORS: under the title "Download Deutsch?"; %s is an app's name (Navi) */
    message = g_strdup_printf (_("To speak this language, %s needs this on the phone:"), offer->app);
  else if (offer->talk)
    /* TRANSLATORS: under the title "Download Deutsch?" */
    message = g_strdup (_("To hear and speak this language, Vibe needs these on the phone:"));
  else
    /* TRANSLATORS: under the title "Download Deutsch?" */
    message = g_strdup (_("To hear this language, Dictate needs these on the phone:"));
  /* the recogniser's package: looked up now, for its size */
  if (offer->needs.package)
    {
      /* TRANSLATORS: what is installed, in the download dialog; %s is a speech recogniser (Vosk) */
      g_autofree char *what = g_strdup_printf (_("%s speech recogniser"), offer->needs.library->name);
      /* TRANSLATORS: under it; %s is its Debian package (vibeos-dictate-vosk) */
      g_autofree char *detail = g_strdup_printf (_("the %s package from the VibeOS archive"), offer->needs.package);
      GtkWidget *row = item (what, detail, "…");

      if (!offer->package)
        offer->package = dictate_package_new (offer->needs.package);
      g_set_weak_pointer (&offer->package_size, gtk_grid_get_child_at (GTK_GRID (row), 1, 0));
      g_signal_connect (offer->package, "changed", G_CALLBACK (on_package_found), offer);
      gtk_box_append (GTK_BOX (list), row);
    }
  for (guint i = 0; i < offer->needs.n; i++)
    {
      const DictatePack *pack = offer->needs.packs[i];
      g_autofree char *host = dictate_pack_host (pack), *size = g_format_size (dictate_pack_size (pack));
      /* TRANSLATORS: under what is downloaded: what it is, its licence and where it comes from */
      g_autofree char *detail = g_strdup_printf (_("%s · %s · from %s"), pack->title, pack->licence, host);

      gtk_box_append (GTK_BOX (list), item (pack->kind != DICTATE_PACK_MODEL ? _("Voice") : _("Speech recognition"),
                                            detail, size));
    }
  total_line = total_text (offer);
  sum = gtk_label_new (total_line);
  gtk_label_set_xalign (GTK_LABEL (sum), 1);
  gtk_widget_add_css_class (sum, "dictate-download-total");
  gtk_box_append (GTK_BOX (list), sum);
  g_set_weak_pointer (&offer->total, sum);
  if (offer->package)
    on_package_found (offer->package, offer);
  gtk_widget_add_css_class (list, "dictate-download-list");
  vibeos_dialog_set_message (dialog, message);
  vibeos_dialog_set_content (dialog, list);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Download"), VIBEOS_RESPONSE_OK);
  hold (dialog, offer, (GDestroyNotify) offer_release);
  g_signal_connect (dialog, "response", G_CALLBACK (on_offer_response), offer);
  vibeos_dialog_present (dialog, offer->window);
}

/* the dialogs' stylesheet, the library's own (data/dictate-dialogs.css): loaded once, with the first dialog, over the
 * app's */
static void
load_style (void)
{
  static gboolean loaded;

  if (loaded)
    return;
  loaded = TRUE;
  vibeos_css_load_resource ("/vibeos/Speech/dictate-dialogs.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

static void
ensure (GtkWidget *window, const char *language, DictateTalk *talk, const char *app, gboolean other,
        DictateLanguageReady ready, gpointer data)
{
  load_style ();
  const char *name = language_name (language);
  Offer *offer;

  offer = g_rc_box_new0 (Offer);
  g_set_weak_pointer (&offer->window, window);
  offer->language = g_strdup (language);
  offer->talk = talk ? g_object_ref (talk) : NULL;
  offer->app = g_strdup (app);
  offer->other = other;
  find_needs (language, talk, offer_want (offer), &offer->needs);
  if (other)
    name = other_name (offer);
  offer->ready = ready;
  offer->data = data;

  if (offer->needs.library && !offer->needs.package)
    {
      /* TRANSLATORS: a dialog's title; %s is the language's name for itself (Français) */
      g_autofree char *title = g_strdup_printf (_("%s is not available"), name);
      /* TRANSLATORS: the first %s is the language's name for itself, the second a speech recogniser (Vosk), the
       * third its Debian package (vibeos-dictate-vosk) */
      g_autofree char *message = g_strdup_printf (_("%s is heard by %s, which is not installed on this phone. "
                                                    "Install the %s package, then choose %s again."),
                                                  name, offer->needs.library->name, offer->needs.library->package,
                                                  name);
      message_dialog (offer, title, message, _("OK"));
    }
  else if (offer->needs.nothing)
    {
      /* TRANSLATORS: a dialog's title; %s is the language's name for itself */
      g_autofree char *title = g_strdup_printf (_("%s is not available"), name);
      message_dialog (offer, title, _("There is nothing to download for it."), _("OK"));
    }
  else if (offer->needs.n == 0 && !offer->needs.library)
    ready (language, data);
  else
    ask (offer);
  offer_release (offer);
}

void
dictate_download_ensure (GtkWidget *window, const char *language, DictateTalk *talk, DictateLanguageReady ready,
                         gpointer data)
{
  ensure (window, language, talk, NULL, FALSE, ready, data);
}

/* --- the language list */

typedef struct {
  GtkWidget *window;            /* weak */
  DictateTalk *talk;
  DictateLanguageReady ready;
  gpointer data;
} Choice;

static void
choice_free (gpointer data)
{
  Choice *choice = data;

  g_clear_weak_pointer (&choice->window);
  g_clear_object (&choice->talk);
  g_free (choice);
}

static void
on_language_chosen (VibeosDialog *dialog, int response, Choice *choice)
{
  guint n;
  const DictateLanguage *languages = dictate_languages (&n);

  if (response < 100 || response - 100 >= (int) n || !choice->window)
    return;
  /* what it lacks is downloaded first, if the user wants it; until it is all in, the language stays as it was */
  dictate_download_ensure (choice->window, languages[response - 100].code, choice->talk, choice->ready, choice->data);
}

static void
on_language_row (VibeosPressable *row, VibeosDialog *dialog)
{
  /* a row answers with its index, offset past the standard responses */
  vibeos_dialog_respond (dialog, 100 + GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "dictate-index")));
}

void
dictate_download_choose_language (GtkWidget *window, const char *current, DictateTalk *talk,
                                  DictateLanguageReady ready, gpointer data)
{
  load_style ();
  guint n;
  const DictateLanguage *languages = dictate_languages (&n);
  VibeosDialog *dialog = vibeos_dialog_new (_("Language"));
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  Choice *choice = g_new0 (Choice, 1);

  g_set_weak_pointer (&choice->window, window);
  choice->talk = talk ? g_object_ref (talk) : NULL;
  choice->ready = ready;
  choice->data = data;
  for (guint i = 0; i < n; i++)
    {
      gboolean checked = g_strcmp0 (languages[i].code, current) == 0;
      g_autofree char *note = dictate_download_note (languages[i].code, talk);
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      GtkWidget *mark = gtk_image_new_from_icon_name (checked ? "dictate-radio-on-symbolic"
                                                              : "dictate-radio-off-symbolic");
      GtkWidget *texts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
      GtkWidget *text = gtk_label_new (languages[i].name);
      GtkWidget *row;

      gtk_image_set_pixel_size (GTK_IMAGE (mark), 24);
      gtk_widget_add_css_class (mark, "dictate-radio");
      if (checked)
        gtk_widget_add_css_class (mark, "dictate-radio-checked");
      gtk_box_append (GTK_BOX (box), mark);
      gtk_label_set_xalign (GTK_LABEL (text), 0);
      gtk_box_append (GTK_BOX (texts), text);
      if (note)
        {
          GtkWidget *under = gtk_label_new (note);

          gtk_label_set_xalign (GTK_LABEL (under), 0);
          gtk_label_set_wrap (GTK_LABEL (under), TRUE);
          gtk_widget_add_css_class (under, "dictate-dialog-note");
          gtk_box_append (GTK_BOX (texts), under);
        }
      gtk_widget_set_hexpand (texts, TRUE);
      gtk_widget_set_valign (texts, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (box), texts);
      row = vibeos_pressable_new (box);
      gtk_widget_add_css_class (row, "dictate-dialog-item");
      if (note)
        gtk_widget_add_css_class (row, "dictate-dialog-item-two");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
      g_object_set_data (G_OBJECT (row), "dictate-index", GINT_TO_POINTER (i));
      g_signal_connect (row, "clicked", G_CALLBACK (on_language_row), dialog);
      gtk_box_append (GTK_BOX (list), row);
    }
  gtk_widget_add_css_class (list, "dictate-dialog-list");
  vibeos_dialog_set_content (dialog, list);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  g_object_set_data_full (G_OBJECT (dialog), "dictate-choice", choice, choice_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_language_chosen), choice);
  vibeos_dialog_present (dialog, window);
}

void
dictate_download_ensure_voice (GtkWidget *window, const char *language, const char *app, DictateLanguageReady ready,
                               gpointer data)
{
  ensure (window, language, NULL, app, FALSE, ready, data);
}

char *
dictate_download_other_voice_note (const char *language)
{
  return note (language, NULL, WANT_OTHER_VOICE);
}

void
dictate_download_ensure_other_voice (GtkWidget *window, const char *language, DictateLanguageReady ready,
                                     gpointer data)
{
  ensure (window, language, NULL, NULL, TRUE, ready, data);
}
