/* vg-frames: the speed test (vg-frames.h).
 *
 * The frames: the frame clock's timings, as they were shown on screen (their presentation times, or the times the
 * frames were made when the compositor does not tell). The main thread: a thread of the test's asks the main loop
 * every 4 ms to run a source of high priority, and notes how long it waited: the longest wait is the longest the main
 * thread was busy with one thing. The work of each frame on the main thread: its update (the scrolling), its layout
 * and its drawing (the widgets' render nodes made, and the renderer's work on the CPU), the bubbles bound in it and
 * the pictures it drew for the first time (each an upload to the GPU). The GPU's own work: the time the kernel counts
 * for the process's clients of the GPU's driver, over the run (GTK does not tell a frame's: the Vulkan renderer's
 * profile goes only to the inspector, and the GL one keeps none); and, on asking, the frame drawn again (bench). */
#include "vg-frames.h"

#include "vg-app.h"
#include "vg-bubble.h"
#include "vg-draw.h"
#include "vg-media.h"
#include "vg-warm.h"

#include <spongy-gtk.h>
#include <string.h>

/* a frame's own record, for the late ones' list */
typedef struct {
  gint64 counter;                       /* the frame clock's */
  double at;                            /* s from the start */
  double update, layout, paint, gpu;    /* ms; gpu: the GPU's time counted since the frame before (mostly that one's) */
  guint  binds, pictures;
} Frame;

typedef struct {
  gint64 counter;
  double gap;                           /* ms from the frame shown before */
} Late;

typedef struct {
  GtkWidget   *scroller;
  char        *label;
  double       speed, seconds;
  VgFramesDone done;
  gpointer     data;
  guint        tick_id;
  gint64       start, last;
  gint64       timings_done, last_shown;
  gboolean     last_presented;
  guint        mixed;         /* frames after one of the other kind: not measured */
  double       refresh_ms;
  GArray      *gaps;          /* double ms */
  /* the main thread's waits */
  GThread     *thread;
  gint         stop;
  GMutex       lock;
  GCond        cond;
  gboolean     ran;
  GSource     *ping;          /* the ping waiting for the main thread */
  double       stall_max, stall_at;
  double       stall_sum;
  guint        stalls_over_16, pings;
  guint64      events_before;
  guint        decodes_before;
  /* the frame clock's phases: the longest layout and the longest drawing, ms, and when they were (s from the start) */
  GdkFrameClock *clock;
  gulong       phase_ids[4];
  gint64       update_began, layout_began, paint_began;
  double       layout_max, paint_max, layout_at, paint_at;
  /* each frame's: GArrays of double ms (update, layout, drawing, all of it) and of guint (binds, new pictures) */
  GArray      *f_update, *f_layout, *f_paint, *f_total;
  guint        binds, rebinds, pictures, binds_max, pictures_max, bind_frames;
  gsize        picture_bytes, picture_bytes_max, frame_picture_bytes;
  guint        frame_binds, frame_pictures;
  double       costs[VG_FRAMES_N_COSTS], frame_costs[VG_FRAMES_N_COSTS];
  GArray      *engines;       /* the GPU's count at the start (Engine) */
  gint64       engines_at;
  GPtrArray   *drm_files;     /* where it is read (drm_files) */
  gint64       gpu_last;      /* all of it at the frame before, ns */
  double       gpu_read_ms;   /* reading it each frame took, in all */
  GArray      *f_gpu;         /* each frame's, ms (double) */
  GArray      *frames, *late; /* Frame, Late */
} Run;

/* ---- the GPU's busy time ---- */

typedef struct {
  char   name[32];
  gint64 ns;
} Engine;

/* the fdinfo files of this process's clients of a GPU's driver that count the GPU's time (drm-engine-NAME lines, which
 * i915, msm and panfrost keep; panfrost while its "profiling" is on): one for each client, however many files it has
 * open */
static GPtrArray *
drm_files (void)
{
  GPtrArray *files = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GHashTable) clients = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  GDir *dir = g_dir_open ("/proc/self/fdinfo", 0, NULL);
  const char *file;

  while (dir && (file = g_dir_read_name (dir)))
    {
      g_autofree char *path = g_build_filename ("/proc/self/fdinfo", file, NULL), *text = NULL;
      g_auto (GStrv) lines = NULL;
      g_autofree char *client = NULL;

      if (!g_file_get_contents (path, &text, NULL, NULL) || !strstr (text, "drm-engine-"))
        continue;
      lines = g_strsplit (text, "\n", -1);
      for (char **l = lines; *l; l++)
        if (g_str_has_prefix (*l, "drm-client-id:") || g_str_has_prefix (*l, "drm-pdev:"))
          {
            char *joined = g_strconcat (client ? client : "", g_strstrip (strchr (*l, ':') + 1), "/", NULL);

            g_free (client);
            client = joined;
          }
      if (!client || g_hash_table_add (clients, g_steal_pointer (&client)))
        g_ptr_array_add (files, g_steal_pointer (&path));
    }
  if (dir)
    g_dir_close (dir);
  return files;
}

