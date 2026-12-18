/* test-engine: Getit's engine (gt-engine.h) downloading from a libtorrent seeder in the same process.
 *
 * Everything is on 127.0.0.1 and made here: the data is random bytes the test writes, the .torrent files are made by
 * the engine's own gt_engine_create_torrent, and the engine is told the seeder's address directly (no tracker, no
 * DHT, LSD, UPnP or NAT-PMP, nothing on any other network). Each test has its own folder under a temporary one.
 *
 * It covers one file and a folder of files, in v1, v2 and hybrid torrents; pausing and going on after the engine is
 * made again from its saved state; removing with and without the data; a disk that is full (a file size limit:
 * EFBIG, as ENOSPC); .torrent files that are not; a magnet's metadata fetched from the seeder and only the files
 * chosen downloaded; seeding off and the finished folder; trackers and peers added by hand. */
#include "gt-engine.h"

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/load_torrent.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/torrent_handle.hpp>

#include <glib/gstdio.h>
#include <signal.h>
#include <sys/resource.h>

#include <functional>
#include <string>
#include <vector>

static char *tmp_root;

/* ---- the data -------------------------------------------------------------------------------------------------- */

static void
write_random (const std::string &path, size_t size, guint32 seed)
{
  GRand *r = g_rand_new_with_seed (seed);
  std::vector<char> buf (size);
  for (size_t i = 0; i < size; i += 4)
    {
      guint32 v = g_rand_int (r);
      memcpy (&buf[i], &v, MIN ((size_t) 4, size - i));
    }
  g_rand_free (r);
  g_autofree char *dir = g_path_get_dirname (path.c_str ());
  g_mkdir_with_parents (dir, 0755);
  g_assert_true (g_file_set_contents (path.c_str (), buf.data (), (gssize) size, NULL));
}

/* a folder for one test: ROOT/NAME-N */
static std::string
test_dir (const char *name)
{
  static int n;
  std::string dir = std::string (tmp_root) + "/" + name + "-" + std::to_string (++n);
  g_mkdir_with_parents (dir.c_str (), 0755);
  return dir;
}

/* one file, or a folder of five (one in a subfolder, one empty) */
static std::string
make_data (const std::string &dir, bool multi, size_t size)
{
  if (!multi)
    {
      std::string path = dir + "/seed/Test single.bin";
      write_random (path, size, 1);
      return path;
    }
  std::string top = dir + "/seed/Test album";
  write_random (top + "/01 first.bin", size / 2, 2);
  write_random (top + "/02 second.bin", size / 3, 3);
  write_random (top + "/extras/notes.txt", 1234, 4);
  write_random (top + "/extras/cover.bin", size / 6, 5);
  g_file_set_contents ((top + "/readme.txt").c_str (), "Generated data for a local test\n", -1, NULL);
  return top;
}

static bool
same_file (const std::string &a, const std::string &b)
{
  g_autofree char *x = NULL, *y = NULL;
  gsize nx = 0, ny = 0;
  if (!g_file_get_contents (a.c_str (), &x, &nx, NULL) || !g_file_get_contents (b.c_str (), &y, &ny, NULL))
    return false;
  return nx == ny && memcmp (x, y, nx) == 0;
}

/* every file under SRC is the same under DST */
static void
assert_same_tree (const std::string &src, const std::string &dst)
{
  if (g_file_test (src.c_str (), G_FILE_TEST_IS_REGULAR))
    {
      if (!same_file (src, dst))
        g_error ("%s differs from %s", dst.c_str (), src.c_str ());
      return;
    }
  g_autoptr (GDir) d = g_dir_open (src.c_str (), 0, NULL);
  g_assert_nonnull (d);
  const char *name;
  while ((name = g_dir_read_name (d)))
    assert_same_tree (src + "/" + name, dst + "/" + name);
}

static GBytes *
make_torrent (const std::string &path, const char *kind, GVariant *extra = nullptr)
{
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&b, "{sv}", "kind", g_variant_new_string (kind));
  g_variant_builder_add (&b, "{sv}", "comment", g_variant_new_string ("Generated data for a local test"));
  if (extra)
    {
      GVariantIter iter;
      const char *key;
      GVariant *value;
      g_variant_iter_init (&iter, extra);
      while (g_variant_iter_loop (&iter, "{&sv}", &key, &value))
        g_variant_builder_add (&b, "{sv}", key, value);
    }
  g_autoptr (GVariant) options = g_variant_ref_sink (g_variant_builder_end (&b));
  g_autoptr (GError) error = NULL;
  GBytes *torrent = gt_engine_create_torrent (path.c_str (), options, NULL, NULL, NULL, &error);
  g_assert_no_error (error);
  return torrent;
}

/* ---- the seeder ------------------------------------------------------------------------------------------------ */

struct Seeder {
  lt::session *ses;
  int port = 0;

