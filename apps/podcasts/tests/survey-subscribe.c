/* survey-subscribe: real podcasts subscribed to as the app does, to find the ones that fail. Not a test (it needs
 * the network); built on demand:
 *
 *   meson compile -C BUILD survey-subscribe
 *   POD_DATA_DIR=DIR POD_CACHE_DIR=DIR GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR=BUILD \
 *     BUILD/survey-subscribe [--terms FILE] [--charts us,de,...] [--per N] [--urls FILE] [URL...]
 *
 * The podcasts come from the URLs given (or in FILE, "SOURCE<tab>URL" a line: an earlier survey's again), and from
 * the directories the app searches (Apple's iTunes Search, fyyd, gpodder.net), the first few of each per term of
 * FILE (one term a line), and from Apple's top charts of the countries given, looked up as Add podcast does. A term's
 * results are merged as the search page shows them (pod_search_merge): one it leaves out (another directory's older
 * listing of a podcast) is still tried, and marked "hidden"; one Apple lists without its feed is looked for under its
 * title in fyyd and gpodder.net (pod_search_find), the next found tried when one fails, as the preview page does
 * (source "elsewhere:TERM"); one whose listed feed is gone is looked for so in all three (source "moved:..."). Each
 * is previewed (pod_preview: fetched, its pages
 * followed, a web page's one feed taken, as the preview page does) and subscribed to (pod_subscribe_async), six at a
 * time, into a store in POD_DATA_DIR. One line per podcast on stdout, tab-separated: ok or FAIL, seconds to preview,
 * seconds to subscribe, episodes, shown or hidden, the source, the address, where it ended, the title, the error. */
#include "pod-net.h"
#include "pod-parse.h"
#include "pod-refresh.h"
#include "pod-store.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <string.h>

#define AT_ONCE 6

typedef struct {
  char     *url, *source, *title;
  guint     hops;
  gint64    started, subscribing;
  gboolean  hidden;             /* the search page leaves it out */
  GPtrArray *alternates;        /* char *: the next addresses to try (a podcast Apple lists without its feed) */
  gboolean   looked;            /* looked for elsewhere, its listed feed gone */
  GError    *listed_error;      /* why its listed feed failed */
  char      *listed_url, *author;
  guint     episodes;
  char     *final, *feed_title;
} Job;

static GQueue jobs = G_QUEUE_INIT;
static GHashTable *seen;
static guint running, searches, failed, done;
static GMainLoop *loop;
static guint per_term = 2;
static gboolean sync_subscribe;

static void
job_free (Job *job)
{
  g_free (job->url);
  g_free (job->source);
  g_free (job->title);
  g_free (job->final);
  g_free (job->feed_title);
  g_clear_pointer (&job->alternates, g_ptr_array_unref);
  g_clear_error (&job->listed_error);
  g_free (job->listed_url);
  g_free (job->author);
  g_free (job);
}

static Job *
add_job_full (const char *url, const char *source, const char *title, gboolean hidden)
{
  g_autofree char *key = NULL;
  Job *job;

  if (!url || !*url)
    return NULL;
  key = g_ascii_strdown (url, -1);
  if (!g_hash_table_add (seen, g_steal_pointer (&key)))
    return NULL;
  job = g_new0 (Job, 1);
  job->url = g_strdup (url);
  job->source = g_strdup (source);
  job->title = g_strdup (title);
  job->hidden = hidden;
  g_queue_push_tail (&jobs, job);
  return job;
}

static void
add_job (const char *url, const char *source, const char *title)
{
  add_job_full (url, source, title, FALSE);
}

static void run_jobs (void);

static char *
clean (const char *text)
{
  char *out = g_strdup (text ? text : "");

  g_strdelimit (out, "\t\n\r", ' ');
  return out;
}

static void
report (Job *job, gboolean ok, double preview_s, double subscribe_s, guint episodes, const char *final,
        const char *title, const char *error)
{
  g_autofree char *t = clean (title ? title : job->title), *e = clean (error);

  g_print ("%s\t%.1f\t%.2f\t%u\t%s\t%s\t%s\t%s\t%s\t%s\n", ok ? "ok" : "FAIL", preview_s, subscribe_s, episodes,
           job->hidden ? "hidden" : "shown", job->source, job->url, final ? final : "", t, e);
  if (!ok)
    failed++;
  done++;
}

static void start_job (Job *job);
static void look_moved (Job *job);