/* the GPU time counted in `files` (drm_files), by engine, ns; empty when no driver tells */
static GArray *
gpu_engines (GPtrArray *files)
{
  GArray *engines = g_array_new (FALSE, TRUE, sizeof (Engine));
  g_autoptr (GPtrArray) own = files ? NULL : drm_files ();

  files = files ? files : own;
  for (guint f = 0; f < files->len; f++)
    {
      g_autofree char *text = NULL;
      g_auto (GStrv) lines = NULL;

      /* a file gone (its client closed) or another's now: what it counts is left out */
      if (!g_file_get_contents (files->pdata[f], &text, NULL, NULL) || !strstr (text, "drm-engine-"))
        continue;
      lines = g_strsplit (text, "\n", -1);
      for (char **l = lines; *l; l++)
        {
          char *colon = strchr (*l, ':');
          Engine e = { { 0 }, 0 };
          guint i;

          if (!g_str_has_prefix (*l, "drm-engine-") || !colon || !g_str_has_suffix (*l, " ns"))
            continue;
          *colon = '\0';
          g_strlcpy (e.name, *l + strlen ("drm-engine-"), sizeof e.name);
          e.ns = g_ascii_strtoll (colon + 1, NULL, 10);
          for (i = 0; i < engines->len && strcmp (g_array_index (engines, Engine, i).name, e.name); i++)
            ;
          if (i < engines->len)
            g_array_index (engines, Engine, i).ns += e.ns;
          else
            g_array_append_val (engines, e);
        }
    }
  return engines;
}

/* all engines' time in `files`, ns */
static gint64
gpu_busy (GPtrArray *files)
{
  g_autoptr (GArray) engines = gpu_engines (files);
  gint64 sum = 0;

  for (guint i = 0; i < engines->len; i++)
    sum += g_array_index (engines, Engine, i).ns;
  return sum;
}

/* the time an engine had between two counts, ns */
static gint64
engine_delta (GArray *before, GArray *after, guint i)
{
  Engine *a = &g_array_index (after, Engine, i);

  for (guint k = 0; before && k < before->len; k++)
    if (!strcmp (g_array_index (before, Engine, k).name, a->name))
      return a->ns - g_array_index (before, Engine, k).ns;
  return a->ns;
}

static gint64
engines_delta (GArray *before, GArray *after)
{
  gint64 sum = 0;

  for (guint i = 0; i < after->len; i++)
    sum += engine_delta (before, after, i);
  return sum;
}

/* ---- the frame clock's phases ---- */

/* emission hooks, which run before every handler (GTK's own, which do the work, among them): the start of the layout,
 * of the drawing, and of what comes after it */
static Run *phase_run;
static const char *const phase_names[] = { "update", "layout", "paint", "after-paint" };

static void
add_ms (GArray *a, gint64 from, gint64 to)
{
  double ms = from ? (to - from) / 1000.0 : 0;

  g_array_append_val (a, ms);
}