  Seeder ()
  {
    lt::settings_pack p;
    p.set_str (lt::settings_pack::listen_interfaces, "127.0.0.1:0");
    p.set_str (lt::settings_pack::outgoing_interfaces, "127.0.0.1");
    p.set_bool (lt::settings_pack::enable_dht, false);
    p.set_bool (lt::settings_pack::enable_lsd, false);
    p.set_bool (lt::settings_pack::enable_upnp, false);
    p.set_bool (lt::settings_pack::enable_natpmp, false);
    p.set_bool (lt::settings_pack::enable_ip_notifier, false);
    p.set_bool (lt::settings_pack::allow_multiple_connections_per_ip, true);
    p.set_int (lt::settings_pack::alert_mask, lt::alert_category::error);
    ses = new lt::session (p);
    for (int i = 0; i < 100 && (port = ses->listen_port ()) == 0; i++)
      g_usleep (50000);
    g_assert_cmpint (port, >, 0);
  }

  ~Seeder () { delete ses; }

  /* SAVE_PATH holds the data, complete; a limit (bytes/s) makes the download slow enough to stop halfway */
  lt::torrent_handle
  seed (GBytes *torrent, const std::string &save_path, int upload_limit = 0)
  {
    gsize len;
    const char *data = (const char *) g_bytes_get_data (torrent, &len);
    lt::add_torrent_params atp = lt::load_torrent_buffer (lt::span<const char> (data, (std::ptrdiff_t) len));
    atp.save_path = save_path;
    atp.flags |= lt::torrent_flags::seed_mode;
    atp.flags &= ~(lt::torrent_flags::paused | lt::torrent_flags::auto_managed);
    lt::torrent_handle h = ses->add_torrent (std::move (atp));
    if (upload_limit > 0)
      h.set_upload_limit (upload_limit);
    return h;
  }

  std::string address () const { return "127.0.0.1:" + std::to_string (port); }
};

/* ---- the engine ------------------------------------------------------------------------------------------------ */

struct Events {
  std::vector<std::pair<GtEvent, std::string>> seen;
  int count (GtEvent e, const std::string &id) const
  {
    int n = 0;
    for (auto &s : seen)
      if (s.first == e && s.second == id)
        n++;
    return n;
  }
};

static void
on_event (GtEngine *engine, GtEvent event, const char *id, const char *text, gpointer data)
{
  ((Events *) data)->seen.emplace_back (event, id);
}

static void
local_settings (GtSettings *s)
{
  gt_settings_init_defaults (s);
  s->listen_host = "127.0.0.1";
  s->dht = s->lsd = s->upnp = FALSE;
}

static GtEngine *
engine_new (const std::string &state, Events *events, const GtSettings *settings = nullptr)
{
  GtSettings s;
  if (!settings)
    {
      local_settings (&s);
      settings = &s;
    }
  g_autoptr (GError) error = NULL;
  GtEngine *e = gt_engine_new (state.c_str (), settings, &error);
  g_assert_no_error (error);
  gt_engine_set_event_func (e, on_event, events);
  return e;
}

static gboolean
wake (gpointer data)
{
  return G_SOURCE_CONTINUE;
}

/* the main loop turned until COND, at most SECONDS */
static bool
spin_until (const std::function<bool ()> &cond, int seconds)
{
  guint tick = g_timeout_add (50, wake, NULL);
  gint64 end = g_get_monotonic_time () + (gint64) seconds * G_USEC_PER_SEC;
  bool ok;
  while (!(ok = cond ()) && g_get_monotonic_time () < end)
    g_main_context_iteration (NULL, TRUE);
  g_source_remove (tick);
  return ok;
}

static GVariant *
listed (GtEngine *e, const std::string &id)
{
  g_autoptr (GVariant) list = gt_engine_list (e);
  GVariantIter iter;
  GVariant *t;
  g_variant_iter_init (&iter, list);
  while ((t = g_variant_iter_next_value (&iter)))
    {
      const char *tid = "";
      g_variant_lookup (t, "id", "&s", &tid);
      if (id == tid)
        return t;
      g_variant_unref (t);
    }
  return nullptr;
}

static std::string
state_of (GtEngine *e, const std::string &id)
{
  g_autoptr (GVariant) t = listed (e, id);
  const char *state = "";
  if (!t)
    return "(gone)";
  g_variant_lookup (t, "state", "&s", &state);
  return state;
}

static double
progress_of (GtEngine *e, const std::string &id)
{
  g_autoptr (GVariant) t = listed (e, id);
  double p = -1;
  if (t)
    g_variant_lookup (t, "progress", "d", &p);
  return p;
}

static GVariant *
save_to (const std::string &dir, GVariant *wanted = nullptr)
{
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&b, "{sv}", "save-path", g_variant_new_string (dir.c_str ()));
  if (wanted)
    g_variant_builder_add (&b, "{sv}", "wanted", wanted);
  return g_variant_ref_sink (g_variant_builder_end (&b));
}

static std::string
add (GtEngine *e, GBytes *torrent, const std::string &dir)
{
  g_autoptr (GVariant) options = save_to (dir);
  g_autoptr (GError) error = NULL;
  g_autofree char *id = gt_engine_add (e, torrent, options, NULL, &error);
  g_assert_no_error (error);
  return id;
}