/* as the preview page judges a listing out of date (pod-add.c) */
static gboolean
listing_gone (const GError *error)
{
  if (!error)
    return FALSE;
  return error->domain == POD_FEED_ERROR || error->domain == G_RESOLVER_ERROR
         || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)
         || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)
         || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA)
         || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TOO_MANY_LINKS);
}

static void
on_subscribed (GObject *source, GAsyncResult *result, gpointer data)
{
  Job *job = data;
  g_autoptr (GError) error = NULL;
  gint64 id = pod_subscribe_finish (result, &error);
  double subscribe_s = (g_get_monotonic_time () - job->subscribing) / 1e6, preview_s = job->started / 1e6;
  g_autoptr (PodFeed) feed = id > 0 ? pod_store_feed (pod_store_get_default (), id) : NULL;

  if (!feed)
    report (job, FALSE, preview_s, subscribe_s, job->episodes, job->final, job->feed_title,
            error ? error->message : "subscribed, but no podcast in the store");
  else
    report (job, TRUE, preview_s, subscribe_s, feed->n_episodes, job->final, job->feed_title, NULL);
  job_free (job);
  running--;
  run_jobs ();
}

static void
on_previewed (GObject *source, GAsyncResult *result, gpointer data)
{
  Job *job = data;
  g_autoptr (GError) error = NULL;
  g_autofree char *final = NULL;
  g_autoptr (GPtrArray) found = NULL;
  g_autoptr (PodParsed) parsed = pod_preview_finish (result, &final, &found, &error);
  double preview_s = (g_get_monotonic_time () - job->started) / 1e6;

  /* a web page naming its one feed: that feed, as the preview page does */
  if (!parsed && found && found->len == 1 && job->hops < 3)
    {
      job->hops++;
      g_free (job->url);
      job->url = g_strdup (((PodLink *) found->pdata[0])->url);
      start_job (job);
      return;
    }
  if (!parsed && job->alternates && job->alternates->len)
    {
      /* found in another directory, but not there: the next it was found at, as the preview page does */
      g_printerr ("%s: %s failed (%s), trying the next\n", job->title, job->url, error ? error->message : "?");
      g_free (job->url);
      job->url = g_ptr_array_steal_index (job->alternates, 0);
      job->hops = 0;
      start_job (job);
      return;
    }
  if (!parsed && !job->looked && job->title && *job->title && listing_gone (error))
    {
      /* the listing out of date: looked for under its title in the directories, as the preview page does */
      job->looked = TRUE;
      job->listed_error = g_error_copy (error);
      job->listed_url = g_strdup (job->url);
      look_moved (job);
      return;
    }
  if (!parsed && job->listed_error)
    {
      /* (found elsewhere, but failing there too: why its own feed failed) */
      g_clear_error (&error);
      error = g_error_copy (job->listed_error);
      g_free (job->url);
      job->url = g_strdup (job->listed_url);
    }
  if (!parsed)
    {
      g_autofree char *why = NULL;

      if (found && found->len > 1)
        why = g_strdup_printf ("a web page with %u feeds to choose from", found->len);
      else
        why = g_strdup_printf ("%s [%s %d]", error ? error->message : "?",
                               error ? g_quark_to_string (error->domain) : "", error ? error->code : 0);
      report (job, FALSE, preview_s, 0, 0, NULL, NULL, why);
    }
  else
    {
      guint episodes = 0;

      for (guint i = 0; i < parsed->items->len; i++)
        episodes += ((PodItem *) parsed->items->pdata[i])->enclosure_url != NULL;
      if (!episodes)
        report (job, FALSE, preview_s, 0, 0, final, parsed->title, "no episodes with audio or video");
      else
        {
          /* subscribed as the preview page does: the episodes a slice at a time */
          job->episodes = episodes;
          job->final = g_strdup (final ? final : job->url);
          job->feed_title = g_strdup (parsed->title);
          job->started = (gint64) (preview_s * 1e6);
          job->subscribing = g_get_monotonic_time ();
          if (sync_subscribe)
            {
              /* (the old way, at once, for comparison) */
              gint64 id = pod_subscribe (job->final, parsed);
              g_autoptr (PodFeed) feed = id > 0 ? pod_store_feed (pod_store_get_default (), id) : NULL;

              report (job, feed != NULL, preview_s, (g_get_monotonic_time () - job->subscribing) / 1e6,
                      feed ? feed->n_episodes : 0, job->final, job->feed_title, feed ? NULL : "not subscribed");
              job_free (job);
              running--;
              run_jobs ();
              return;
            }
          pod_subscribe_async (job->final, parsed, NULL, NULL, on_subscribed, job);
          return;
        }
    }
  job_free (job);
  running--;
  run_jobs ();
}