static gboolean
phase_hook (GSignalInvocationHint *hint, guint n_values, const GValue *values, gpointer data)
{
  Run *r = phase_run;
  int phase = GPOINTER_TO_INT (data);
  gint64 now = g_get_monotonic_time ();

  if (!r || g_value_get_object (&values[0]) != (GObject *) r->clock || !r->start)
    return TRUE;
  if (phase == 0)
    {
      r->update_began = now;
      r->layout_began = 0;
      r->paint_began = 0;
    }
  else if (phase == 1)
    r->layout_began = now;
  else if (phase == 2)
    {
      if (r->layout_began && (now - r->layout_began) / 1000.0 > r->layout_max)
        {
          r->layout_max = (now - r->layout_began) / 1000.0;
          r->layout_at = (now - r->start) / 1e6;
        }
      r->paint_began = now;
    }
  else
    {
      if (r->paint_began && (now - r->paint_began) / 1000.0 > r->paint_max)
        {
          r->paint_max = (now - r->paint_began) / 1000.0;
          r->paint_at = (now - r->start) / 1e6;
        }
      /* the frame's parts (a phase it did not run is 0) */
      add_ms (r->f_update, r->update_began, r->layout_began ? r->layout_began : r->paint_began ? r->paint_began : now);
      add_ms (r->f_layout, r->layout_began, r->paint_began ? r->paint_began : now);
      add_ms (r->f_paint, r->paint_began, now);
      add_ms (r->f_total, r->update_began ? r->update_began : r->layout_began ? r->layout_began : r->paint_began, now);
      {
        Frame f = { gdk_frame_clock_get_frame_counter (r->clock), (now - r->start) / 1e6,
                    g_array_index (r->f_update, double, r->f_update->len - 1),
                    g_array_index (r->f_layout, double, r->f_layout->len - 1),
                    g_array_index (r->f_paint, double, r->f_paint->len - 1), 0, r->frame_binds, r->frame_pictures };

        if (r->drm_files->len)
          {
            gint64 busy = gpu_busy (r->drm_files);

            f.gpu = MAX (busy - r->gpu_last, 0) / 1e6;
            r->gpu_last = busy;
            g_array_append_val (r->f_gpu, f.gpu);
            r->gpu_read_ms += (g_get_monotonic_time () - now) / 1000.0;
          }
        g_array_append_val (r->frames, f);
      }
      for (int i = 0; i < VG_FRAMES_N_COSTS; i++)
        {
          r->costs[i] += r->frame_costs[i];
          r->frame_costs[i] = 0;
        }
      r->binds += r->frame_binds;
      r->binds_max = MAX (r->binds_max, r->frame_binds);
      if (r->frame_binds > 4)
        r->bind_frames++;
      r->pictures += r->frame_pictures;
      r->pictures_max = MAX (r->pictures_max, r->frame_pictures);
      r->picture_bytes += r->frame_picture_bytes;
      r->picture_bytes_max = MAX (r->picture_bytes_max, r->frame_picture_bytes);
      r->frame_binds = r->frame_pictures = 0;
      r->frame_picture_bytes = 0;
      r->update_began = r->layout_began = r->paint_began = 0;
    }
  return TRUE;
}

void
vg_frames_note_bind (gpointer message)
{
  static GQuark bound;

  if (!bound)
    bound = g_quark_from_static_string ("vg-frames-bound");
  if (!phase_run)
    return;
  phase_run->frame_binds++;
  /* bound before in this test: a row's widget made again for a message it had shown */
  if (g_object_get_qdata (message, bound) == phase_run)
    phase_run->rebinds++;
  g_object_set_qdata (message, bound, phase_run);
}

void
vg_frames_cost (VgFramesCost cost, gint64 since)
{
  if (phase_run && phase_run->start)
    phase_run->frame_costs[cost] += (g_get_monotonic_time () - since) / 1000.0;
}

void
vg_frames_note_picture (GdkTexture *texture)
{
  static GQuark drawn;

  if (!drawn)
    drawn = g_quark_from_static_string ("vg-frames-drawn");
  /* marked always, so one drawn before a test is not counted in it */
  if (!texture || g_object_get_qdata (G_OBJECT (texture), drawn))
    return;
  g_object_set_qdata (G_OBJECT (texture), drawn, GINT_TO_POINTER (1));
  if (!phase_run)
    return;
  phase_run->frame_pictures++;
  phase_run->frame_picture_bytes += (gsize) gdk_texture_get_width (texture) * gdk_texture_get_height (texture) * 4;
}

/* ---- the main thread's waits ---- */

static gboolean
pong (gpointer data)
{
  Run *r = data;

  g_mutex_lock (&r->lock);
  r->ran = TRUE;
  g_clear_pointer (&r->ping, g_source_unref);
  g_cond_signal (&r->cond);
  g_mutex_unlock (&r->lock);
  return G_SOURCE_REMOVE;
}

static gpointer
ping_thread (gpointer data)
{
  Run *r = data;

  while (!g_atomic_int_get (&r->stop))
    {
      gint64 sent = g_get_monotonic_time ();
      double waited;

      g_mutex_lock (&r->lock);
      r->ran = FALSE;
      r->ping = g_idle_source_new ();
      g_source_set_priority (r->ping, G_PRIORITY_HIGH);
      g_source_set_callback (r->ping, pong, r, NULL);
      g_source_attach (r->ping, NULL);
      /* the main thread, when it stops the test, says so here too: it waits for this thread then, and runs no ping */
      while (!r->ran && !g_atomic_int_get (&r->stop))
        g_cond_wait (&r->cond, &r->lock);
      g_mutex_unlock (&r->lock);
      if (g_atomic_int_get (&r->stop))
        break;
      waited = (g_get_monotonic_time () - sent) / 1000.0;
      r->pings++;
      r->stall_sum += waited;
      if (waited > r->stall_max)
        {
          r->stall_max = waited;
          r->stall_at = r->start ? (sent - r->start) / 1e6 : 0;
        }
      if (waited > 16)
        r->stalls_over_16++;
      g_usleep (4000);
    }
  return NULL;
}