/* the seeder's address given until the torrent has a peer (a connection tried while it was still checking is lost) */
static bool
download (GtEngine *e, const std::string &id, const Seeder &seeder, const std::function<bool ()> &until, int seconds)
{
  gint64 next = 0;
  return spin_until ([&] () {
    if (until ())
      return true;
    if (g_get_monotonic_time () > next)
      {
        g_autoptr (GVariant) t = listed (e, id);
        int peers = 0, seeds = 0;
        if (t)
          {
            g_variant_lookup (t, "peers", "i", &peers);
            g_variant_lookup (t, "seeds", "i", &seeds);
          }
        if (peers + seeds == 0)
          gt_engine_add_peer (e, id.c_str (), seeder.address ().c_str (), NULL);
        next = g_get_monotonic_time () + G_USEC_PER_SEC;
      }
    return false;
  }, seconds);
}

static bool
is_done (GtEngine *e, const std::string &id)
{
  std::string s = state_of (e, id);
  return s == "seeding" || s == "finished";
}

/* ---- the tests ------------------------------------------------------------------------------------------------- */

static void
test_bad_torrents (void)
{
  std::string dir = test_dir ("bad");
  Events events;
  GtEngine *e = engine_new (dir + "/state", &events);
  std::string data = make_data (dir, false, 300000);
  g_autoptr (GBytes) good = make_torrent (data, "hybrid");
  gsize len;
  const char *bytes = (const char *) g_bytes_get_data (good, &len);

  const struct {
    const char *what;
    std::string data;
  } bad[] = {
    { "empty", "" },
    { "text", "This is not a torrent file\n" },
    { "html", "<!DOCTYPE html><html><body>404</body></html>" },
    { "a list", "li1ei2ee" },
    { "no info", "d8:announce27:http://127.0.0.1:1/announcee" },
    { "info without pieces", "d4:infod4:name1:a6:lengthi5eee" },
    { "truncated", std::string (bytes, len / 2) },
    { "bad bencoding", std::string ("d4:infod4:name99999:a") },
  };
  for (auto &b : bad)
    {
      g_autoptr (GBytes) torrent = g_bytes_new (b.data.data (), b.data.size ());
      g_autoptr (GError) error = NULL;
      g_autoptr (GVariant) info = gt_engine_inspect (torrent, &error);
      if (info)
        g_error ("%s: taken for a torrent", b.what);
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
      g_clear_error (&error);
      g_autofree char *id = gt_engine_add (e, torrent, NULL, NULL, &error);
      g_assert_null (id);
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
    }
  const char *magnets[] = { "magnet:?dn=nothing", "magnet:?xt=urn:btih:xyz", "http://example.invalid/a.torrent",
                            "" };
  for (const char *m : magnets)
    {
      g_autoptr (GError) error = NULL;
      g_autofree char *id = gt_engine_add_magnet (e, m, NULL, FALSE, NULL, &error);
      g_assert_null (id);
      g_assert_nonnull (error);
    }
  g_autoptr (GVariant) list = gt_engine_list (e);
  g_assert_cmpuint (g_variant_n_children (list), ==, 0);

  /* the good one is read, and added once: the second time names the first */
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) info = gt_engine_inspect (good, &error);
  g_assert_no_error (error);
  const char *name = NULL;
  g_assert_true (g_variant_lookup (info, "name", "&s", &name));
  g_assert_cmpstr (name, ==, "Test single.bin");
  std::string id = add (e, good, dir + "/down");
  g_autofree char *existing = NULL;
  g_autofree char *again = gt_engine_add (e, good, NULL, &existing, &error);
  g_assert_null (again);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_assert_cmpstr (existing, ==, id.c_str ());
  /* an id it does not have */
  g_clear_error (&error);
  g_assert_false (gt_engine_pause (e, "0000", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  gt_engine_free (e);
}

struct Kind {
  const char *kind;
  bool multi;
};

static void
test_download (gconstpointer data)
{
  const Kind *k = (const Kind *) data;
  std::string dir = test_dir (k->kind);
  std::string src = make_data (dir, k->multi, 3 * 1024 * 1024 + 4321);
  g_autoptr (GBytes) torrent = make_torrent (src, k->kind);

  /* the hashes the kind has */
  g_autoptr (GVariant) info = gt_engine_inspect (torrent, NULL);
  const char *v1 = "", *v2 = "", *id_hex = "";
  g_variant_lookup (info, "v1", "&s", &v1);
  g_variant_lookup (info, "v2", "&s", &v2);
  g_variant_lookup (info, "id", "&s", &id_hex);
  bool want_v1 = !g_str_equal (k->kind, "v2"), want_v2 = !g_str_equal (k->kind, "v1");
  g_assert_cmpuint (strlen (v1), ==, want_v1 ? 40 : 0);
  g_assert_cmpuint (strlen (v2), ==, want_v2 ? 64 : 0);
  g_assert_cmpstr (id_hex, ==, want_v1 ? v1 : v2);
  g_autoptr (GVariant) files = g_variant_lookup_value (info, "files", G_VARIANT_TYPE ("a(st)"));
  g_assert_cmpuint (g_variant_n_children (files), ==, k->multi ? 5 : 1);

  Seeder seeder;
  g_autofree char *parent = g_path_get_dirname (src.c_str ());
  seeder.seed (torrent, parent);

  Events events;
  GtEngine *e = engine_new (dir + "/state", &events);
  std::string down = dir + "/down";
  std::string id = add (e, torrent, down);
  g_assert_cmpstr (id.c_str (), ==, id_hex);
  g_assert_cmpint (events.count (GT_EVENT_ADDED, id), ==, 1);
  if (!download (e, id, seeder, [&] () { return is_done (e, id); }, 60))
    g_error ("%s: not downloaded: %s, %.2f", k->kind, state_of (e, id).c_str (), progress_of (e, id));
  g_autofree char *base = g_path_get_basename (src.c_str ());
  assert_same_tree (src, down + "/" + base);
  spin_until ([&] () { return events.count (GT_EVENT_FINISHED, id) > 0; }, 5);
  g_assert_cmpint (events.count (GT_EVENT_FINISHED, id), ==, 1);
  g_assert_cmpfloat (progress_of (e, id), ==, 1.0);

  /* what the detail pages show */
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) fl = gt_engine_files (e, id.c_str (), &error);
  g_assert_no_error (error);
  g_assert_cmpuint (g_variant_n_children (fl), ==, k->multi ? 5 : 1);
  GVariantIter iter;
  const char *path;
  guint64 size, done;
  int prio;
  gboolean complete;
  g_variant_iter_init (&iter, fl);
  while (g_variant_iter_loop (&iter, "(&sttib)", &path, &size, &done, &prio, &complete))
    {
      g_assert_cmpuint (done, ==, size);
      g_assert_true (complete);
      g_assert_cmpint (prio, ==, 4);
    }
  g_autoptr (GBytes) pieces = gt_engine_pieces (e, id.c_str (), &error);
  g_assert_no_error (error);
  gsize n;
  const guint8 *p = (const guint8 *) g_bytes_get_data (pieces, &n);
  g_assert_cmpuint (n, >, 0);
  for (gsize i = 0; i < n; i++)
    g_assert_cmpint (p[i], ==, 2);
  g_autoptr (GVariant) details = gt_engine_details (e, id.c_str (), &error);
  g_assert_no_error (error);
  const char *comment = "", *magnet = "";
  int npieces = 0;
  g_variant_lookup (details, "comment", "&s", &comment);
  g_variant_lookup (details, "magnet", "&s", &magnet);
  g_variant_lookup (details, "pieces", "i", &npieces);
  g_assert_cmpstr (comment, ==, "Generated data for a local test");
  g_assert_cmpint (npieces, ==, (int) n);
  g_assert_true (g_str_has_prefix (magnet, "magnet:?"));
  g_autofree char *data_path = gt_engine_data_path (e, id.c_str (), NULL);
  std::string want_path = down + "/" + base;
  g_assert_cmpstr (data_path, ==, want_path.c_str ());
  g_autoptr (GVariant) peers = gt_engine_peers (e, id.c_str (), &error);
  g_assert_no_error (error);
  g_autoptr (GVariant) totals = gt_engine_totals (e);
  int count = 0, finished = 0;
  g_variant_lookup (totals, "count", "i", &count);
  g_variant_lookup (totals, "finished", "i", &finished);
  g_assert_cmpint (count, ==, 1);
  g_assert_cmpint (finished, ==, 1);
  gt_engine_free (e);
}