static void
start_job (Job *job)
{
  job->started = g_get_monotonic_time ();
  pod_preview (job->url, NULL, on_previewed, job);
}

static void
run_jobs (void)
{
  while (!searches && running < AT_ONCE && jobs.length)
    {
      running++;
      start_job (g_queue_pop_head (&jobs));
    }
  if (!searches && !running && !jobs.length)
    g_main_loop_quit (loop);
}

/* ---- the directories ---- */

typedef enum { ITUNES, FYYD, GPODDER, TOP, LOOKUP } Kind;

/* a term's three directories, merged as the search page merges them once all have answered */
typedef struct {
  char      *term;
  GPtrArray *found[3];
  guint      pending;
  char      *apple_title, *apple_author; /* a podcast Apple lists without its feed, looked for in fyyd and gpodder */
  Job       *moved;                      /* or a job whose listed feed is gone, looked for in all three */
} Term;

static void search_fetch_term (Kind kind, const char *what, const char *url, Term *term);

typedef struct {
  Kind  kind;
  char *what;
  Term *term;
} Search;

static guint apple_only;

static guint found_elsewhere;

/* a podcast Apple lists without its feed: looked for as the preview page does, under its title in the others */
static void
look_elsewhere (const char *term, PodSearchResult *r)
{
  Term *t = g_new0 (Term, 1);
  g_autofree char *b = pod_search_fyyd_url (r->title), *c = pod_search_gpodder_url (r->title);

  t->term = g_strdup (term);
  t->apple_title = g_strdup (r->title);
  t->apple_author = g_strdup (r->author);
  t->pending = 2;
  search_fetch_term (FYYD, r->title, b, t);
  search_fetch_term (GPODDER, r->title, c, t);
}

static guint moved_found;

/* a job whose listed feed failed: the directories asked for its title */
static void
look_moved (Job *job)
{
  Term *t = g_new0 (Term, 1);
  g_autofree char *a = pod_search_itunes_url (job->title), *b = pod_search_fyyd_url (job->title);
  g_autofree char *c = pod_search_gpodder_url (job->title);

  t->term = g_strdup (job->title);
  t->moved = job;
  t->pending = 3;
  search_fetch_term (ITUNES, job->title, a, t);
  search_fetch_term (FYYD, job->title, b, t);
  search_fetch_term (GPODDER, job->title, c, t);
}

static void
moved_done (Term *t)
{
  Job *job = t->moved;
  g_autoptr (GPtrArray) feeds = pod_search_find (t->found, 3, job->title, job->author);
  g_autofree char *failed = pod_search_feed_key (job->listed_url);

  job->alternates = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < feeds->len; i++)
    {
      const char *url = ((PodSearchResult *) feeds->pdata[i])->feed_url;
      g_autofree char *key = pod_search_feed_key (url);

      if (strcmp (key, failed))
        g_ptr_array_add (job->alternates, g_strdup (url));
    }
  for (guint d = 0; d < 3; d++)
    g_clear_pointer (&t->found[d], g_ptr_array_unref);
  g_free (t->term);
  g_free (t);
  if (job->alternates->len)
    {
      moved_found++;
      g_printerr ("%s: %s failed (%s), listed at %s too\n", job->title, job->url, job->listed_error->message,
                  (char *) job->alternates->pdata[0]);
      g_free (job->url);
      job->url = g_ptr_array_steal_index (job->alternates, 0);
      job->hops = 0;
      {
        char *source = g_strdup_printf ("moved:%s", job->source);

        g_free (job->source);
        job->source = source;
      }
      start_job (job);
      return;
    }
  report (job, FALSE, 0, 0, 0, NULL, NULL, job->listed_error->message);
  job_free (job);
  running--;
  run_jobs ();
}

static void
elsewhere_done (Term *t)
{
  g_autoptr (GPtrArray) feeds = pod_search_find (t->found + 1, 2, t->apple_title, t->apple_author);
  g_autofree char *label = g_strdup_printf ("elsewhere:%s", t->term);

  if (!feeds->len)
    {
      g_printerr ("search itunes %s: \"%s\" is Apple's alone: no other directory has it\n", t->term,
                  t->apple_title);
      apple_only++;
    }
  else
    {
      Job *job = add_job_full (((PodSearchResult *) feeds->pdata[0])->feed_url, label, t->apple_title, FALSE);

      found_elsewhere++;
      if (job)
        {
          job->alternates = g_ptr_array_new_with_free_func (g_free);
          for (guint i = 1; i < feeds->len; i++)
            g_ptr_array_add (job->alternates, g_strdup (((PodSearchResult *) feeds->pdata[i])->feed_url));
        }
    }
  for (guint d = 0; d < 3; d++)
    g_clear_pointer (&t->found[d], g_ptr_array_unref);
  g_free (t->apple_title);
  g_free (t->apple_author);
  g_free (t->term);
  g_free (t);
}