/* ---- the frames ---- */

static void
count_shown (Run *r, GdkFrameClock *clock)
{
  gint64 now = gdk_frame_clock_get_frame_counter (clock);

  for (gint64 i = MAX (r->timings_done + 1, gdk_frame_clock_get_history_start (clock)); i < now; i++)
    {
      GdkFrameTimings *t = gdk_frame_clock_get_timings (clock, i);
      gint64 shown, refresh;
      gboolean presented;

      if (!t || !gdk_frame_timings_get_complete (t))
        break;
      r->timings_done = i;
      /* a frame shown has its presentation time, in the compositor's clock (which can be another than the frame
       * times': weston's headless one is CLOCK_MONOTONIC_RAW); one without, its frame time: a gap is measured
       * between two of the same kind only */
      shown = gdk_frame_timings_get_presentation_time (t);
      presented = shown != 0;
      if (!shown)
        shown = gdk_frame_timings_get_frame_time (t);
      refresh = gdk_frame_timings_get_refresh_interval (t);
      if (refresh)
        r->refresh_ms = refresh / 1000.0;
      if (r->last_shown && presented == r->last_presented)
        {
          double gap = (shown - r->last_shown) / 1000.0;

          g_array_append_val (r->gaps, gap);
          if (gap > 1.5 * (r->refresh_ms > 0 ? r->refresh_ms : 1000.0 / 60))
            g_array_append_val (r->late, ((Late) { i, gap }));
        }
      else if (r->last_shown)
        r->mixed++;
      r->last_shown = shown;
      r->last_presented = presented;
    }
}

static int
compare_double (gconstpointer a, gconstpointer b)
{
  double x = *(const double *) a, y = *(const double *) b;

  return x < y ? -1 : x > y;
}

/* "p50 p95 p99 max" of `a` (sorted here) */
static char *
spread (GArray *a)
{
  if (!a->len)
    return g_strdup ("-");
  g_array_sort (a, compare_double);
  return g_strdup_printf ("%.2f %.2f %.2f %.2f", g_array_index (a, double, a->len / 2),
                          g_array_index (a, double, a->len * 95 / 100), g_array_index (a, double, a->len * 99 / 100),
                          g_array_index (a, double, a->len - 1));
}

/* the renderer drawing the window, as GSK names its type (GskGLRenderer, GskVulkanRenderer, GskCairoRenderer, ...) */
static const char *
renderer_name (GtkWidget *widget)
{
  GtkNative *native = gtk_widget_get_native (widget);
  GskRenderer *renderer = native ? gtk_native_get_renderer (native) : NULL;

  return renderer ? G_OBJECT_TYPE_NAME (renderer) : "none";
}

static Frame *
frame_of (Run *r, gint64 counter)
{
  for (guint i = 0; i < r->frames->len; i++)
    if (g_array_index (r->frames, Frame, i).counter == counter)
      return &g_array_index (r->frames, Frame, i);
  return NULL;
}

/* the first late frames: when, the gap, the frame's own work, the GPU's time counted at it and at the next two (the
 * GPU's work for a frame is counted when it is done: mostly at the frame after), what it bound and drew new */
static void
report_late (Run *r)
{
  GString *line;

  if (!r->late->len)
    return;
  line = g_string_new (NULL);
  for (guint i = 0; i < MIN (r->late->len, 16); i++)
    {
      Late *l = &g_array_index (r->late, Late, i);
      Frame *f = frame_of (r, l->counter), *n1 = frame_of (r, l->counter + 1), *n2 = frame_of (r, l->counter + 2);

      if (!f)
        {
          g_string_append_printf (line, "%s? (gap %.1f, not drawn in the run)", i ? "; " : "", l->gap);
          continue;
        }
      g_string_append_printf (line, "%s%.2f s: gap %.1f, work %.1f+%.1f+%.1f, GPU %.1f/%.1f/%.1f", i ? "; " : "", f->at,
                              l->gap, f->update, f->layout, f->paint, f->gpu, n1 ? n1->gpu : 0, n2 ? n2->gpu : 0);
      if (f->binds || f->pictures)
        g_string_append_printf (line, ", %u bound, %u pictures new", f->binds, f->pictures);
    }
  g_print ("vibegram-frames: %s late frames (%u; the first ones: when, the gap, the frame's update+layout+drawing, the "
           "GPU's time counted at it and the next two, ms): %s\n", r->label, r->late->len, line->str);
  g_string_free (line, TRUE);
}