/* paused halfway, the engine gone and made again from its state: the torrent is there, paused, with what it had, and
 * goes on to the end when resumed */
static void
test_restart (void)
{
  std::string dir = test_dir ("restart");
  std::string src = make_data (dir, true, 8 * 1024 * 1024);
  g_autoptr (GBytes) torrent = make_torrent (src, "hybrid");
  Seeder seeder;
  g_autofree char *parent = g_path_get_dirname (src.c_str ());
  lt::torrent_handle seed = seeder.seed (torrent, parent, 1024 * 1024);
  std::string state = dir + "/state", down = dir + "/down";

  Events events;
  GtEngine *e = engine_new (state, &events);
  std::string id = add (e, torrent, down);
  if (!download (e, id, seeder, [&] () { return progress_of (e, id) >= 0.25; }, 60))
    g_error ("restart: no progress: %s, %.2f", state_of (e, id).c_str (), progress_of (e, id));
  g_assert_true (gt_engine_pause (e, id.c_str (), NULL));
  g_assert_true (spin_until ([&] () { return state_of (e, id) == "paused"; }, 10));
  double before = progress_of (e, id);
  g_assert_cmpfloat (before, <, 1.0);
  g_assert_true (gt_engine_has_active (e) == FALSE);
  gt_engine_save_all (e, 5000);
  gt_engine_free (e);
  std::string resume = state + "/torrents/" + id + ".resume";
  g_assert_true (g_file_test (resume.c_str (), G_FILE_TEST_IS_REGULAR));
  g_assert_false (gt_engine_state_has_active (state.c_str ()));

  Events events2;
  e = engine_new (state, &events2);
  g_assert_true (spin_until ([&] () { return state_of (e, id) == "paused"; }, 20));
  /* what was had is had again, checked against the pieces' hashes or taken from the resume data */
  g_assert_true (spin_until ([&] () { return progress_of (e, id) >= before * 0.9; }, 20));
  g_assert_cmpfloat (progress_of (e, id), <, 1.0);
  seed.set_upload_limit (0);
  g_assert_true (gt_engine_resume (e, id.c_str (), NULL));
  g_assert_true (gt_engine_has_active (e));
  gt_engine_save_all (e, 5000);
  g_assert_true (gt_engine_state_has_active (state.c_str ()));
  if (!download (e, id, seeder, [&] () { return is_done (e, id); }, 60))
    g_error ("restart: not finished: %s, %.2f", state_of (e, id).c_str (), progress_of (e, id));
  g_autofree char *base = g_path_get_basename (src.c_str ());
  assert_same_tree (src, down + "/" + base);
  gt_engine_free (e);
}