static void
term_done (Term *t)
{
  static const char *const names[] = { "itunes", "fyyd", "gpodder" };

  if (t->moved)
    {
      moved_done (t);
      return;
    }
  if (t->apple_title)
    {
      elsewhere_done (t);
      return;
    }
  g_autoptr (GArray) picks = pod_search_merge (t->found, 3);
  g_autoptr (GHashTable) shown = g_hash_table_new (g_direct_hash, g_direct_equal);

  for (guint i = 0; i < picks->len; i++)
    {
      PodSearchPick *p = &g_array_index (picks, PodSearchPick, i);

      g_hash_table_add (shown, t->found[p->list]->pdata[p->index]);
    }
  for (guint d = 0; d < 3; d++)
    {
      g_autofree char *label = g_strdup_printf ("%s:%s", names[d], t->term);
      guint taken = 0;

      for (guint i = 0; t->found[d] && i < t->found[d]->len && taken < per_term; i++)
        {
          PodSearchResult *r = t->found[d]->pdata[i];

          /* Apple's without its feed: looked for in the other directories, as the preview page does */
          if (!r->feed_url)
            {
              if (g_hash_table_contains (shown, r))
                look_elsewhere (t->term, r);
              continue;
            }
          {
            Job *job = add_job_full (r->feed_url, label, r->title, !g_hash_table_contains (shown, r));

            if (job)
              job->author = g_strdup (r->author);
          }
          taken++;
        }
      g_clear_pointer (&t->found[d], g_ptr_array_unref);
    }
  g_free (t->term);
  g_free (t);
}

static void search_fetch (Kind kind, const char *what, const char *url);

static void
on_searched (GObject *source, GAsyncResult *result, gpointer data)
{
  Search *s = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);
  g_autoptr (GPtrArray) found = NULL;
  static const char *const names[] = { "itunes", "fyyd", "gpodder", "top", "lookup" };
  gsize size = 0;
  const char *body = fetch && fetch->body ? g_bytes_get_data (fetch->body, &size) : NULL;

  if (body)
    switch (s->kind)
      {
      case ITUNES:
      case LOOKUP:
        found = pod_search_parse_itunes (body, size, &error);
        break;
      case FYYD:
        found = pod_search_parse_fyyd (body, size, &error);
        break;
      case GPODDER:
        found = pod_search_parse_gpodder (body, size, &error);
        break;
      case TOP:
        found = pod_search_parse_itunes_top (body, size, &error);
        break;
      }
  if (!found)
    g_printerr ("search %s %s: %s\n", names[s->kind], s->what, error ? error->message : "?");
  else if (s->kind == TOP)
    {
      g_autoptr (GString) ids = g_string_new (NULL);

      for (guint i = 0; i < found->len; i++)
        {
          PodSearchResult *r = found->pdata[i];

          if (r->itunes_id)
            g_string_append_printf (ids, "%s%s", ids->len ? "," : "", r->itunes_id);
        }
      if (ids->len)
        {
          g_autofree char *url = pod_search_itunes_lookup_url (ids->str);

          search_fetch (LOOKUP, s->what, url);
        }
    }
  else if (s->kind == LOOKUP)
    {
      g_autofree char *label = g_strdup_printf ("%s:%s", names[s->kind], s->what);

      for (guint i = 0; i < found->len; i++)
        {
          PodSearchResult *r = found->pdata[i];
          Job *job = add_job_full (r->feed_url, label, r->title, FALSE);

          if (job)
            job->author = g_strdup (r->author);
        }
    }
  if (s->term)
    {
      s->term->found[s->kind] = g_steal_pointer (&found);
      if (!--s->term->pending)
        term_done (s->term);
    }
  g_free (s->what);
  g_free (s);
  searches--;
  run_jobs ();
}

static void
search_fetch_term (Kind kind, const char *what, const char *url, Term *term)
{
  Search *s = g_new0 (Search, 1);

  s->kind = kind;
  s->what = g_strdup (what);
  s->term = term;
  searches++;
  pod_net_fetch (url, NULL, NULL, 4 * 1024 * 1024, NULL, on_searched, s);
}

