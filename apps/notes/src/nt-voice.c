/* Recordings (nt-voice.h). What is said is written down by the phone's own recogniser (libvibeos-speech) while the
 * same microphone is recorded to an Ogg Opus file, as the Phone's call recorder writes one (apps/dialer). */
#include "nt-voice.h"
#include "nt-format.h"
#include "nt-widgets.h"
#include "nt-window.h"

#include "dictate-engine.h"
#include "dictate-gst.h"
#include "dictate-models.h"

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <math.h>
#include <vibeos.h>

#define MAX_SECONDS (10 * 60)

typedef struct {
  NtApp *app;
  NtNote *note;
  GCallback done;
  gpointer data;
  GtkWidget *parent, *sheet, *mic, *status, *heard, *stop;
  DictateEngine *engine;
  GstElement *pipeline;
  char *file, *path;
  GString *text;                /* the sentences finished */
  char *partial;
  gint64 started;
  guint level_id, wait_id, limit_id;
  gboolean stopping, finished, cancelled, transcribing;
} Recorder;

static void finish (Recorder *r);
static void force_finish (gpointer data);

static void
recorder_free (Recorder *r)
{
  g_clear_handle_id (&r->level_id, g_source_remove);
  g_clear_handle_id (&r->wait_id, g_source_remove);
  g_clear_handle_id (&r->limit_id, g_source_remove);
  if (r->engine)
    {
      g_signal_handlers_disconnect_by_data (r->engine, r);
      dictate_engine_stop (r->engine);
      g_object_unref (r->engine);
    }
  if (r->pipeline)
    {
      gst_element_set_state (r->pipeline, GST_STATE_NULL);
      gst_object_unref (r->pipeline);
    }
  nt_note_unref (r->note);
  g_object_unref (r->parent);
  /* the sheet's widgets, kept: the sheet may go first */
  g_object_unref (r->mic);
  g_object_unref (r->status);
  g_object_unref (r->heard);
  g_object_unref (r->stop);
  g_string_free (r->text, TRUE);
  g_free (r->partial);
  g_free (r->file);
  g_free (r->path);
  g_free (r);
}

/* ---- the recording ----------------------------------------------------------------------------------------------- */

static gboolean
on_bus (GstBus *bus, GstMessage *message, gpointer data)
{
  Recorder *r = data;

  switch (GST_MESSAGE_TYPE (message))
    {
    case GST_MESSAGE_EOS:
      gst_element_set_state (r->pipeline, GST_STATE_NULL);
      finish (r);
      return G_SOURCE_REMOVE;
    case GST_MESSAGE_ERROR:
      {
        g_autoptr(GError) error = NULL;

        gst_message_parse_error (message, &error, NULL);
        g_warning ("The recording failed: %s", error->message);
        gst_element_set_state (r->pipeline, GST_STATE_NULL);
        if (!r->stopping)
          nt_window_snackbar (r->parent, _ ("Could not record"), NULL, NULL, NULL);
        r->cancelled = r->cancelled || !r->stopping;
        finish (r);
        return G_SOURCE_REMOVE;
      }
    default:
      return G_SOURCE_CONTINUE;
    }
}