static void
report (Run *r)
{
  GArray *g = r->gaps;
  double sum = 0, refresh = r->refresh_ms > 0 ? r->refresh_ms : 1000.0 / 60;
  guint late = 0, dropped = 0;
  double longest_batch = 0;
  guint64 events = 0;
  guint textures = 0, decodes = 0;
  gsize bytes = 0;
  double decode_ms = 0;

  for (guint i = 0; i < g->len; i++)
    {
      double gap = g_array_index (g, double, i);

      sum += gap;
      if (gap > 1.5 * refresh)
        {
          late++;
          dropped += (guint) lround (gap / refresh) - 1;
        }
    }
  g_array_sort (g, compare_double);
  if (vg_app ()->td)
    vg_td_get_stats (vg_app ()->td, &longest_batch, &events);
  vg_media_get_stats (vg_app ()->media, &textures, &bytes, &decodes, &decode_ms);
  g_print ("vibegram-frames: %s: %u frames in %.1f s (%u not measured), refresh %.2f ms; gap mean %.2f p50 %.2f p95 %.2f p99 %.2f "
           "max %.2f ms; late %u (%.2f%%), %u refreshes missed; main thread wait mean %.2f max %.2f ms (at %.1f s), %u over 16 "
           "ms; TDLib events %" G_GUINT64_FORMAT " (longest batch %.2f ms); pictures decoded %u (longest %.1f ms, "
           "on workers), %u cached in %.1f MB; longest layout %.2f ms (at %.1f s), longest drawing %.2f ms (at %.1f s)\n",
           r->label, g->len, r->seconds, r->mixed, refresh, g->len ? sum / g->len : 0,
           g->len ? g_array_index (g, double, g->len / 2) : 0, g->len ? g_array_index (g, double, g->len * 95 / 100) : 0,
           g->len ? g_array_index (g, double, g->len * 99 / 100) : 0, g->len ? g_array_index (g, double, g->len - 1) : 0,
           late, g->len ? 100.0 * late / g->len : 0, dropped, r->pings ? r->stall_sum / r->pings : 0, r->stall_max, r->stall_at,
           r->stalls_over_16, events - r->events_before, longest_batch, decodes - r->decodes_before,
           decode_ms, textures, bytes / 1048576.0, r->layout_max, r->layout_at, r->paint_max, r->paint_at);
  {
    GtkNative *native = gtk_widget_get_native (r->scroller);
    double budget = refresh * 0.9;
    guint over = 0;
    g_autofree char *update = NULL, *layout = NULL, *paint = NULL, *total = NULL;

    for (guint i = 0; i < r->f_total->len; i++)
      if (g_array_index (r->f_total, double, i) > budget)
        over++;
    update = spread (r->f_update);
    layout = spread (r->f_layout);
    paint = spread (r->f_paint);
    total = spread (r->f_total);
    g_print ("vibegram-frames: %s work: renderer %s, scale %.2f, %dx%d; per frame (p50 p95 p99 max ms) update %s, "
             "layout %s, drawing %s, all %s; %u of %u over %.1f ms; binds %u (%u again, most in a frame %u, "
             "%u frames over 4); pictures drawn new %u, %.1f MB (most in a frame %u, %.1f MB); rows' work in all, ms: "
             "binding %.1f, measuring %.1f, drawing %.1f, inserting %.1f\n",
             r->label, renderer_name (r->scroller),
             native ? gdk_surface_get_scale (gtk_native_get_surface (native)) : 0,
             native ? gtk_widget_get_width (GTK_WIDGET (native)) : 0,
             native ? gtk_widget_get_height (GTK_WIDGET (native)) : 0,
             update, layout, paint, total, over, r->f_total->len, budget, r->binds, r->rebinds, r->binds_max,
             r->bind_frames,
             r->pictures, r->picture_bytes / 1048576.0, r->pictures_max, r->picture_bytes_max / 1048576.0,
             r->costs[VG_FRAMES_BIND], r->costs[VG_FRAMES_MEASURE], r->costs[VG_FRAMES_SNAPSHOT],
             r->costs[VG_FRAMES_INSERT]);
  }
  {
    g_autoptr (GArray) after = gpu_engines (r->drm_files);
    double elapsed = (g_get_monotonic_time () - r->engines_at) * 1000.0;
    GString *line = g_string_new (NULL);

    for (guint i = 0; i < after->len; i++)
      {
        gint64 ns = engine_delta (r->engines, after, i);

        if (ns > 0)
          g_string_append_printf (line, "%s%s %.2f ms a frame (%.0f%% of the time)", line->len ? ", " : "",
                                  g_array_index (after, Engine, i).name, ns / 1e6 / MAX (g->len, 1),
                                  elapsed > 0 ? 100.0 * ns / elapsed : 0);
      }
    if (r->f_gpu->len)
      {
        g_autofree char *gpu = spread (r->f_gpu);

        g_string_append_printf (line, "; counted at each frame (p50 p95 p99 max ms) %s (reading it took %.0f us a frame)",
                                gpu, 1000 * r->gpu_read_ms / r->f_gpu->len);
      }
    if (line->len)
      g_string_append (line, "; ");
    if (vg_warm_up_ms () > 0)
      g_string_append_printf (line, "its programs made ahead (vg-warm) in %.0f ms", vg_warm_up_ms ());
    else
      g_string_append_printf (line, "its programs not made ahead (vg-warm: %s)",
                              vg_warm_up_skipped () ? vg_warm_up_skipped () : "not done yet");
    g_print ("vibegram-frames: %s GPU: %s\n", r->label,
             line->len ? line->str : after->len ? "no time counted" : "the driver does not count it");
    g_string_free (line, TRUE);
  }
  report_late (r);
  if (g_getenv ("GSK_DEBUG") || g_getenv ("GDK_DEBUG"))
    g_printerr ("vibegram-mark: %s: the scroll ended\n", r->label);
}