/* removing keeps the data or takes it, and the saved state either way */
static void
test_remove (void)
{
  std::string dir = test_dir ("remove");
  std::string src = make_data (dir, true, 2 * 1024 * 1024);
  g_autoptr (GBytes) torrent = make_torrent (src, "v1");
  Seeder seeder;
  g_autofree char *parent = g_path_get_dirname (src.c_str ());
  seeder.seed (torrent, parent);
  std::string state = dir + "/state";
  g_autofree char *base = g_path_get_basename (src.c_str ());

  for (int with_data : { 0, 1 })
    {
      std::string down = dir + (with_data ? "/down-with" : "/down-without");
      std::string path = down + "/" + base;
      Events events;
      GtEngine *e = engine_new (state, &events);
      std::string id = add (e, torrent, down);
      g_assert_true (download (e, id, seeder, [&] () { return is_done (e, id); }, 60));
      gt_engine_save_all (e, 5000);
      std::string resume = state + "/torrents/" + id + ".resume";
      g_assert_true (g_file_test (resume.c_str (), G_FILE_TEST_EXISTS));
      g_assert_true (gt_engine_remove (e, id.c_str (), with_data, NULL));
      g_assert_cmpint (events.count (GT_EVENT_REMOVED, id), ==, 1);
      g_assert_true (state_of (e, id) == "(gone)");
      g_assert_false (g_file_test (resume.c_str (), G_FILE_TEST_EXISTS));
      if (with_data)
        {
          if (!spin_until ([&] () { return !g_file_test ((path + "/01 first.bin").c_str (), G_FILE_TEST_EXISTS); },
                           10))
            g_error ("remove: the data is still there");
        }
      else
        {
          spin_until ([&] () { return false; }, 1);
          assert_same_tree (src, path);
        }
      gt_engine_save_all (e, 2000);
      gt_engine_free (e);
      /* and it does not come back */
      Events events2;
      e = engine_new (state, &events2);
      g_assert_true (state_of (e, id) == "(gone)");
      gt_engine_free (e);
    }
}

/* the disk fills up: the torrent stops with "disk-full", and goes on once there is room */
static void
test_disk_full_child (void)
{
  if (!g_test_subprocess ())
    return;
  std::string dir = test_dir ("full");
  std::string src = make_data (dir, false, 6 * 1024 * 1024);
  g_autoptr (GBytes) torrent = make_torrent (src, "hybrid");
  Seeder seeder;
  g_autofree char *parent = g_path_get_dirname (src.c_str ());
  seeder.seed (torrent, parent);
  Events events;
  GtEngine *e = engine_new (dir + "/state", &events);

  /* files over 2 MB cannot be written: EFBIG, which a full disk's ENOSPC is taken as */
  struct rlimit old, small;
  getrlimit (RLIMIT_FSIZE, &old);
  small = old;
  small.rlim_cur = 2 * 1024 * 1024;
  signal (SIGXFSZ, SIG_IGN);
  g_assert_cmpint (setrlimit (RLIMIT_FSIZE, &small), ==, 0);

  std::string id = add (e, torrent, dir + "/down");
  if (!download (e, id, seeder, [&] () { return state_of (e, id) == "error"; }, 60))
    g_error ("disk full: no error: %s, %.2f", state_of (e, id).c_str (), progress_of (e, id));
  g_autoptr (GVariant) t = listed (e, id);
  const char *kind = "", *message = "";
  g_variant_lookup (t, "error-kind", "&s", &kind);
  g_variant_lookup (t, "error", "&s", &message);
  if (!g_str_equal (kind, "disk-full") || !*message)
    g_error ("disk full: taken as \"%s\": %s", kind, message);
  g_assert_cmpint (events.count (GT_EVENT_ERROR, id), >=, 1);
  g_assert_false (gt_engine_has_downloading (e));

  /* room again: Resume goes on */
  g_assert_cmpint (setrlimit (RLIMIT_FSIZE, &old), ==, 0);
  g_assert_true (gt_engine_resume (e, id.c_str (), NULL));
  if (!download (e, id, seeder, [&] () { return is_done (e, id); }, 60))
    g_error ("disk full: not finished after resuming: %s, %.2f", state_of (e, id).c_str (), progress_of (e, id));
  g_autofree char *base = g_path_get_basename (src.c_str ());
  assert_same_tree (src, dir + "/down/" + base);
  gt_engine_free (e);
}

static void
test_disk_full (void)
{
  g_test_trap_subprocess ("/engine/disk-full/subprocess", 120 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_DEFAULT);
  g_test_trap_assert_passed ();
}

/* a magnet: the metadata from the seeder while it is a hidden preview, nothing downloaded; then only the files
 * chosen */