static gboolean
start_recording (Recorder *r)
{
  g_autoptr(GError) error = NULL;
  g_autofree char *dir = nt_store_attachment_dir (r->app->store, r->note);
  g_autofree char *escaped = NULL;
  g_autofree char *line = NULL;
  g_autoptr(GstBus) bus = NULL;

  g_mkdir_with_parents (dir, 0700);
  r->file = nt_store_new_attachment_name (r->app->store, r->note, "audio", "ogg");
  r->path = nt_store_attachment_path (r->app->store, r->note, r->file);
  escaped = g_strescape (r->path, NULL);
  line = g_strdup_printf ("pulsesrc ! audioconvert ! audioresample ! audio/x-raw,channels=1 ! "
                          "opusenc bitrate=24000 audio-type=voice ! oggmux ! filesink location=\"%s\"", escaped);
  r->pipeline = gst_parse_launch (line, &error);
  if (!r->pipeline)
    {
      g_warning ("Could not make the recorder: %s", error->message);
      return FALSE;
    }
  bus = gst_element_get_bus (r->pipeline);
  gst_bus_add_watch (bus, on_bus, r);
  if (gst_element_set_state (r->pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    {
      gst_object_unref (g_steal_pointer (&r->pipeline));
      return FALSE;
    }
  r->started = g_get_monotonic_time ();
  return TRUE;
}

/* the end: the file closed (EOS), the text heard; once */
static void
finish (Recorder *r)
{
  double seconds = (g_get_monotonic_time () - r->started) / (double) G_USEC_PER_SEC;
  GStatBuf st;
  g_autofree char *said = NULL;

  if (r->finished)
    return;
  /* the last words are still being recognised */
  if (r->engine && dictate_engine_get_state (r->engine) != DICTATE_IDLE && !r->cancelled)
    {
      if (!r->transcribing)
        r->wait_id = g_timeout_add_seconds_once (8, force_finish, r);
      r->transcribing = TRUE;
      return;
    }
  g_clear_handle_id (&r->wait_id, g_source_remove);
  r->finished = TRUE;
  g_string_append (r->text, r->partial ? r->partial : "");
  said = g_strstrip (g_strdup (r->text->str));
  if (r->cancelled || !r->path || g_stat (r->path, &st) != 0 || st.st_size < 200)
    {
      if (r->path)
        g_unlink (r->path);
    }
  else if (nt_store_lookup (r->app->store, r->note->id) == r->note)
    {
      NtAttachment *a = nt_attachment_new (NT_ATTACHMENT_AUDIO, r->file);

      a->duration = seconds;
      a->created = g_get_real_time ();
      g_ptr_array_add (r->note->attachments, a);
      if (*said)
        {
          if (r->note->is_list)
            {
              NtItem *item = nt_note_insert_item (r->note, r->note->items->len, said);

              (void) item;
            }
          else
            {
              char *text = *r->note->text ? g_strconcat (r->note->text, "\n", said, NULL) : g_strdup (said);

              g_free (r->note->text);
              r->note->text = text;
            }
        }
      nt_store_touch (r->app->store, r->note);
    }
  if (r->done && !r->cancelled)
    ((void (*) (gpointer)) r->done) (r->data);
  if (r->sheet)
    {
      GtkWidget *sheet = g_steal_pointer (&r->sheet);

      g_object_set_data (G_OBJECT (sheet), "nt-recorder", NULL);
      vibeos_sheet_close (VIBEOS_SHEET (sheet));
    }
  /* every way ends here: the recorder goes once its callbacks have returned */
  g_idle_add_once ((GSourceOnceFunc) recorder_free, r);
}

/* the recogniser never said it was done: what it heard is kept */
static void
force_finish (gpointer data)
{
  Recorder *r = data;

  r->wait_id = 0;
  if (r->engine)
    {
      g_signal_handlers_disconnect_by_data (r->engine, r);
      g_clear_object (&r->engine);
    }
  finish (r);
}

static void
stop (Recorder *r)
{
  if (r->stopping)
    return;
  r->stopping = TRUE;
  gtk_label_set_text (GTK_LABEL (r->status), _ ("Saving…"));
  gtk_widget_set_sensitive (r->stop, FALSE);
  if (r->engine && dictate_engine_get_state (r->engine) != DICTATE_IDLE)
    dictate_engine_stop (r->engine);
  if (r->pipeline)
    gst_element_send_event (r->pipeline, gst_event_new_eos ());
  else
    finish (r);
}

static void
on_limit (gpointer data)
{
  Recorder *r = data;

  r->limit_id = 0;
  stop (r);
}

/* ---- what is said ----------------------------------------------------------------------------------------------- */

static void
show_heard (Recorder *r)
{
  g_autofree char *all = g_strconcat (r->text->str, r->partial ? r->partial : "", NULL);

  gtk_label_set_text (GTK_LABEL (r->heard), all);
  gtk_widget_set_visible (r->heard, *all != '\0');
}

static void
on_text (DictateEngine *engine, GStrv finished, const char *partial, Recorder *r)
{
  for (guint i = 0; finished && finished[i]; i++)
    {
      if (r->text->len && !g_ascii_isspace (r->text->str[r->text->len - 1]))
        g_string_append_c (r->text, ' ');
      g_string_append (r->text, finished[i]);
    }
  g_free (r->partial);
  r->partial = g_strdup (partial && *partial ? partial : "");
  if (*r->partial && r->text->len)
    {
      char *spaced = g_strconcat (" ", r->partial, NULL);

      g_free (r->partial);
      r->partial = spaced;
    }
  show_heard (r);
}

static void
on_state (DictateEngine *engine, Recorder *r)
{
  DictateState state = dictate_engine_get_state (engine);

  if (state == DICTATE_LISTENING)
    gtk_label_set_text (GTK_LABEL (r->status), _ ("Speak now"));
  else if (state == DICTATE_IDLE)
    {
      /* the speaker finished (turns end by themselves), or Done was tapped */
      if (r->transcribing)
        finish (r);
      else
        stop (r);
    }
}

static void
on_error (DictateEngine *engine, const char *message, Recorder *r)
{
  /* the recording goes on without the words */
  g_warning ("Speech recognition stopped: %s", message);
  gtk_label_set_text (GTK_LABEL (r->status), _ ("Recording…"));
}

static gboolean
on_level (gpointer data)
{
  Recorder *r = data;
  double level = r->engine ? dictate_engine_get_level (r->engine) : 0.3;

  gtk_widget_set_opacity (r->mic, 0.55 + 0.45 * CLAMP (level, 0, 1));
  return G_SOURCE_CONTINUE;
}

/* ---- the sheet --------------------------------------------------------------------------------------------------- */

static void
on_done_clicked (GtkWidget *button, Recorder *r)
{
  stop (r);
}

static void
on_sheet_closed (GtkWidget *sheet, gpointer unused)
{
  Recorder *r = g_object_get_data (G_OBJECT (sheet), "nt-recorder");

  if (!r)
    return;
  g_object_set_data (G_OBJECT (sheet), "nt-recorder", NULL);
  r->sheet = NULL;
  if (!r->stopping)
    {
      /* closed before Done: nothing kept */
      r->cancelled = TRUE;
      stop (r);
    }
}

static void
begin (Recorder *r)
{
  g_autofree char *language = dictate_language_default ();
  g_autofree char *why = NULL;

  r->engine = dictate_engine_new ();
  dictate_engine_set_language (r->engine, language);
  if (dictate_engine_available (r->engine, &why))
    {
      dictate_engine_set_turns (r->engine, TRUE);
      g_signal_connect (r->engine, "text", G_CALLBACK (on_text), r);
      g_signal_connect (r->engine, "state-changed", G_CALLBACK (on_state), r);
      g_signal_connect (r->engine, "error", G_CALLBACK (on_error), r);
    }
  else
    {
      g_debug ("No speech recognition: %s", why ? why : "");
      g_clear_object (&r->engine);
    }
  if (!start_recording (r))
    {
      nt_window_snackbar (r->parent, _ ("Could not record"), NULL, NULL, NULL);
      r->cancelled = TRUE;
      r->stopping = TRUE;
      finish (r);
      return;
    }
  if (r->engine)
    dictate_engine_start (r->engine);
  else
    gtk_label_set_text (GTK_LABEL (r->status), _ ("Recording… what is said is not written down: no speech "
                                                 "recognition for this language"));
  r->level_id = g_timeout_add (80, on_level, r);
  r->limit_id = g_timeout_add_seconds_once (MAX_SECONDS, on_limit, r);
}

static gboolean
wait_for_gst (gpointer data)
{
  Recorder *r = data;
  static int tries;

  if (dictate_gst_ready ())
    {
      r->wait_id = 0;
      tries = 0;
      begin (r);
      return G_SOURCE_REMOVE;
    }
  if (++tries > 100)
    {
      r->wait_id = 0;
      tries = 0;
      nt_window_snackbar (r->parent, _ ("Could not record"), NULL, NULL, NULL);
      r->cancelled = TRUE;
      r->stopping = TRUE;
      finish (r);
      return G_SOURCE_REMOVE;
    }
  return G_SOURCE_CONTINUE;
}

void
nt_voice_record (GtkWidget *parent, NtApp *app, NtNote *note, GCallback done, gpointer data)
{
  Recorder *r = g_new0 (Recorder, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
  GtkWidget *mic_box;

  r->app = app;
  r->note = nt_note_ref (note);
  r->done = done;
  r->data = data;
  r->parent = g_object_ref (parent);
  r->text = g_string_new (NULL);
  r->sheet = vibeos_sheet_new (NULL);
  gtk_widget_add_css_class (box, "nt-recorder");
  r->mic = gtk_image_new_from_icon_name ("nt-fa-microphone-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (r->mic), 40);
  mic_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (mic_box, "nt-recorder-mic");
  gtk_widget_set_halign (mic_box, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (mic_box), r->mic);
  gtk_box_append (GTK_BOX (box), mic_box);
  r->status = nt_label_new (_ ("Getting the microphone ready…"), "nt-recorder-status", TRUE);
  gtk_label_set_xalign (GTK_LABEL (r->status), 0.5);
  gtk_label_set_justify (GTK_LABEL (r->status), GTK_JUSTIFY_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (r->status), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Recording"), -1);
  gtk_box_append (GTK_BOX (box), r->status);
  r->heard = nt_label_new ("", "nt-recorder-heard", TRUE);
  gtk_label_set_xalign (GTK_LABEL (r->heard), 0.5);
  gtk_label_set_justify (GTK_LABEL (r->heard), GTK_JUSTIFY_CENTER);
  gtk_widget_set_visible (r->heard, FALSE);
  gtk_box_append (GTK_BOX (box), r->heard);
  r->stop = vibeos_text_button_new (_ ("Done"));
  gtk_widget_set_halign (r->stop, GTK_ALIGN_CENTER);
  g_signal_connect (r->stop, "clicked", G_CALLBACK (on_done_clicked), r);
  gtk_box_append (GTK_BOX (box), r->stop);
  g_object_ref (r->mic);
  g_object_ref (r->status);
  g_object_ref (r->heard);
  g_object_ref (r->stop);
  vibeos_sheet_set_content (VIBEOS_SHEET (r->sheet), box);
  g_signal_connect_object (r->sheet, "closed", G_CALLBACK (on_sheet_closed), NULL, 0);
  g_object_set_data (G_OBJECT (r->sheet), "nt-recorder", r);
  vibeos_sheet_present (VIBEOS_SHEET (r->sheet), parent);
  if (dictate_gst_ready ())
    begin (r);
  else
    r->wait_id = g_timeout_add (100, wait_for_gst, r);
}

/* ---- a recording's row ------------------------------------------------------------------------------------------- */

typedef struct {
  char *path;
  double duration;
  GstElement *player;
  GtkWidget *row, *play, *bar, *time;
  guint tick_id;
  GCallback remove;
  gpointer data;
} Player;

static Player *playing;

static void player_stop (Player *p);

static void
draw_bar (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  Player *p = data;
  gint64 pos = 0;
  double fraction = 0, y = height / 2.0;
  GdkRGBA track = vibeos_color_alpha (VIBEOS_ON_SURFACE, 0.2f), fill = vibeos_color (VIBEOS_ON_SURFACE);

  if (p->player && gst_element_query_position (p->player, GST_FORMAT_TIME, &pos) && p->duration > 0)
    fraction = CLAMP (pos / (double) GST_SECOND / p->duration, 0, 1);
  gdk_cairo_set_source_rgba (cr, &track);
  cairo_rectangle (cr, 0, y - 1.5, width, 3);
  cairo_fill (cr);
  gdk_cairo_set_source_rgba (cr, &fill);
  cairo_rectangle (cr, 0, y - 1.5, width * fraction, 3);
  cairo_fill (cr);
  cairo_arc (cr, width * fraction, y, 6, 0, 2 * G_PI);
  cairo_fill (cr);
}

static void
show_time (Player *p)
{
  gint64 pos = 0;
  g_autofree char *at = NULL, *all = nt_format_duration (p->duration);
  g_autofree char *text = NULL;

  if (p->player)
    gst_element_query_position (p->player, GST_FORMAT_TIME, &pos);
  at = nt_format_duration (pos / (double) GST_SECOND);
  text = p->player ? g_strdup_printf ("%s / %s", at, all) : g_strdup (all);
  gtk_label_set_text (GTK_LABEL (p->time), text);
  gtk_widget_queue_draw (p->bar);
}

static gboolean
on_tick (gpointer data)
{
  show_time (data);
  return G_SOURCE_CONTINUE;
}

static gboolean
on_player_bus (GstBus *bus, GstMessage *message, gpointer data)
{
  Player *p = data;

  if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_EOS || GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR)
    {
      player_stop (p);
      return G_SOURCE_REMOVE;
    }
  return G_SOURCE_CONTINUE;
}

static void
player_stop (Player *p)
{
  g_clear_handle_id (&p->tick_id, g_source_remove);
  if (p->player)
    {
      gst_element_set_state (p->player, GST_STATE_NULL);
      g_clear_pointer (&p->player, gst_object_unref);
    }
  if (playing == p)
    playing = NULL;
  vibeos_fab_set_icon (VIBEOS_PRESSABLE (p->play), "nt-fa-play-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (p->play), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Play"), -1);
  show_time (p);
}

static void
on_play (GtkWidget *button, Player *p)
{
  GstState state = GST_STATE_NULL;

  if (p->player)
    {
      gst_element_get_state (p->player, &state, NULL, 0);
      gst_element_set_state (p->player, state == GST_STATE_PLAYING ? GST_STATE_PAUSED : GST_STATE_PLAYING);
      vibeos_fab_set_icon (VIBEOS_PRESSABLE (p->play), state == GST_STATE_PLAYING ? "nt-fa-play-symbolic"
                                                                                  : "nt-fa-pause-symbolic");
      gtk_accessible_update_property (GTK_ACCESSIBLE (p->play), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      state == GST_STATE_PLAYING ? _ ("Play") : _ ("Pause"), -1);
      return;
    }
  if (!dictate_gst_ready ())
    return;
  if (playing)
    player_stop (playing);
  {
    g_autofree char *uri = g_filename_to_uri (p->path, NULL, NULL);
    g_autoptr(GstBus) bus = NULL;

    p->player = gst_element_factory_make ("playbin", NULL);
    if (!p->player || !uri)
      {
        g_clear_pointer (&p->player, gst_object_unref);
        return;
      }
    gst_object_ref_sink (p->player);
    /* audio, with its own volume: no video sink is looked for */
    g_object_set (p->player, "uri", uri, "flags", 0x2 | 0x10, NULL);
    bus = gst_element_get_bus (p->player);
    gst_bus_add_watch (bus, on_player_bus, p);
    gst_element_set_state (p->player, GST_STATE_PLAYING);
  }
  playing = p;
  vibeos_fab_set_icon (VIBEOS_PRESSABLE (p->play), "nt-fa-pause-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (p->play), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Pause"), -1);
  p->tick_id = g_timeout_add (200, on_tick, p);
}

static void
on_remove (GtkWidget *button, Player *p)
{
  player_stop (p);
  ((void (*) (GtkWidget *, gpointer)) p->remove) (p->row, p->data);
}

static void
player_free (Player *p)
{
  player_stop (p);
  g_free (p->path);
  g_free (p);
}

GtkWidget *
nt_audio_row (const char *path, double duration, GCallback remove, gpointer data)
{
  Player *p = g_new0 (Player, 1);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);

  p->path = g_strdup (path);
  p->duration = duration;
  p->remove = remove;
  p->data = data;
  p->row = row;
  gtk_widget_add_css_class (row, "nt-audio");
  p->play = nt_icon_button ("nt-fa-play-symbolic", _ ("Play"));
  g_signal_connect (p->play, "clicked", G_CALLBACK (on_play), p);
  gtk_box_append (GTK_BOX (row), p->play);
  p->bar = gtk_drawing_area_new ();
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (p->bar), draw_bar, p, NULL);
  gtk_widget_set_hexpand (p->bar, TRUE);
  gtk_widget_set_size_request (p->bar, 60, 24);
  gtk_widget_set_valign (p->bar, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (row), p->bar);
  p->time = nt_label_new ("", "nt-audio-time", FALSE);
  gtk_box_append (GTK_BOX (row), p->time);
  if (remove)
    {
      GtkWidget *button = nt_icon_button ("nt-fa-trash-can-symbolic", _ ("Delete recording"));

      g_signal_connect (button, "clicked", G_CALLBACK (on_remove), p);
      gtk_box_append (GTK_BOX (row), button);
    }
  g_object_set_data_full (G_OBJECT (row), "nt-player", p, (GDestroyNotify) player_free);
  show_time (p);
  return row;
}