static gboolean
tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  Run *r = data;
  gint64 now = gdk_frame_clock_get_frame_time (clock);
  GtkAdjustment *adj = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (r->scroller));
  double value, top, bottom;

  if (!r->start)
    {
      /* the frames from here on: none of those before, when nothing moved */
      r->start = r->last = now;
      r->timings_done = gdk_frame_clock_get_frame_counter (clock);
      r->drm_files = drm_files ();
      r->engines = gpu_engines (r->drm_files);
      r->gpu_last = gpu_busy (r->drm_files);
      r->engines_at = g_get_monotonic_time ();
      /* where the scroll is among GSK's and GDK's own lines (GSK_DEBUG=shaders: the programs made in it) */
      if (g_getenv ("GSK_DEBUG") || g_getenv ("GDK_DEBUG"))
        g_printerr ("vibegram-mark: %s: the scroll starts\n", r->label);
      return G_SOURCE_CONTINUE;
    }
  count_shown (r, clock);
  value = gtk_adjustment_get_value (adj) + r->speed * (now - r->last) / 1e6;
  r->last = now;
  top = gtk_adjustment_get_lower (adj);
  bottom = gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj);
  if (value >= bottom && r->speed > 0)
    {
      value = bottom;
      r->speed = -r->speed;
    }
  else if (value <= top && r->speed < 0)
    {
      value = top;
      r->speed = -r->speed;
    }
  gtk_adjustment_set_value (adj, value);
  if (now - r->start < r->seconds * G_USEC_PER_SEC)
    return G_SOURCE_CONTINUE;
  g_mutex_lock (&r->lock);
  g_atomic_int_set (&r->stop, 1);
  g_cond_signal (&r->cond);
  g_mutex_unlock (&r->lock);
  g_thread_join (r->thread);
  if (r->ping)
    {
      g_source_destroy (r->ping);
      g_clear_pointer (&r->ping, g_source_unref);
    }
  for (int i = 0; i < 4; i++)
    g_signal_remove_emission_hook (g_signal_lookup (phase_names[i], GDK_TYPE_FRAME_CLOCK), r->phase_ids[i]);
  phase_run = NULL;
  g_object_unref (r->clock);
  report (r);
  r->tick_id = 0;
  if (r->done)
    r->done (r->data);
  g_array_unref (r->gaps);
  g_array_unref (r->f_update);
  g_array_unref (r->f_layout);
  g_array_unref (r->f_paint);
  g_array_unref (r->f_total);
  g_clear_pointer (&r->engines, g_array_unref);
  g_clear_pointer (&r->drm_files, g_ptr_array_unref);
  g_array_unref (r->f_gpu);
  g_array_unref (r->frames);
  g_array_unref (r->late);
  g_mutex_clear (&r->lock);
  g_cond_clear (&r->cond);
  g_free (r->label);
  g_object_unref (r->scroller);
  g_free (r);
  return G_SOURCE_REMOVE;
}