static void
test_magnet (void)
{
  std::string dir = test_dir ("magnet");
  std::string src = make_data (dir, true, 3 * 1024 * 1024);
  g_autoptr (GBytes) torrent = make_torrent (src, "hybrid");
  g_autoptr (GVariant) info = gt_engine_inspect (torrent, NULL);
  const char *magnet = NULL;
  g_assert_true (g_variant_lookup (info, "magnet", "&s", &magnet));
  Seeder seeder;
  g_autofree char *parent = g_path_get_dirname (src.c_str ());
  seeder.seed (torrent, parent);
  std::string down = dir + "/down";

  Events events;
  GtEngine *e = engine_new (dir + "/state", &events);
  g_autoptr (GVariant) options = save_to (down);
  g_autoptr (GError) error = NULL;
  g_autofree char *pid = gt_engine_add_magnet (e, magnet, options, TRUE, NULL, &error);
  g_assert_no_error (error);
  std::string id = pid;
  /* hidden, and not saved */
  g_assert_true (state_of (e, id) == "(gone)");
  g_assert_cmpint (events.count (GT_EVENT_ADDED, id), ==, 0);
  bool got = spin_until ([&] () {
    if (events.count (GT_EVENT_METADATA, id) > 0)
      return true;
    gt_engine_add_peer (e, id.c_str (), seeder.address ().c_str (), NULL);
    return false;
  }, 60);
  if (!got)
    g_error ("magnet: no metadata");
  g_autoptr (GVariant) pinfo = gt_engine_info (e, id.c_str (), &error);
  g_assert_no_error (error);
  gboolean has = FALSE;
  g_variant_lookup (pinfo, "has-metadata", "b", &has);
  g_assert_true (has);
  g_autoptr (GVariant) files = g_variant_lookup_value (pinfo, "files", G_VARIANT_TYPE ("a(st)"));
  g_assert_cmpuint (g_variant_n_children (files), ==, 5);
  /* nothing downloaded for a preview */
  spin_until ([&] () { return false; }, 1);
  g_autofree char *base = g_path_get_basename (src.c_str ());
  std::string top = down + "/" + base;
  g_assert_false (g_file_test ((top + "/01 first.bin").c_str (), G_FILE_TEST_EXISTS));

  /* every file but "02 second.bin" */
  GVariantBuilder w;
  g_variant_builder_init (&w, G_VARIANT_TYPE ("ab"));
  std::string skipped;
  GVariantIter iter;
  const char *path;
  guint64 size;
  g_variant_iter_init (&iter, files);
  while (g_variant_iter_next (&iter, "(&st)", &path, &size))
    {
      bool skip = g_str_has_suffix (path, "02 second.bin");
      if (skip)
        skipped = path;
      g_variant_builder_add (&w, "b", !skip);
    }
  g_assert_false (skipped.empty ());
  g_autoptr (GVariant) confirm = save_to (down, g_variant_builder_end (&w));
  g_assert_true (gt_engine_confirm (e, id.c_str (), confirm, &error));
  g_assert_no_error (error);
  g_assert_cmpint (events.count (GT_EVENT_ADDED, id), ==, 1);
  if (!download (e, id, seeder, [&] () { return is_done (e, id); }, 60))
    g_error ("magnet: not finished: %s, %.2f", state_of (e, id).c_str (), progress_of (e, id));
  for (const char *name : { "01 first.bin", "readme.txt", "extras/notes.txt", "extras/cover.bin" })
    if (!same_file (src + "/" + name, top + "/" + name))
      g_error ("magnet: %s differs", name);
  /* the skipped file: not there, or not complete (a hybrid torrent's files start on a piece) */
  g_assert_false (same_file (src + "/02 second.bin", top + "/02 second.bin"));
  g_autoptr (GVariant) fl = gt_engine_files (e, id.c_str (), NULL);
  int prio;
  guint64 done;
  gboolean complete;
  g_variant_iter_init (&iter, fl);
  while (g_variant_iter_next (&iter, "(&sttib)", &path, &size, &done, &prio, &complete))
    g_assert_cmpint (prio, ==, g_str_has_suffix (path, "02 second.bin") ? 0 : 4);

  /* then wanted after all: downloading again, and finished again */
  GVariantBuilder pr;
  g_variant_builder_init (&pr, G_VARIANT_TYPE ("ai"));
  for (gsize i = 0; i < 5; i++)
    g_variant_builder_add (&pr, "i", 4);
  g_autoptr (GVariant) prios = g_variant_ref_sink (g_variant_builder_end (&pr));
  g_assert_true (gt_engine_set_priorities (e, id.c_str (), prios, NULL));
  if (!download (e, id, seeder, [&] () { return is_done (e, id) && progress_of (e, id) == 1.0 &&
                                                same_file (src + "/02 second.bin", top + "/02 second.bin"); }, 60))
    {
      g_autoptr (GVariant) peers = gt_engine_peers (e, id.c_str (), NULL);
      g_autoptr (GVariant) row = listed (e, id);
      g_autofree char *p = peers ? g_variant_print (peers, FALSE) : NULL, *r = row ? g_variant_print (row, FALSE) : NULL;
      g_error ("magnet: the second file not downloaded: %s, %.4f, same %d, peers %s, row %s", state_of (e, id).c_str (),
               progress_of (e, id), same_file (src + "/02 second.bin", top + "/02 second.bin"), p, r);
    }
  g_assert_true (spin_until ([&] () { return events.count (GT_EVENT_FINISHED, id) == 2; }, 10));

  /* a preview dropped */
  g_autoptr (GBytes) other = make_torrent (src + "/extras", "v1");
  g_autoptr (GVariant) oinfo = gt_engine_inspect (other, NULL);
  const char *omagnet = NULL;
  g_variant_lookup (oinfo, "magnet", "&s", &omagnet);
  g_autofree char *oid = gt_engine_add_magnet (e, omagnet, options, TRUE, NULL, &error);
  g_assert_no_error (error);
  g_assert_true (gt_engine_cancel (e, oid, NULL));
  g_assert_false (gt_engine_pause (e, oid, NULL));
  gt_engine_save_all (e, 5000);
  gt_engine_free (e);
  /* only the confirmed one was saved */
  g_autofree char *saved = g_build_filename ((dir + "/state/torrents").c_str (), (id + ".resume").c_str (), NULL);
  g_autofree char *osaved = g_build_filename ((dir + "/state/torrents").c_str (), (std::string (oid) + ".resume").c_str (),
                                              NULL);
  g_assert_true (g_file_test (saved, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (osaved, G_FILE_TEST_EXISTS));
}

/* seeding off: a finished torrent stops; the finished folder: its data is moved there */
static void
test_seed_off_and_move (void)
{
  std::string dir = test_dir ("seed-off");
  std::string src = make_data (dir, true, 2 * 1024 * 1024);
  g_autoptr (GBytes) torrent = make_torrent (src, "v2");
  Seeder seeder;
  g_autofree char *parent = g_path_get_dirname (src.c_str ());
  seeder.seed (torrent, parent);
  std::string finished = dir + "/finished";
  GtSettings s;
  local_settings (&s);
  s.seed = FALSE;
  s.move_to = finished.c_str ();
  Events events;
  GtEngine *e = engine_new (dir + "/state", &events, &s);
  std::string id = add (e, torrent, dir + "/down");
  if (!download (e, id, seeder, [&] () { return state_of (e, id) == "finished"; }, 60))
    g_error ("seed off: not stopped: %s", state_of (e, id).c_str ());
  g_autofree char *base = g_path_get_basename (src.c_str ());
  if (!spin_until ([&] () { return events.count (GT_EVENT_MOVED, id) > 0; }, 20))
    g_error ("not moved");
  assert_same_tree (src, finished + "/" + base);
  g_assert_false (g_file_test ((dir + "/down/" + base + "/01 first.bin").c_str (), G_FILE_TEST_EXISTS));
  g_autoptr (GVariant) t = listed (e, id);
  const char *save_path = "";
  g_variant_lookup (t, "save-path", "&s", &save_path);
  g_assert_cmpstr (save_path, ==, finished.c_str ());
  g_assert_false (gt_engine_has_active (e));
  gt_engine_free (e);
}

/* trackers and peers added by hand, and a .torrent's own */
static void
test_trackers_and_peers (void)
{
  std::string dir = test_dir ("trackers");
  std::string src = make_data (dir, false, 500000);
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  const char *trackers[] = { "http://127.0.0.1:9/announce", NULL };
  g_variant_builder_add (&b, "{sv}", "trackers", g_variant_new_strv (trackers, -1));
  g_variant_builder_add (&b, "{sv}", "private", g_variant_new_boolean (TRUE));
  g_autoptr (GVariant) extra = g_variant_ref_sink (g_variant_builder_end (&b));
  g_autoptr (GBytes) torrent = make_torrent (src, "hybrid", extra);
  g_autoptr (GVariant) info = gt_engine_inspect (torrent, NULL);
  gboolean priv = FALSE;
  g_variant_lookup (info, "private", "b", &priv);
  g_assert_true (priv);

  GtSettings s;
  local_settings (&s);
  const char *defaults[] = { "http://127.0.0.1:10/announce", NULL };
  s.trackers = defaults;
  Events events;
  GtEngine *e = engine_new (dir + "/state", &events, &s);
  std::string id = add (e, torrent, dir + "/down");
  auto urls = [&] () {
    std::vector<std::string> out;
    g_autoptr (GVariant) list = gt_engine_trackers (e, id.c_str (), NULL);
    GVariantIter iter;
    GVariant *t;
    g_variant_iter_init (&iter, list);
    while ((t = g_variant_iter_next_value (&iter)))
      {
        const char *url;
        g_variant_lookup (t, "url", "&s", &url);
        out.push_back (url);
        g_variant_unref (t);
      }
    return out;
  };
  /* private: the default trackers are not added to it */
  auto first = urls ();
  g_assert_cmpuint (first.size (), ==, 1);
  g_assert_cmpstr (first[0].c_str (), ==, trackers[0]);
  const char *more[] = { "udp://127.0.0.1:11/announce", " http://127.0.0.1:12/announce ", NULL };
  g_assert_true (gt_engine_add_trackers (e, id.c_str (), more, NULL));
  g_assert_cmpuint (urls ().size (), ==, 3);
  g_autoptr (GError) error = NULL;
  const char *bad[] = { "ftp://127.0.0.1/announce", NULL };
  g_assert_false (gt_engine_add_trackers (e, id.c_str (), bad, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  const char *gone[] = { trackers[0], NULL };
  g_assert_true (gt_engine_remove_trackers (e, id.c_str (), gone, NULL));
  auto left = urls ();
  g_assert_cmpuint (left.size (), ==, 2);
  g_assert_cmpstr (left[0].c_str (), ==, more[0]);
  g_assert_cmpstr (left[1].c_str (), ==, "http://127.0.0.1:12/announce");

  g_assert_false (gt_engine_add_peer (e, id.c_str (), "nonsense", &error));
  g_clear_error (&error);
  g_assert_false (gt_engine_add_peer (e, id.c_str (), "example.invalid:80", &error));
  g_clear_error (&error);
  g_assert_true (gt_engine_add_peer (e, id.c_str (), "127.0.0.1:9", NULL));
  g_assert_true (gt_engine_add_peer (e, id.c_str (), "[::1]:9", NULL));

  /* a torrent that is not private has the default trackers */
  std::string src2 = dir + "/seed/other.bin";
  write_random (src2, 100000, 9);
  g_autoptr (GBytes) open = make_torrent (src2, "v1");
  std::string id2 = add (e, open, dir + "/down");
  g_autoptr (GVariant) list2 = gt_engine_trackers (e, id2.c_str (), NULL);
  g_assert_cmpuint (g_variant_n_children (list2), ==, 1);
  gt_engine_free (e);
}

/* making a .torrent can be stopped halfway */
static GCancellable *create_cancel;

static void
cancel_halfway (double fraction, gpointer data)
{
  (*(int *) data)++;
  if (fraction >= 0.3)
    g_cancellable_cancel (create_cancel);
}

static void
test_create_cancel (void)
{
  std::string dir = test_dir ("create");
  std::string src = make_data (dir, false, 24 * 1024 * 1024);
  create_cancel = g_cancellable_new ();
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&b, "{sv}", "piece-length", g_variant_new_int32 (64 * 1024));
  g_autoptr (GVariant) options = g_variant_ref_sink (g_variant_builder_end (&b));
  int calls = 0;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) torrent = gt_engine_create_torrent (src.c_str (), options, cancel_halfway, &calls, create_cancel,
                                                         &error);
  g_assert_null (torrent);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_assert_cmpint (calls, >, 0);
  g_clear_object (&create_cancel);
  g_clear_error (&error);
  g_autoptr (GBytes) none = gt_engine_create_torrent ((dir + "/no such file").c_str (), NULL, NULL, NULL, NULL,
                                                      &error);
  g_assert_null (none);
  g_assert_nonnull (error);
}

static void
remove_tree (const char *path)
{
  if (g_file_test (path, G_FILE_TEST_IS_DIR) && !g_file_test (path, G_FILE_TEST_IS_SYMLINK))
    {
      g_autoptr (GDir) d = g_dir_open (path, 0, NULL);
      const char *name;
      while (d && (name = g_dir_read_name (d)))
        {
          g_autofree char *child = g_build_filename (path, name, NULL);
          remove_tree (child);
        }
      g_rmdir (path);
    }
  else
    g_unlink (path);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  const char *base = g_getenv ("MESON_BUILD_ROOT");
  g_autofree char *tmpl = g_build_filename (base ? base : g_get_tmp_dir (), "getit-test-XXXXXX", NULL);
  /* the subprocess shares the parent's folder */
  const char *inherited = g_getenv ("GETIT_TEST_DIR");
  if (inherited)
    tmp_root = g_strdup (inherited);
  else
    {
      tmp_root = g_mkdtemp (g_strdup (tmpl));
      g_setenv ("GETIT_TEST_DIR", tmp_root, TRUE);
    }
  static const Kind kinds[] = {
    { "v1", false }, { "v2", false }, { "hybrid", false }, { "v1", true }, { "v2", true }, { "hybrid", true },
  };
  g_test_add_func ("/engine/bad-torrents", test_bad_torrents);
  for (const Kind &k : kinds)
    {
      g_autofree char *name = g_strdup_printf ("/engine/download/%s-%s", k.kind, k.multi ? "folder" : "file");
      g_test_add_data_func (name, &k, test_download);
    }
  g_test_add_func ("/engine/restart", test_restart);
  g_test_add_func ("/engine/remove", test_remove);
  g_test_add_func ("/engine/disk-full", test_disk_full);
  g_test_add_func ("/engine/disk-full/subprocess", test_disk_full_child);
  g_test_add_func ("/engine/magnet", test_magnet);
  g_test_add_func ("/engine/seed-off-and-move", test_seed_off_and_move);
  g_test_add_func ("/engine/trackers-and-peers", test_trackers_and_peers);
  g_test_add_func ("/engine/create-cancel", test_create_cancel);
  int status = g_test_run ();
  /* the test's own folder, made above, kept when a test failed */
  if (!inherited && status == 0)
    remove_tree (tmp_root);
  return status;
}