static void
search_fetch (Kind kind, const char *what, const char *url)
{
  search_fetch_term (kind, what, url, NULL);
}

int
main (int argc, char **argv)
{
  g_autofree char *terms_file = NULL, *charts = NULL, *urls_file = NULL;
  int per = 2;
  gboolean no_fyyd = FALSE, no_gpodder = FALSE;
  GOptionEntry entries[] = {
    { "terms", 0, 0, G_OPTION_ARG_FILENAME, &terms_file, "Search terms, one a line", "FILE" },
    { "charts", 0, 0, G_OPTION_ARG_STRING, &charts, "Apple's top charts of these countries", "us,de,..." },
    { "per", 0, 0, G_OPTION_ARG_INT, &per, "Podcasts taken per term and directory", "N" },
    { "no-fyyd", 0, 0, G_OPTION_ARG_NONE, &no_fyyd, "fyyd not searched", NULL },
    { "no-gpodder", 0, 0, G_OPTION_ARG_NONE, &no_gpodder, "gpodder.net not searched", NULL },
    { "urls", 0, 0, G_OPTION_ARG_FILENAME, &urls_file, "Feeds, SOURCE<tab>URL a line", "FILE" },
    { "sync", 0, 0, G_OPTION_ARG_NONE, &sync_subscribe, "Subscribe at once (pod_subscribe), for comparison", NULL },
    { NULL },
  };
  g_autoptr (GOptionContext) context = g_option_context_new ("[URL...]");
  g_autoptr (GError) error = NULL;
  gint64 t0 = g_get_monotonic_time ();

  setlocale (LC_ALL, "");
  g_option_context_add_main_entries (context, entries, NULL);
  if (!g_option_context_parse (context, &argc, &argv, &error))
    {
      g_printerr ("%s\n", error->message);
      return 2;
    }
  per_term = MAX (per, 1);
  seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  loop = g_main_loop_new (NULL, FALSE);
  for (int i = 1; i < argc; i++)
    add_job (argv[i], "given", NULL);
  if (urls_file)
    {
      g_autofree char *text = NULL;
      g_auto (GStrv) lines = NULL;

      if (!g_file_get_contents (urls_file, &text, NULL, &error))
        {
          g_printerr ("%s\n", error->message);
          return 2;
        }
      lines = g_strsplit (text, "\n", -1);
      for (guint i = 0; lines[i]; i++)
        {
          g_auto (GStrv) cols = g_strsplit (lines[i], "\t", 2);

          if (cols[0] && cols[1])
            add_job (g_strstrip (cols[1]), cols[0], NULL);
        }
    }
  if (terms_file)
    {
      g_autofree char *text = NULL;
      g_auto (GStrv) lines = NULL;

      if (!g_file_get_contents (terms_file, &text, NULL, &error))
        {
          g_printerr ("%s\n", error->message);
          return 2;
        }
      lines = g_strsplit (text, "\n", -1);
      for (guint i = 0; lines[i]; i++)
        {
          g_autofree char *term = g_strstrip (g_strdup (lines[i]));
          g_autofree char *a = NULL, *b = NULL, *c = NULL;

          if (!*term || *term == '#')
            continue;
          Term *t = g_new0 (Term, 1);

          t->term = g_strdup (term);
          t->pending = 1 + !no_fyyd + !no_gpodder;
          a = pod_search_itunes_url (term);
          search_fetch_term (ITUNES, term, a, t);
          if (!no_fyyd)
            {
              b = pod_search_fyyd_url (term);
              search_fetch_term (FYYD, term, b, t);
            }
          if (!no_gpodder)
            {
              c = pod_search_gpodder_url (term);
              search_fetch_term (GPODDER, term, c, t);
            }
        }
    }
  if (charts)
    {
      g_auto (GStrv) countries = g_strsplit (charts, ",", -1);

      for (guint i = 0; countries[i]; i++)
        {
          g_autofree char *url = pod_search_itunes_top_url (countries[i], 25);

          search_fetch (TOP, countries[i], url);
        }
    }
  run_jobs ();
  if (searches || running || jobs.length)
    g_main_loop_run (loop);
  g_printerr ("%u podcasts, %u failed; of those Apple lists without a feed, %u found in other directories, %u not;"
              " %u whose listed feed failed found elsewhere; %.0f s\n", done, failed, found_elsewhere, apple_only,
              moved_found, (g_get_monotonic_time () - t0) / 1e6);
  return failed ? 1 : 0;
}