void
vg_frames_scroll (GtkWidget *scroller, const char *label, double speed, double seconds, VgFramesDone done,
                  gpointer data)
{
  Run *r = g_new0 (Run, 1);
  double longest;

  r->scroller = g_object_ref (scroller);
  r->label = g_strdup (label);
  r->speed = speed;
  r->seconds = seconds;
  r->done = done;
  r->data = data;
  r->gaps = g_array_new (FALSE, FALSE, sizeof (double));
  r->f_update = g_array_new (FALSE, FALSE, sizeof (double));
  r->f_layout = g_array_new (FALSE, FALSE, sizeof (double));
  r->f_paint = g_array_new (FALSE, FALSE, sizeof (double));
  r->f_total = g_array_new (FALSE, FALSE, sizeof (double));
  r->f_gpu = g_array_new (FALSE, FALSE, sizeof (double));
  r->frames = g_array_new (FALSE, FALSE, sizeof (Frame));
  r->late = g_array_new (FALSE, FALSE, sizeof (Late));
  g_mutex_init (&r->lock);
  g_cond_init (&r->cond);
  if (vg_app ()->td)
    vg_td_get_stats (vg_app ()->td, &longest, &r->events_before);
  {
    guint textures;
    gsize bytes;
    double decode_ms;

    vg_media_get_stats (vg_app ()->media, &textures, &bytes, &r->decodes_before, &decode_ms);
  }
  r->clock = g_object_ref (gtk_widget_get_frame_clock (scroller));
  phase_run = r;
  for (int i = 0; i < 4; i++)
    r->phase_ids[i] = g_signal_add_emission_hook (g_signal_lookup (phase_names[i], GDK_TYPE_FRAME_CLOCK), 0, phase_hook,
                                                  GINT_TO_POINTER (i), NULL);
  r->thread = g_thread_new ("vibegram-ping", ping_thread, r);
  r->tick_id = gtk_widget_add_tick_callback (scroller, tick, r, NULL);
}

/* ---- the GPU's time for a frame ---- */

static GskRenderNode *
window_node (GtkWidget *window, double scale)
{
  g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (window);
  GtkSnapshot *snapshot = gtk_snapshot_new ();

  gtk_snapshot_scale (snapshot, scale, scale);
  gdk_paintable_snapshot (paintable, snapshot, gtk_widget_get_width (window), gtk_widget_get_height (window));
  return gtk_snapshot_free_to_node (snapshot);
}

/* the time of drawing `node` `runs` times one after the other and reading the last one back, ms: the median of three
 * such, after one not counted (pictures uploaded, shaders made). Less an empty frame's, over `runs`, it is the time a
 * frame takes when frames follow each other: the GPU's, when the GPU is slower than the CPU's part. `gpu`: the GPU's
 * own time in the three, as the kernel counts it (gpu_engines), or -1. */
static double
time_node (GskRenderer *renderer, GskRenderNode *node, const graphene_rect_t *viewport, int runs, double *gpu)
{
  double times[3];
  g_autoptr (GArray) before = NULL;

  for (int k = -1; k < 3; k++)
    {
      gint64 start = g_get_monotonic_time ();

      if (k == 0)
        before = gpu_engines (NULL);
      GdkTexture *texture = NULL;
      GdkTextureDownloader *downloader;
      g_autoptr (GBytes) bytes = NULL;
      gsize stride;

      for (int i = 0; i < runs; i++)
        {
          g_clear_object (&texture);
          texture = gsk_renderer_render_texture (renderer, node, viewport);
        }
      downloader = gdk_texture_downloader_new (texture);
      bytes = gdk_texture_downloader_download_bytes (downloader, &stride);
      gdk_texture_downloader_free (downloader);
      g_object_unref (texture);
      if (k >= 0)
        times[k] = (g_get_monotonic_time () - start) / 1000.0;
    }
  {
    g_autoptr (GArray) after = gpu_engines (NULL);

    *gpu = after->len ? engines_delta (before, after) / 1e6 : -1;
  }
  qsort (times, 3, sizeof (double), compare_double);
  return times[1];
}

static const struct {
  const char *flags, *label;
} variants[] = {
  { "", "frame" },
  { "no-pictures", "without pictures" },
  { "no-text", "without text" },
  { "no-round", "without rounded corners" },
  { "no-icons", "without icons" },
  { "scaled-pictures", "with pictures as texture-scale nodes" },
};

typedef struct {
  GtkWidget       *window;
  GskRenderer     *renderer;
  graphene_rect_t  viewport;
  double           scale, base, base_gpu;
  int              runs, ticks;
  guint            step;          /* each variant twice: in order, then back (the GPU's clock drifts as it goes) */
  double           sum[G_N_ELEMENTS (variants)];
  VgDrawFlags      kept;
  GString         *line;
  VgFramesDone     done;
  gpointer         data;
} Bench;

static guint
bench_variant_of (guint step)
{
  return step < G_N_ELEMENTS (variants) ? step : 2 * G_N_ELEMENTS (variants) - 1 - step;
}

static void
bench_variant (Bench *b)
{
  vg_draw_set_flags (variants[bench_variant_of (b->step)].flags);
  vg_bubble_redraw_all ();
  b->ticks = 0;
}

/* a variant's frame, once it has been drawn: the window's render nodes are those of the frame last drawn */
static gboolean
bench_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  Bench *b = data;
  GskRenderNode *node;

  if (++b->ticks < 3)
    return G_SOURCE_CONTINUE;
  node = window_node (b->window, b->scale);
  if (node)
    {
      double gpu, ms = (time_node (b->renderer, node, &b->viewport, b->runs, &gpu) - b->base) / b->runs;

      /* the GPU's own time, when the kernel counts it: the clock's is mostly the reading back, and varies with it */
      b->sum[bench_variant_of (b->step)] += b->base_gpu >= 0 && gpu >= 0 ? (gpu - b->base_gpu) / (3 * b->runs) : ms;
      gsk_render_node_unref (node);
    }
  if (++b->step < 2 * G_N_ELEMENTS (variants))
    {
      bench_variant (b);
      return G_SOURCE_CONTINUE;
    }
  for (guint i = 0; i < G_N_ELEMENTS (variants); i++)
    g_string_append_printf (b->line, "%s%s %.2f", i ? ", " : "", variants[i].label, b->sum[i] / 2);
  vg_draw_flags = b->kept;
  vg_bubble_redraw_all ();
  g_print ("%s\n", b->line->str);
  g_string_free (b->line, TRUE);
  if (b->done)
    b->done (b->data);
  g_object_unref (b->window);
  g_free (b);
  return G_SOURCE_REMOVE;
}

void
vg_frames_bench (GtkWidget *window, int runs, VgFramesDone done, gpointer data)
{
  GtkNative *native = gtk_widget_get_native (window);
  Bench *b;
  GskRenderNode *empty;

  if (!native || !gtk_native_get_renderer (native))
    {
      if (done)
        done (data);
      return;
    }
  b = g_new0 (Bench, 1);
  b->window = g_object_ref (window);
  b->renderer = gtk_native_get_renderer (native);
  b->scale = gdk_surface_get_scale (gtk_native_get_surface (native));
  b->viewport = GRAPHENE_RECT_INIT (0, 0, round (gtk_widget_get_width (window) * b->scale),
                                    round (gtk_widget_get_height (window) * b->scale));
  b->runs = MAX (runs, 1);
  b->kept = vg_draw_flags;
  b->done = done;
  b->data = data;
  empty = gsk_color_node_new (&(GdkRGBA) { 0, 0, 0, 1 }, &b->viewport);
  b->base = time_node (b->renderer, empty, &b->viewport, b->runs, &b->base_gpu);
  gsk_render_node_unref (empty);
  b->line = g_string_new (NULL);
  if (b->base_gpu >= 0)
    g_string_append_printf (b->line, "vibegram-gpu: %s, %.0fx%.0f px, %d frames at a time; the GPU's time a frame as "
                            "the kernel counts it, less an empty frame's (%.2f), ms: ", G_OBJECT_TYPE_NAME (b->renderer),
                            b->viewport.size.width, b->viewport.size.height, b->runs, b->base_gpu / (3 * b->runs));
  else
    g_string_append_printf (b->line, "vibegram-gpu: %s, %.0fx%.0f px, %d frames at a time; the time a frame by the "
                            "clock, less an empty frame's (%.2f, mostly the reading back), ms: ",
                            G_OBJECT_TYPE_NAME (b->renderer), b->viewport.size.width, b->viewport.size.height, b->runs,
                            b->base / b->runs);
  bench_variant (b);
  gtk_widget_add_tick_callback (window, bench_tick, b, NULL);
}
