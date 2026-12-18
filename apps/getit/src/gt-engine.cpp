/* gt-engine: Getit's BitTorrent engine (gt-engine.h), on libtorrent-rasterbar 2.0. */
#include "gt-engine.h"

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/announce_entry.hpp>
#include <libtorrent/bdecode.hpp>
#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/load_torrent.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/peer_info.hpp>
#include <libtorrent/posix_disk_io.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/version.hpp>
#include <libtorrent/write_resume_data.hpp>

#include <glib-unix.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

/* the priorities libtorrent knows, as Getit names them */
constexpr int PRIO_SKIP = 0, PRIO_NORMAL = 4, PRIO_TOP = 7;
constexpr int TICK_SECONDS = 2;
constexpr int SAVE_EVERY_TICKS = 30;   /* changed torrents saved every minute meanwhile */

struct Tor {
  lt::torrent_handle h;
  std::string id;
  bool preview = false;        /* a magnet being looked at in the add page: hidden, not saved */
  bool confirm_all = false;    /* confirmed before its metadata came: every file wanted when it does */
  bool first_last = false;     /* each wanted file's first and last pieces first */
  bool seed_done = false;      /* the seeding limits stopped it once */
  bool done_notified = false;  /* GT_EVENT_FINISHED went for what is wanted now */
  bool moved = false;          /* moved to the finished folder */
  std::string error_kind;
  std::string error_message;  /* the last file error's, when libtorrent's status has none */
  lt::time_point cleared{};   /* errors from before this were dealt with (Resume, Recheck) */
  std::vector<lt::tcp::endpoint> seen;  /* a preview's peers, for the torrent it becomes */
};

std::string
hex (const char *data, size_t n)
{
  static const char digits[] = "0123456789abcdef";
  std::string s;
  s.reserve (n * 2);
  for (size_t i = 0; i < n; i++)
    {
      s += digits[((unsigned char) data[i]) >> 4];
      s += digits[((unsigned char) data[i]) & 15];
    }
  return s;
}

std::string
id_for (const lt::info_hash_t &ih)
{
  if (ih.has_v1 ())
    return hex (ih.v1.data (), ih.v1.size ());
  return hex (ih.v2.data (), ih.v2.size ());
}

std::string
v1_hex (const lt::info_hash_t &ih)
{
  return ih.has_v1 () ? hex (ih.v1.data (), ih.v1.size ()) : std::string ();
}

std::string
v2_hex (const lt::info_hash_t &ih)
{
  return ih.has_v2 () ? hex (ih.v2.data (), ih.v2.size ()) : std::string ();
}

/* text from the network (a peer's client, a comment) as valid UTF-8 */
GVariant *
str_variant (const std::string &s)
{
  if (g_utf8_validate (s.data (), (gssize) s.size (), NULL))
    return g_variant_new_string (s.c_str ());
  g_autofree char *valid = g_utf8_make_valid (s.data (), (gssize) s.size ());
  return g_variant_new_string (valid);
}

const char *
classify_error (const lt::error_code &ec)
{
  if (!ec)
    return "";
  if (ec == boost::system::errc::no_space_on_device || ec == boost::system::errc::file_too_large
#ifdef EDQUOT
      || (ec.category () == boost::system::system_category () && ec.value () == EDQUOT)
      || (ec.category () == boost::system::generic_category () && ec.value () == EDQUOT)
#endif
      )
    return "disk-full";
  if (ec == boost::system::errc::permission_denied || ec == boost::system::errc::operation_not_permitted
      || ec == boost::system::errc::read_only_file_system)
    return "permission";
  return "other";
}

std::string
default_save_path ()
{
  const char *dir = g_get_user_special_dir (G_USER_DIRECTORY_DOWNLOAD);
  if (dir && *dir)
    return dir;
  g_autofree char *home = g_build_filename (g_get_home_dir (), "Downloads", NULL);
  return home;
}

gboolean
options_bool (GVariant *options, const char *key, gboolean fallback)
{
  gboolean v;
  if (options && g_variant_lookup (options, key, "b", &v))
    return v;
  return fallback;
}

/* the indices of the files a user sees: every file but the pad files v2 and hybrid torrents have */
std::vector<lt::file_index_t>
real_files (const lt::file_storage &fs)
{
  std::vector<lt::file_index_t> out;
  for (lt::file_index_t i : fs.file_range ())
    if (!(fs.file_flags (i) & lt::file_storage::flag_pad_file))
      out.push_back (i);
  return out;
}

GVariant *
info_variant (const lt::torrent_info &ti, const std::vector<lt::announce_entry> &extra_trackers)
{
  GVariantBuilder b, files, trackers;
  const lt::file_storage &fs = ti.files ();
  std::int64_t size = 0;

  g_variant_builder_init (&files, G_VARIANT_TYPE ("a(st)"));
  for (lt::file_index_t i : real_files (fs))
    {
      std::string path = fs.file_path (i);
      g_autofree char *valid = g_utf8_make_valid (path.c_str (), -1);
      g_variant_builder_add (&files, "(st)", valid, (guint64) fs.file_size (i));
      size += fs.file_size (i);
    }
  g_variant_builder_init (&trackers, G_VARIANT_TYPE ("as"));
  std::vector<std::string> seen;
  auto add_tracker = [&] (const std::string &url) {
    if (std::find (seen.begin (), seen.end (), url) != seen.end ())
      return;
    seen.push_back (url);
    g_autofree char *valid = g_utf8_make_valid (url.c_str (), -1);
    g_variant_builder_add (&trackers, "s", valid);
  };
  for (const auto &ae : ti.trackers ())
    add_tracker (ae.url);
  for (const auto &ae : extra_trackers)
    add_tracker (ae.url);

  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&b, "{sv}", "name", str_variant (ti.name ()));
  g_variant_builder_add (&b, "{sv}", "size", g_variant_new_uint64 (size));
  g_variant_builder_add (&b, "{sv}", "files", g_variant_builder_end (&files));
  g_variant_builder_add (&b, "{sv}", "comment", str_variant (ti.comment ()));
  g_variant_builder_add (&b, "{sv}", "creator", str_variant (ti.creator ()));
  g_variant_builder_add (&b, "{sv}", "created", g_variant_new_int64 (ti.creation_date ()));
  g_variant_builder_add (&b, "{sv}", "private", g_variant_new_boolean (ti.priv ()));
  g_variant_builder_add (&b, "{sv}", "pieces", g_variant_new_int32 (ti.num_pieces ()));
  g_variant_builder_add (&b, "{sv}", "piece-length", g_variant_new_int32 (ti.piece_length ()));
  g_variant_builder_add (&b, "{sv}", "v1", g_variant_new_string (v1_hex (ti.info_hashes ()).c_str ()));
  g_variant_builder_add (&b, "{sv}", "v2", g_variant_new_string (v2_hex (ti.info_hashes ()).c_str ()));
  g_variant_builder_add (&b, "{sv}", "trackers", g_variant_builder_end (&trackers));
  g_variant_builder_add (&b, "{sv}", "id", g_variant_new_string (id_for (ti.info_hashes ()).c_str ()));
  g_variant_builder_add (&b, "{sv}", "magnet", str_variant (lt::make_magnet_uri (ti)));
  return g_variant_builder_end (&b);
}

} /* namespace */

struct _GtEngine {
  lt::session *ses = nullptr;
  std::string dir;
  /* the settings, with their strings owned here */
  GtSettings settings{};
  std::string move_to, listen_host;
  std::vector<std::string> trackers;
  std::map<std::string, Tor> tors;
  GtEngineEventFunc func = nullptr;
  gpointer func_data = nullptr;
  int pipe_fds[2] = { -1, -1 };
  guint fd_source = 0, tick_source = 0;
  int ticks = 0;
  bool debug = g_getenv ("GETIT_DEBUG") != NULL;
  int pending_saves = 0;
  bool session_paused = false;
};

static void
emit (GtEngine *self, GtEvent event, const std::string &id, const std::string &text = std::string ())
{
  if (self->func)
    self->func (self, event, id.c_str (), text.c_str (), self->func_data);
}

static Tor *
find (GtEngine *self, const char *id, GError **error)
{
  auto it = self->tors.find (id ? id : "");
  if (it == self->tors.end () || !it->second.h.is_valid ())
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No torrent %s", id ? id : "");
      return nullptr;
    }
  return &it->second;
}

static Tor *
find_handle (GtEngine *self, const lt::torrent_handle &h)
{
  for (auto &kv : self->tors)
    if (kv.second.h == h)
      return &kv.second;
  return nullptr;
}

static std::string
resume_path (GtEngine *self, const std::string &id)
{
  return self->dir + "/torrents/" + id + ".resume";
}

/* ---- settings ------------------------------------------------------------------------------------------------- */

void
gt_settings_init_defaults (GtSettings *s)
{
  memset (s, 0, sizeof *s);
  s->max_downloads = 3;
  s->max_seeds = 3;
  s->max_active = 5;
  s->encryption = GT_ENCRYPTION_PREFER;
  s->dht = s->lsd = s->pex = s->upnp = s->utp = TRUE;
  s->seed = TRUE;
  s->add_to_top = TRUE;
}

static void
keep_settings (GtEngine *self, const GtSettings *s)
{
  self->settings = *s;
  self->move_to = s->move_to ? s->move_to : "";
  self->listen_host = s->listen_host ? s->listen_host : "";
  self->trackers.clear ();
  for (int i = 0; s->trackers && s->trackers[i]; i++)
    if (*s->trackers[i])
      self->trackers.push_back (s->trackers[i]);
  self->settings.move_to = self->move_to.c_str ();
  self->settings.listen_host = self->listen_host.empty () ? nullptr : self->listen_host.c_str ();
  self->settings.trackers = nullptr;
}

static lt::settings_pack
pack_for (const GtSettings *s)
{
  lt::settings_pack p;
  p.set_int (lt::settings_pack::alert_mask,
             lt::alert_category::error | lt::alert_category::status | lt::alert_category::storage);
  p.set_str (lt::settings_pack::user_agent, std::string ("Getit/1.0 libtorrent/") + lt::version ());
  p.set_str (lt::settings_pack::peer_fingerprint, lt::generate_fingerprint ("GI", 1, 0, 0, 0));
  p.set_int (lt::settings_pack::download_rate_limit, std::max (0, s->download_limit));
  p.set_int (lt::settings_pack::upload_rate_limit, std::max (0, s->upload_limit));
  p.set_int (lt::settings_pack::active_downloads, s->max_downloads);
  p.set_int (lt::settings_pack::active_seeds, s->max_seeds);
  p.set_int (lt::settings_pack::active_limit, s->max_active < 0 ? 100000 : s->max_active);
  p.set_int (lt::settings_pack::active_checking, 1);
  if (s->max_connections > 0)
    p.set_int (lt::settings_pack::connections_limit, s->max_connections);
  int port = s->port > 0 && s->port < 65536 ? s->port : 0;
  char listen[128];
  if (s->listen_host && *s->listen_host)
    g_snprintf (listen, sizeof listen, "%s:%d", s->listen_host, port);
  else
    g_snprintf (listen, sizeof listen, "0.0.0.0:%d,[::]:%d", port, port);
  p.set_str (lt::settings_pack::listen_interfaces, listen);
  p.set_bool (lt::settings_pack::enable_dht, s->dht);
  p.set_bool (lt::settings_pack::enable_lsd, s->lsd);
  p.set_bool (lt::settings_pack::enable_upnp, s->upnp);
  p.set_bool (lt::settings_pack::enable_natpmp, s->upnp);
  p.set_bool (lt::settings_pack::enable_outgoing_utp, s->utp);
  p.set_bool (lt::settings_pack::enable_incoming_utp, s->utp);
  int policy = s->encryption == GT_ENCRYPTION_REQUIRE ? lt::settings_pack::pe_forced
             : s->encryption == GT_ENCRYPTION_OFF ? lt::settings_pack::pe_disabled
             : lt::settings_pack::pe_enabled;
  p.set_int (lt::settings_pack::out_enc_policy, policy);
  p.set_int (lt::settings_pack::in_enc_policy, policy);
  p.set_int (lt::settings_pack::allowed_enc_level, lt::settings_pack::pe_both);
  if (s->listen_host && *s->listen_host)
    {
      /* a test on one host: every peer is on 127.0.0.1, and nothing looks at the network's interfaces */
      p.set_bool (lt::settings_pack::allow_multiple_connections_per_ip, true);
      p.set_bool (lt::settings_pack::enable_ip_notifier, false);
      p.set_str (lt::settings_pack::outgoing_interfaces, s->listen_host);
      /* its only seed is tried again a second after it left, not a minute (libtorrent's wait, which a swarm of
       * many peers never notices): a finished torrent with a file wanted again gets on at once */
      p.set_int (lt::settings_pack::min_reconnect_time, 1);
    }
  return p;
}

static void
apply_pex (GtEngine *self)
{
  for (auto &kv : self->tors)
    if (kv.second.h.is_valid ())
      {
        if (self->settings.pex)
          kv.second.h.unset_flags (lt::torrent_flags::disable_pex);
        else
          kv.second.h.set_flags (lt::torrent_flags::disable_pex);
      }
}

void
gt_engine_apply_settings (GtEngine *self, const GtSettings *s)
{
  keep_settings (self, s);
  self->ses->apply_settings (pack_for (&self->settings));
  apply_pex (self);
}

/* ---- saving --------------------------------------------------------------------------------------------------- */

static void
save (GtEngine *self, Tor *t, bool only_if_modified = false)
{
  if (!t || t->preview || !t->h.is_valid ())
    return;
  lt::resume_data_flags_t flags = lt::torrent_handle::save_info_dict;
  if (only_if_modified)
    flags |= lt::torrent_handle::only_if_modified;
  t->h.save_resume_data (flags);
  self->pending_saves++;
}

static void
write_resume (GtEngine *self, Tor *t, const lt::add_torrent_params &params)
{
  lt::entry e = lt::write_resume_data (params);
  e["getit-id"] = t->id;
  e["getit-first-last"] = t->first_last ? 1 : 0;
  e["getit-seed-done"] = t->seed_done ? 1 : 0;
  e["getit-done-notified"] = t->done_notified ? 1 : 0;
  e["getit-moved"] = t->moved ? 1 : 0;
  e["getit-confirm-all"] = t->confirm_all ? 1 : 0;
  std::vector<char> buf;
  lt::bencode (std::back_inserter (buf), e);
  g_autoptr (GError) error = NULL;
  std::string path = resume_path (self, t->id);
  if (!g_file_set_contents_full (path.c_str (), buf.data (), (gssize) buf.size (),
                                 G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error))
    g_warning ("%s", error->message);
}

/* ---- the first and last pieces ---------------------------------------------------------------------------------- */

static void
apply_first_last (Tor *t)
{
  auto ti = t->h.torrent_file ();
  if (!ti)
    return;
  /* the file priorities set every piece's again; then each wanted file's ends go first */
  auto prios = t->h.get_file_priorities ();
  t->h.prioritize_files (prios);
  if (!t->first_last)
    return;
  const lt::file_storage &fs = ti->files ();
  for (lt::file_index_t i : real_files (fs))
    {
      if (static_cast<int> (i) < (int) prios.size () && prios[static_cast<int> (i)] == lt::dont_download)
        continue;
      if (fs.file_size (i) == 0)
        continue;
      lt::piece_index_t first = fs.map_file (i, 0, 1).piece;
      lt::piece_index_t last = fs.map_file (i, fs.file_size (i) - 1, 1).piece;
      t->h.piece_priority (first, lt::top_priority);
      t->h.piece_priority (last, lt::top_priority);
    }
}

/* ---- alerts --------------------------------------------------------------------------------------------------- */

/* the peers a preview is connected to: once its metadata came it wants nothing and the seeds leave it, so the torrent
 * it becomes is given them to connect to at once (rather than in a minute, libtorrent's wait before a peer that left
 * is tried again) */
static void
remember_peers (Tor *t)
{
  std::vector<lt::peer_info> peers;
  t->h.get_peer_info (peers);
  for (const auto &p : peers)
    if (std::find (t->seen.begin (), t->seen.end (), p.ip) == t->seen.end ())
      t->seen.push_back (p.ip);
}

static void
finished (GtEngine *self, Tor *t)
{
  lt::torrent_status st = t->h.status ();
  if (st.total_wanted <= 0)
    return;
  if (!t->done_notified)
    {
      t->done_notified = true;
      emit (self, GT_EVENT_FINISHED, t->id, st.name);
    }
  if (!self->move_to.empty () && !t->moved && st.save_path != self->move_to)
    {
      g_mkdir_with_parents (self->move_to.c_str (), 0755);
      t->h.move_storage (self->move_to, lt::move_flags_t::dont_replace);
    }
  t->moved = true;
  save (self, t);
}

/* the first error says what is wrong: a full disk's writes fail, then the reads of what was never written ("End of
 * file") follow, and those do not make it another kind */
static void
note_error (Tor *t, const lt::error_code &ec)
{
  if (t->error_kind.empty () || t->error_kind == "other")
    {
      t->error_kind = classify_error (ec);
      t->error_message = ec.message ();
    }
}

static void
handle_alert (GtEngine *self, lt::alert *a)
{
  if (auto *s = lt::alert_cast<lt::save_resume_data_alert> (a))
    {
      self->pending_saves = std::max (0, self->pending_saves - 1);
      Tor *t = find_handle (self, s->handle);
      if (t && !t->preview)
        write_resume (self, t, s->params);
      return;
    }
  if (lt::alert_cast<lt::save_resume_data_failed_alert> (a))
    {
      self->pending_saves = std::max (0, self->pending_saves - 1);
      return;
    }
  if (auto *m = lt::alert_cast<lt::metadata_received_alert> (a))
    {
      Tor *t = find_handle (self, m->handle);
      if (!t)
        return;
      if (t->preview)
        remember_peers (t);
      if (t->confirm_all)
        {
          auto ti = t->h.torrent_file ();
          if (ti)
            t->h.prioritize_files (std::vector<lt::download_priority_t> (ti->num_files (), lt::default_priority));
          t->confirm_all = false;
        }
      if (t->first_last)
        apply_first_last (t);
      emit (self, GT_EVENT_METADATA, t->id);
      save (self, t);
      return;
    }
  if (auto *f = lt::alert_cast<lt::torrent_finished_alert> (a))
    {
      Tor *t = find_handle (self, f->handle);
      if (t && !t->preview)
        finished (self, t);
      return;
    }
  if (auto *e = lt::alert_cast<lt::file_error_alert> (a))
    {
      Tor *t = find_handle (self, e->handle);
      if (!t || e->timestamp () < t->cleared)
        return;
      note_error (t, e->error);
      g_message ("%s: %s: %s", t->id.c_str (), e->filename (), e->error.message ().c_str ());
      emit (self, GT_EVENT_ERROR, t->id, e->error.message ());
      return;
    }
  if (auto *e = lt::alert_cast<lt::torrent_error_alert> (a))
    {
      Tor *t = find_handle (self, e->handle);
      if (!t || e->timestamp () < t->cleared)
        return;
      note_error (t, e->error);
      emit (self, GT_EVENT_ERROR, t->id, e->error.message ());
      return;
    }
  if (auto *mv = lt::alert_cast<lt::storage_moved_alert> (a))
    {
      Tor *t = find_handle (self, mv->handle);
      if (t)
        {
          emit (self, GT_EVENT_MOVED, t->id, mv->storage_path ());
          save (self, t);
        }
      return;
    }
  if (auto *mf = lt::alert_cast<lt::storage_moved_failed_alert> (a))
    {
      Tor *t = find_handle (self, mf->handle);
      if (t)
        emit (self, GT_EVENT_ERROR, t->id, mf->error.message ());
      return;
    }
  if (auto *sc = lt::alert_cast<lt::state_changed_alert> (a))
    {
      Tor *t = find_handle (self, sc->handle);
      if (t && !t->preview && sc->state == lt::torrent_status::downloading && (t->done_notified || t->seed_done))
        {
          /* more is wanted again (files chosen): its finish is told again, its seeding limits apply again (the tick
           * would see it too, unless the rest came within one) */
          t->done_notified = t->seed_done = false;
          save (self, t);
        }
      if (t && !t->preview)
        emit (self, GT_EVENT_CHANGED, t->id);
      return;
    }
  if (auto *fr = lt::alert_cast<lt::fastresume_rejected_alert> (a))
    {
      g_message ("resume data rejected: %s", fr->message ().c_str ());
      return;
    }
  if (auto *lf = lt::alert_cast<lt::listen_failed_alert> (a))
    {
      g_message ("%s", lf->message ().c_str ());
      return;
    }
}

static void
pop_alerts (GtEngine *self)
{
  std::vector<lt::alert *> alerts;
  self->ses->pop_alerts (&alerts);
  for (lt::alert *a : alerts)
    handle_alert (self, a);
}

static gboolean
on_alert_fd (int fd, GIOCondition condition, gpointer data)
{
  GtEngine *self = (GtEngine *) data;
  char buf[64];
  while (read (fd, buf, sizeof buf) > 0)
    ;
  pop_alerts (self);
  return G_SOURCE_CONTINUE;
}

/* ---- the tick: seeding limits, saving ------------------------------------------------------------------------- */

static double
ratio_of (const lt::torrent_status &st)
{
  std::int64_t down = st.all_time_download > 0 ? st.all_time_download : st.total_done;
  return down > 0 ? (double) st.all_time_upload / (double) down : 0.0;
}

/* GETIT_DEBUG=1: each torrent's status and its peers' choking, every tick */
static std::string
fmt_peer_debug (const lt::peer_info &p)
{
  char buf[160];
  g_snprintf (buf, sizeof buf, " [%s %s%s%s%s q%d dl%d]", p.ip.address ().to_string ().c_str (),
              p.flags & lt::peer_info::interesting ? "I" : "i", p.flags & lt::peer_info::choked ? "C" : "c",
              p.flags & lt::peer_info::remote_interested ? "R" : "r", p.flags & lt::peer_info::remote_choked ? "K" : "k",
              p.download_queue_length, p.down_speed);
  return buf;
}

static gboolean
on_tick (gpointer data)
{
  GtEngine *self = (GtEngine *) data;
  bool save_now = ++self->ticks % SAVE_EVERY_TICKS == 0;
  for (auto &kv : self->tors)
    {
      Tor *t = &kv.second;
      if (t->preview && t->h.is_valid ())
        remember_peers (t);
      if (t->preview || !t->h.is_valid ())
        continue;
      lt::torrent_status st = t->h.status ({});
      bool running = !(st.flags & lt::torrent_flags::paused);
      if (st.errc && t->error_kind.empty ())
        t->error_kind = classify_error (st.errc);
      if (!st.is_finished && st.has_metadata && st.state == lt::torrent_status::downloading)
        {
          /* more is wanted again (files chosen): a finish to tell, limits to apply */
          if (t->done_notified || t->seed_done)
            {
              t->done_notified = t->seed_done = false;
              save (self, t);
            }
        }
      else if (st.is_finished && running && !t->seed_done && st.state != lt::torrent_status::checking_files)
        {
          const GtSettings *s = &self->settings;
          bool stop = !s->seed
                      || (s->ratio_limit > 0 && ratio_of (st) >= s->ratio_limit)
                      || (s->seed_minutes > 0 && st.seeding_duration.count () >= (std::int64_t) s->seed_minutes * 60);
          if (stop)
            {
              t->seed_done = true;
              t->h.unset_flags (lt::torrent_flags::auto_managed);
              t->h.pause ();
              save (self, t);
              emit (self, GT_EVENT_CHANGED, t->id);
            }
        }
      if (save_now && st.need_save_resume)
        save (self, t, true);
      if (self->debug)
        {
          std::vector<lt::peer_info> peers;
          t->h.get_peer_info (peers);
          std::string ps;
          for (const auto &p : peers)
            ps += fmt_peer_debug (p);
          g_message ("%s: state %d progress %.4f upload-mode %d paused %d auto %d seeds %d peers %d wanted %lld/%lld%s",
                     t->id.c_str (), (int) st.state, st.progress, !!(st.flags & lt::torrent_flags::upload_mode),
                     !running, !!(st.flags & lt::torrent_flags::auto_managed), st.num_seeds, st.num_peers,
                     (long long) st.total_wanted_done, (long long) st.total_wanted, ps.c_str ());
        }
    }
  return G_SOURCE_CONTINUE;
}

/* ---- making and freeing --------------------------------------------------------------------------------------- */

static bool
read_file (const std::string &path, std::vector<char> &out)
{
  g_autofree char *contents = NULL;
  gsize len = 0;
  if (!g_file_get_contents (path.c_str (), &contents, &len, NULL))
    return false;
  out.assign (contents, contents + len);
  return true;
}

static void
load_saved (GtEngine *self)
{
  std::string dir = self->dir + "/torrents";
  g_autoptr (GDir) d = g_dir_open (dir.c_str (), 0, NULL);
  const char *name;
  while (d && (name = g_dir_read_name (d)))
    {
      if (!g_str_has_suffix (name, ".resume"))
        continue;
      std::string path = dir + "/" + name;
      std::vector<char> buf;
      if (!read_file (path, buf))
        continue;
      lt::error_code ec;
      lt::bdecode_node node = lt::bdecode (buf, ec);
      if (ec)
        {
          g_warning ("%s: %s", path.c_str (), ec.message ().c_str ());
          continue;
        }
      lt::add_torrent_params atp = lt::read_resume_data (node, ec);
      if (ec)
        {
          g_warning ("%s: %s", path.c_str (), ec.message ().c_str ());
          continue;
        }
      Tor t;
      std::string id (node.dict_find_string_value ("getit-id"));
      t.id = id.empty () ? id_for (atp.info_hashes) : id;
      t.first_last = node.dict_find_int_value ("getit-first-last") != 0;
      t.seed_done = node.dict_find_int_value ("getit-seed-done") != 0;
      t.done_notified = node.dict_find_int_value ("getit-done-notified") != 0;
      t.moved = node.dict_find_int_value ("getit-moved") != 0;
      t.confirm_all = node.dict_find_int_value ("getit-confirm-all") != 0;
      if (!self->settings.pex)
        atp.flags |= lt::torrent_flags::disable_pex;
      atp.flags &= ~lt::torrent_flags::duplicate_is_error;
      t.h = self->ses->add_torrent (std::move (atp), ec);
      if (ec)
        {
          g_warning ("%s: %s", path.c_str (), ec.message ().c_str ());
          continue;
        }
      self->tors[t.id] = t;
    }
}

GtEngine *
gt_engine_new (const char *state_dir, const GtSettings *settings, GError **error)
{
  GtSettings defaults;
  if (!settings)
    {
      gt_settings_init_defaults (&defaults);
      settings = &defaults;
    }
  std::string dir (state_dir);
  std::string tdir = dir + "/torrents";
  if (g_mkdir_with_parents (tdir.c_str (), 0700) < 0)
    {
      int err = errno;
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (err), "%s: %s", tdir.c_str (), g_strerror (err));
      return nullptr;
    }

  GtEngine *self = new GtEngine ();
  self->dir = dir;
  keep_settings (self, settings);

  lt::session_params params;
  std::vector<char> state;
  if (read_file (dir + "/session.dat", state))
    {
      try
        {
          params = lt::read_session_params (state, lt::session_handle::save_dht_state);
        }
      catch (const std::exception &e)
        {
          g_message ("session.dat: %s", e.what ());
          params = lt::session_params ();
        }
    }
  params.settings = pack_for (&self->settings);
  /* plain reads and writes rather than libtorrent 2.0's default of memory-mapped files: a phone's memory is not filled
   * with the files' pages, and a full disk is an error the torrent shows (ENOSPC) rather than a SIGBUS */
  params.disk_io_constructor = lt::posix_disk_io_constructor;
  try
    {
      self->ses = new lt::session (std::move (params));
    }
  catch (const std::exception &e)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", e.what ());
      delete self;
      return nullptr;
    }

  if (!g_unix_open_pipe (self->pipe_fds, O_CLOEXEC | O_NONBLOCK, NULL))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "pipe: %s", g_strerror (errno));
      delete self->ses;
      delete self;
      return nullptr;
    }
  int wfd = self->pipe_fds[1];
  self->ses->set_alert_notify ([wfd] () {
    char c = 1;
    ssize_t r = write (wfd, &c, 1);
    (void) r;
  });
  self->fd_source = g_unix_fd_add (self->pipe_fds[0], G_IO_IN, on_alert_fd, self);
  self->tick_source = g_timeout_add_seconds (TICK_SECONDS, on_tick, self);
  load_saved (self);
  return self;
}

void
gt_engine_set_event_func (GtEngine *self, GtEngineEventFunc func, gpointer data)
{
  self->func = func;
  self->func_data = data;
}

void
gt_engine_save_all (GtEngine *self, int timeout_ms)
{
  for (auto &kv : self->tors)
    save (self, &kv.second);
  gint64 end = g_get_monotonic_time () + (gint64) timeout_ms * 1000;
  while (self->pending_saves > 0)
    {
      gint64 left = end - g_get_monotonic_time ();
      if (left <= 0)
        break;
      self->ses->wait_for_alert (lt::milliseconds (std::max<gint64> (1, left / 1000)));
      pop_alerts (self);
    }
  try
    {
      std::vector<char> buf = lt::write_session_params_buf (self->ses->session_state (lt::session_handle::save_dht_state),
                                                            lt::session_handle::save_dht_state);
      std::string path = self->dir + "/session.dat";
      g_file_set_contents_full (path.c_str (), buf.data (), (gssize) buf.size (), G_FILE_SET_CONTENTS_CONSISTENT,
                                0600, NULL);
    }
  catch (const std::exception &e)
    {
      g_message ("session.dat: %s", e.what ());
    }
}

void
gt_engine_free (GtEngine *self)
{
  if (!self)
    return;
  if (self->fd_source)
    g_source_remove (self->fd_source);
  if (self->tick_source)
    g_source_remove (self->tick_source);
  self->ses->set_alert_notify ([] () {});
  delete self->ses;
  if (self->pipe_fds[0] >= 0)
    close (self->pipe_fds[0]);
  if (self->pipe_fds[1] >= 0)
    close (self->pipe_fds[1]);
  delete self;
}

/* ---- adding --------------------------------------------------------------------------------------------------- */

GVariant *
gt_engine_inspect (GBytes *torrent, GError **error)
{
  gsize len = 0;
  const char *data = (const char *) g_bytes_get_data (torrent, &len);
  try
    {
      lt::load_torrent_limits limits;
      lt::add_torrent_params atp = lt::load_torrent_buffer (lt::span<const char> (data, (std::ptrdiff_t) len), limits);
      if (!atp.ti)
        throw std::runtime_error ("no metadata");
      std::vector<lt::announce_entry> extra;
      for (const auto &url : atp.trackers)
        extra.emplace_back (url);
      return g_variant_ref_sink (info_variant (*atp.ti, extra));
    }
  catch (const std::exception &e)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s", e.what ());
      return nullptr;
    }
}

static void
apply_add_options (GtEngine *self, lt::add_torrent_params &atp, GVariant *options)
{
  const char *path = NULL;
  if (options && g_variant_lookup (options, "save-path", "&s", &path) && *path)
    atp.save_path = path;
  else
    atp.save_path = default_save_path ();
  g_mkdir_with_parents (atp.save_path.c_str (), 0755);
  if (options_bool (options, "sequential", FALSE))
    atp.flags |= lt::torrent_flags::sequential_download;
  else
    atp.flags &= ~lt::torrent_flags::sequential_download;
  if (options_bool (options, "paused", FALSE))
    {
      atp.flags |= lt::torrent_flags::paused;
      atp.flags &= ~lt::torrent_flags::auto_managed;
    }
  else
    {
      atp.flags &= ~lt::torrent_flags::paused;
      atp.flags |= lt::torrent_flags::auto_managed;
    }
  if (!self->settings.pex)
    atp.flags |= lt::torrent_flags::disable_pex;
  atp.flags &= ~lt::torrent_flags::duplicate_is_error;
}

/* the wanted files (ab, one per file a user sees) as libtorrent's priorities, one per file pad files included */
static bool
wanted_priorities (GVariant *options, const lt::file_storage &fs, std::vector<lt::download_priority_t> &out)
{
  g_autoptr (GVariant) wanted = options ? g_variant_lookup_value (options, "wanted", G_VARIANT_TYPE ("ab")) : NULL;
  if (!wanted)
    return false;
  gsize n = 0;
  /* a GVariant's booleans are one byte each */
  const guint8 *w = (const guint8 *) g_variant_get_fixed_array (wanted, &n, sizeof (guint8));
  out.assign (fs.num_files (), lt::default_priority);
  gsize k = 0;
  for (lt::file_index_t i : fs.file_range ())
    {
      if (fs.file_flags (i) & lt::file_storage::flag_pad_file)
        continue;
      if (k < n && !w[k])
        out[static_cast<int> (i)] = lt::dont_download;
      k++;
    }
  return true;
}

static void
add_default_trackers (GtEngine *self, lt::add_torrent_params &atp, bool priv)
{
  if (priv)
    return;
  for (const auto &url : self->trackers)
    if (std::find (atp.trackers.begin (), atp.trackers.end (), url) == atp.trackers.end ())
      {
        atp.trackers.push_back (url);
        atp.tracker_tiers.resize (atp.trackers.size () - 1, 0);
        atp.tracker_tiers.push_back (100);
      }
}

static char *
finish_add (GtEngine *self, lt::add_torrent_params &&atp, Tor t, char **existing, GError **error)
{
  auto it = self->tors.find (t.id);
  if (it != self->tors.end () && it->second.h.is_valid ())
    {
      if (existing)
        *existing = g_strdup (t.id.c_str ());
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS, "The torrent is in the list already");
      return nullptr;
    }
  lt::error_code ec;
  t.h = self->ses->add_torrent (std::move (atp), ec);
  if (ec)
    {
      g_set_error (error, G_IO_ERROR, ec == lt::errors::duplicate_torrent ? G_IO_ERROR_EXISTS : G_IO_ERROR_FAILED, "%s",
                   ec.message ().c_str ());
      return nullptr;
    }
  if (self->settings.add_to_top && !t.preview)
    t.h.queue_position_top ();
  self->tors[t.id] = t;
  Tor *added = &self->tors[t.id];
  if (added->first_last)
    apply_first_last (added);
  if (!added->preview)
    {
      save (self, added);
      emit (self, GT_EVENT_ADDED, added->id);
    }
  return g_strdup (added->id.c_str ());
}

char *
gt_engine_add (GtEngine *self, GBytes *torrent, GVariant *options, char **existing, GError **error)
{
  gsize len = 0;
  const char *data = (const char *) g_bytes_get_data (torrent, &len);
  lt::add_torrent_params atp;
  try
    {
      atp = lt::load_torrent_buffer (lt::span<const char> (data, (std::ptrdiff_t) len), lt::load_torrent_limits ());
    }
  catch (const std::exception &e)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s", e.what ());
      return nullptr;
    }
  if (!atp.ti)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "No metadata");
      return nullptr;
    }
  Tor t;
  t.id = id_for (atp.ti->info_hashes ());
  t.first_last = options_bool (options, "first-last", FALSE);
  apply_add_options (self, atp, options);
  wanted_priorities (options, atp.ti->files (), atp.file_priorities);
  add_default_trackers (self, atp, atp.ti->priv ());
  if (options_bool (options, "seeding", FALSE))
    {
      /* a torrent Getit made of files it has: they are not checked again, and it is done */
      atp.flags |= lt::torrent_flags::seed_mode;
      t.done_notified = t.moved = true;
    }
  return finish_add (self, std::move (atp), t, existing, error);
}

char *
gt_engine_add_magnet (GtEngine *self, const char *uri, GVariant *options, gboolean preview, char **existing,
                      GError **error)
{
  lt::error_code ec;
  lt::add_torrent_params atp = lt::parse_magnet_uri (uri, ec);
  if (ec)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s", ec.message ().c_str ());
      return nullptr;
    }
  Tor t;
  t.id = id_for (atp.info_hashes);
  auto it = self->tors.find (t.id);
  if (it != self->tors.end () && it->second.h.is_valid ())
    {
      if (existing)
        *existing = g_strdup (t.id.c_str ());
      if (preview && it->second.preview)
        return g_strdup (t.id.c_str ());   /* the same magnet opened again while its page is open */
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS, "The torrent is in the list already");
      return nullptr;
    }
  apply_add_options (self, atp, options);
  add_default_trackers (self, atp, false);
  t.first_last = options_bool (options, "first-last", FALSE);
  if (preview)
    {
      t.preview = true;
      /* nothing is downloaded: every file is skipped when the metadata comes, until the add page says which */
      atp.flags |= lt::torrent_flags::default_dont_download;
      atp.flags &= ~(lt::torrent_flags::paused | lt::torrent_flags::auto_managed);
    }
  return finish_add (self, std::move (atp), t, existing, error);
}

gboolean
gt_engine_confirm (GtEngine *self, const char *id, GVariant *options, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  if (!t->preview)
    return TRUE;   /* confirmed already */
  auto ti = t->h.torrent_file ();
  if (ti)
    {
      /* the metadata came: the preview goes and a torrent with the options chosen takes its place, given the
       * preview's peers and trackers */
      lt::add_torrent_params atp;
      atp.ti = std::make_shared<lt::torrent_info> (*ti);
      for (const auto &ae : t->h.trackers ())
        {
          atp.trackers.push_back (ae.url);
          atp.tracker_tiers.push_back (ae.tier);
        }
      remember_peers (t);
      atp.peers = t->seen;
      apply_add_options (self, atp, options);
      wanted_priorities (options, ti->files (), atp.file_priorities);
      Tor next;
      next.id = t->id;
      next.first_last = options_bool (options, "first-last", FALSE);
      lt::torrent_handle old = t->h;
      self->tors.erase (t->id);
      self->ses->remove_torrent (old, lt::session::delete_partfile);
      g_autofree char *added = finish_add (self, std::move (atp), next, NULL, error);
      return added != NULL;
    }

  /* no metadata yet: the torrent goes on as it is, every file wanted once its metadata comes */
  const char *path = NULL;
  std::string save_path = default_save_path ();
  if (options && g_variant_lookup (options, "save-path", "&s", &path) && *path)
    save_path = path;
  g_mkdir_with_parents (save_path.c_str (), 0755);
  if (t->h.status (lt::torrent_handle::query_save_path).save_path != save_path)
    t->h.move_storage (save_path, lt::move_flags_t::dont_replace);
  t->confirm_all = true;
  if (options_bool (options, "sequential", FALSE))
    t->h.set_flags (lt::torrent_flags::sequential_download);
  t->first_last = options_bool (options, "first-last", FALSE);
  t->preview = false;
  if (options_bool (options, "paused", FALSE))
    {
      t->h.unset_flags (lt::torrent_flags::auto_managed);
      t->h.pause ();
    }
  else
    {
      t->h.set_flags (lt::torrent_flags::auto_managed);
      t->h.resume ();
    }
  if (self->settings.add_to_top)
    t->h.queue_position_top ();
  save (self, t);
  emit (self, GT_EVENT_ADDED, t->id);
  return TRUE;
}

gboolean
gt_engine_cancel (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  if (!t->preview)
    return TRUE;   /* added meanwhile: it stays */
  self->ses->remove_torrent (t->h, lt::session::delete_partfile);
  self->tors.erase (t->id);
  return TRUE;
}

GVariant *
gt_engine_info (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return nullptr;
  auto ti = t->h.torrent_file ();
  lt::torrent_status st = t->h.status (lt::torrent_handle::query_name);
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  if (ti)
    {
      g_autoptr (GVariant) info = g_variant_ref_sink (info_variant (*ti, t->h.trackers ()));
      GVariantIter iter;
      const char *key;
      GVariant *value;
      g_variant_iter_init (&iter, info);
      while (g_variant_iter_loop (&iter, "{&sv}", &key, &value))
        g_variant_builder_add (&b, "{sv}", key, value);
    }
  else
    {
      g_variant_builder_add (&b, "{sv}", "name", str_variant (st.name.empty () ? t->id : st.name));
      g_variant_builder_add (&b, "{sv}", "id", g_variant_new_string (t->id.c_str ()));
    }
  g_variant_builder_add (&b, "{sv}", "has-metadata", g_variant_new_boolean (ti != nullptr));
  g_variant_builder_add (&b, "{sv}", "peers", g_variant_new_int32 (st.num_peers));
  return g_variant_ref_sink (g_variant_builder_end (&b));
}

/* ---- the list ------------------------------------------------------------------------------------------------- */

static const char *
state_of (const Tor *t, const lt::torrent_status &st)
{
  if (st.errc || !t->error_kind.empty ())
    return "error";
  if (st.moving_storage)
    return "moving";
  if (st.state == lt::torrent_status::checking_files || st.state == lt::torrent_status::checking_resume_data)
    return "checking";
  if (st.flags & lt::torrent_flags::paused)
    {
      if (st.is_finished)
        return "finished";
      return (st.flags & lt::torrent_flags::auto_managed) ? "queued" : "paused";
    }
  if (st.state == lt::torrent_status::downloading_metadata)
    return "metadata";
  if (st.is_finished)
    return "seeding";
  return "downloading";
}

static void
add_summary (GVariantBuilder *b, const Tor *t, const lt::torrent_status &st)
{
  std::int64_t eta = -1;
  if (!st.is_finished && st.download_payload_rate > 0 && st.total_wanted > st.total_wanted_done)
    eta = (st.total_wanted - st.total_wanted_done) / st.download_payload_rate;
  std::string name = st.name.empty () ? t->id : st.name;
  double progress = st.total_wanted > 0 ? (double) st.total_wanted_done / (double) st.total_wanted
                                        : (st.has_metadata ? 1.0 : 0.0);
  if (st.state == lt::torrent_status::checking_files || st.state == lt::torrent_status::checking_resume_data)
    progress = st.progress;
  std::string error = st.errc ? st.errc.message () : t->error_message;
  const char *kind = !t->error_kind.empty () ? t->error_kind.c_str () : (st.errc ? classify_error (st.errc) : "");
  auto ti = st.torrent_file.lock ();

  g_variant_builder_add (b, "{sv}", "id", g_variant_new_string (t->id.c_str ()));
  g_variant_builder_add (b, "{sv}", "name", str_variant (name));
  g_variant_builder_add (b, "{sv}", "state", g_variant_new_string (state_of (t, st)));
  g_variant_builder_add (b, "{sv}", "progress", g_variant_new_double (progress));
  g_variant_builder_add (b, "{sv}", "size", g_variant_new_uint64 (st.total_wanted));
  g_variant_builder_add (b, "{sv}", "done", g_variant_new_uint64 (st.total_wanted_done));
  g_variant_builder_add (b, "{sv}", "total", g_variant_new_uint64 (ti ? ti->total_size () : st.total));
  g_variant_builder_add (b, "{sv}", "down", g_variant_new_uint32 (st.download_payload_rate));
  g_variant_builder_add (b, "{sv}", "up", g_variant_new_uint32 (st.upload_payload_rate));
  g_variant_builder_add (b, "{sv}", "eta", g_variant_new_int64 (eta));
  g_variant_builder_add (b, "{sv}", "seeds", g_variant_new_int32 (st.num_seeds));
  g_variant_builder_add (b, "{sv}", "peers", g_variant_new_int32 (st.num_peers - st.num_seeds));
  g_variant_builder_add (b, "{sv}", "seeds-total", g_variant_new_int32 (std::max (st.num_complete, st.list_seeds)));
  g_variant_builder_add (b, "{sv}", "peers-total",
                         g_variant_new_int32 (std::max (st.num_incomplete, st.list_peers - st.list_seeds)));
  g_variant_builder_add (b, "{sv}", "added", g_variant_new_int64 (st.added_time));
  g_variant_builder_add (b, "{sv}", "completed", g_variant_new_int64 (st.completed_time));
  g_variant_builder_add (b, "{sv}", "ratio", g_variant_new_double (ratio_of (st)));
  g_variant_builder_add (b, "{sv}", "uploaded", g_variant_new_uint64 (st.all_time_upload));
  g_variant_builder_add (b, "{sv}", "downloaded", g_variant_new_uint64 (st.all_time_download));
  g_variant_builder_add (b, "{sv}", "queue", g_variant_new_int32 (static_cast<int> (st.queue_position)));
  g_variant_builder_add (b, "{sv}", "error", str_variant (error));
  g_variant_builder_add (b, "{sv}", "error-kind", g_variant_new_string (kind));
  g_variant_builder_add (b, "{sv}", "save-path", str_variant (st.save_path));
  g_variant_builder_add (b, "{sv}", "has-metadata", g_variant_new_boolean (st.has_metadata));
  g_variant_builder_add (b, "{sv}", "sequential",
                         g_variant_new_boolean (bool (st.flags & lt::torrent_flags::sequential_download)));
  g_variant_builder_add (b, "{sv}", "private", g_variant_new_boolean (ti && ti->priv ()));
}

GVariant *
gt_engine_list (GtEngine *self)
{
  std::vector<std::pair<std::int64_t, std::string>> order;
  std::map<std::string, lt::torrent_status> statuses;
  for (auto &kv : self->tors)
    {
      if (kv.second.preview || !kv.second.h.is_valid ())
        continue;
      lt::torrent_status st = kv.second.h.status (lt::torrent_handle::query_name | lt::torrent_handle::query_save_path
                                                  | lt::torrent_handle::query_torrent_file);
      order.emplace_back (st.added_time, kv.first);
      statuses[kv.first] = st;
    }
  std::sort (order.begin (), order.end ());
  GVariantBuilder list;
  g_variant_builder_init (&list, G_VARIANT_TYPE ("aa{sv}"));
  for (auto &o : order)
    {
      GVariantBuilder b;
      g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
      add_summary (&b, &self->tors[o.second], statuses[o.second]);
      g_variant_builder_add_value (&list, g_variant_builder_end (&b));
    }
  return g_variant_ref_sink (g_variant_builder_end (&list));
}

GVariant *
gt_engine_totals (GtEngine *self)
{
  guint32 down = 0, up = 0;
  guint64 downloaded = 0, uploaded = 0;
  int count = 0, nfinished = 0, active = 0, downloading = 0;
  bool incoming = false;
  for (auto &kv : self->tors)
    {
      if (kv.second.preview || !kv.second.h.is_valid ())
        continue;
      lt::torrent_status st = kv.second.h.status ({});
      count++;
      down += st.download_payload_rate;
      up += st.upload_payload_rate;
      downloaded += st.total_payload_download;
      uploaded += st.total_payload_upload;
      incoming = incoming || st.has_incoming;
      if (st.is_finished)
        nfinished++;
      if (!(st.flags & lt::torrent_flags::paused))
        {
          active++;
          if (!st.is_finished)
            downloading++;
        }
    }
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&b, "{sv}", "down", g_variant_new_uint32 (down));
  g_variant_builder_add (&b, "{sv}", "up", g_variant_new_uint32 (up));
  g_variant_builder_add (&b, "{sv}", "downloaded", g_variant_new_uint64 (downloaded));
  g_variant_builder_add (&b, "{sv}", "uploaded", g_variant_new_uint64 (uploaded));
  g_variant_builder_add (&b, "{sv}", "count", g_variant_new_int32 (count));
  g_variant_builder_add (&b, "{sv}", "finished", g_variant_new_int32 (nfinished));
  g_variant_builder_add (&b, "{sv}", "active", g_variant_new_int32 (active));
  g_variant_builder_add (&b, "{sv}", "downloading", g_variant_new_int32 (downloading));
  g_variant_builder_add (&b, "{sv}", "port", g_variant_new_int32 (self->ses->listen_port ()));
  g_variant_builder_add (&b, "{sv}", "incoming", g_variant_new_boolean (incoming));
  g_variant_builder_add (&b, "{sv}", "dht", g_variant_new_boolean (self->ses->is_dht_running ()));
  g_variant_builder_add (&b, "{sv}", "paused", g_variant_new_boolean (self->session_paused));
  return g_variant_ref_sink (g_variant_builder_end (&b));
}

GVariant *
gt_engine_details (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return nullptr;
  lt::torrent_status st = t->h.status (lt::torrent_handle::query_name | lt::torrent_handle::query_save_path
                                       | lt::torrent_handle::query_torrent_file
                                       | lt::torrent_handle::query_distributed_copies);
  auto ti = st.torrent_file.lock ();
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
  add_summary (&b, t, st);
  g_variant_builder_add (&b, "{sv}", "comment", str_variant (ti ? ti->comment () : std::string ()));
  g_variant_builder_add (&b, "{sv}", "creator", str_variant (ti ? ti->creator () : std::string ()));
  g_variant_builder_add (&b, "{sv}", "created", g_variant_new_int64 (ti ? ti->creation_date () : 0));
  g_variant_builder_add (&b, "{sv}", "pieces", g_variant_new_int32 (ti ? ti->num_pieces () : 0));
  g_variant_builder_add (&b, "{sv}", "piece-length", g_variant_new_int32 (ti ? ti->piece_length () : 0));
  g_variant_builder_add (&b, "{sv}", "have-pieces", g_variant_new_int32 (st.num_pieces));
  g_variant_builder_add (&b, "{sv}", "v1", g_variant_new_string (v1_hex (st.info_hashes).c_str ()));
  g_variant_builder_add (&b, "{sv}", "v2", g_variant_new_string (v2_hex (st.info_hashes).c_str ()));
  g_variant_builder_add (&b, "{sv}", "files",
                         g_variant_new_int32 (ti ? (int) real_files (ti->files ()).size () : 0));
  g_variant_builder_add (&b, "{sv}", "availability", g_variant_new_double (st.distributed_copies));
  g_variant_builder_add (&b, "{sv}", "active", g_variant_new_int64 (st.active_duration.count ()));
  g_variant_builder_add (&b, "{sv}", "seeding", g_variant_new_int64 (st.seeding_duration.count ()));
  g_variant_builder_add (&b, "{sv}", "wasted",
                         g_variant_new_uint64 (st.total_failed_bytes + st.total_redundant_bytes));
  g_variant_builder_add (&b, "{sv}", "last-complete", g_variant_new_int64 (st.last_seen_complete));
  g_variant_builder_add (&b, "{sv}", "first-last", g_variant_new_boolean (t->first_last));
  g_variant_builder_add (&b, "{sv}", "down-limit", g_variant_new_int32 (t->h.download_limit ()));
  g_variant_builder_add (&b, "{sv}", "up-limit", g_variant_new_int32 (t->h.upload_limit ()));
  g_variant_builder_add (&b, "{sv}", "magnet", str_variant (lt::make_magnet_uri (t->h)));
  g_variant_builder_add (&b, "{sv}", "connections", g_variant_new_int32 (st.num_connections));
  g_variant_builder_add (&b, "{sv}", "current-tracker", str_variant (st.current_tracker));
  return g_variant_ref_sink (g_variant_builder_end (&b));
}

GVariant *
gt_engine_files (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return nullptr;
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a(sttib)"));
  auto ti = t->h.torrent_file ();
  if (ti)
    {
      const lt::file_storage &fs = ti->files ();
      std::vector<std::int64_t> progress = t->h.file_progress ();
      std::vector<lt::download_priority_t> prios = t->h.get_file_priorities ();
      for (lt::file_index_t i : real_files (fs))
        {
          int k = static_cast<int> (i);
          std::int64_t done = k < (int) progress.size () ? progress[k] : 0;
          int prio = k < (int) prios.size () ? static_cast<int> (static_cast<std::uint8_t> (prios[k])) : PRIO_NORMAL;
          std::string path = fs.file_path (i);
          g_autofree char *valid = g_utf8_make_valid (path.c_str (), -1);
          g_variant_builder_add (&b, "(sttib)", valid, (guint64) fs.file_size (i), (guint64) done, prio,
                                 (gboolean) (done == fs.file_size (i)));
        }
    }
  return g_variant_ref_sink (g_variant_builder_end (&b));
}

GVariant *
gt_engine_trackers (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return nullptr;
  GVariantBuilder list;
  g_variant_builder_init (&list, G_VARIANT_TYPE ("aa{sv}"));
  auto now = lt::clock_type::now ();
  for (const lt::announce_entry &ae : t->h.trackers ())
    {
      const char *status = "waiting";
      std::string message;
      int seeds = -1, peers = -1, downloaded = -1;
      std::int64_t next = -1;
      bool working = false, updating = false, failed = false;
      for (const auto &ep : ae.endpoints)
        for (const auto &ih : ep.info_hashes)
          {
            if (ih.updating)
              updating = true;
            if (ih.start_sent && ih.fails == 0)
              working = true;
            if (ih.fails > 0)
              {
                failed = true;
                if (message.empty ())
                  message = ih.last_error ? ih.last_error.message () : ih.message;
              }
            else if (!ih.message.empty () && message.empty ())
              message = ih.message;
            seeds = std::max (seeds, ih.scrape_complete);
            peers = std::max (peers, ih.scrape_incomplete);
            downloaded = std::max (downloaded, ih.scrape_downloaded);
            if (ih.next_announce > now)
              {
                std::int64_t s = std::chrono::duration_cast<std::chrono::seconds> (ih.next_announce - now).count ();
                if (next < 0 || s < next)
                  next = s;
              }
          }
      if (updating)
        status = "updating";
      else if (working)
        status = "working";
      else if (failed)
        status = "error";
      GVariantBuilder b;
      g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
      g_variant_builder_add (&b, "{sv}", "url", str_variant (ae.url));
      g_variant_builder_add (&b, "{sv}", "tier", g_variant_new_int32 (ae.tier));
      g_variant_builder_add (&b, "{sv}", "status", g_variant_new_string (status));
      g_variant_builder_add (&b, "{sv}", "message", str_variant (message));
      g_variant_builder_add (&b, "{sv}", "seeds", g_variant_new_int32 (seeds));
      g_variant_builder_add (&b, "{sv}", "peers", g_variant_new_int32 (peers));
      g_variant_builder_add (&b, "{sv}", "downloaded", g_variant_new_int32 (downloaded));
      g_variant_builder_add (&b, "{sv}", "next", g_variant_new_int64 (next));
      g_variant_builder_add_value (&list, g_variant_builder_end (&b));
    }
  return g_variant_ref_sink (g_variant_builder_end (&list));
}

GVariant *
gt_engine_peers (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return nullptr;
  std::vector<lt::peer_info> peers;
  t->h.get_peer_info (peers);
  GVariantBuilder list;
  g_variant_builder_init (&list, G_VARIANT_TYPE ("aa{sv}"));
  for (const lt::peer_info &p : peers)
    {
      if (p.flags & (lt::peer_info::handshake | lt::peer_info::connecting))
        continue;
      std::string ip = p.ip.address ().to_string ();
      std::string address = p.ip.address ().is_v6 () ? "[" + ip + "]:" + std::to_string (p.ip.port ())
                                                     : ip + ":" + std::to_string (p.ip.port ());
      const char *source = (p.source & lt::peer_info::incoming) ? "incoming"
                         : (p.source & lt::peer_info::tracker) ? "tracker"
                         : (p.source & lt::peer_info::dht) ? "dht"
                         : (p.source & lt::peer_info::pex) ? "pex"
                         : (p.source & lt::peer_info::lsd) ? "lsd" : "";
      GVariantBuilder b;
      g_variant_builder_init (&b, G_VARIANT_TYPE_VARDICT);
      g_variant_builder_add (&b, "{sv}", "address", g_variant_new_string (address.c_str ()));
      g_variant_builder_add (&b, "{sv}", "client", str_variant (p.client));
      g_variant_builder_add (&b, "{sv}", "down", g_variant_new_uint32 (std::max (0, p.payload_down_speed)));
      g_variant_builder_add (&b, "{sv}", "up", g_variant_new_uint32 (std::max (0, p.payload_up_speed)));
      g_variant_builder_add (&b, "{sv}", "progress", g_variant_new_double (p.progress));
      g_variant_builder_add (&b, "{sv}", "downloaded", g_variant_new_uint64 (p.total_download));
      g_variant_builder_add (&b, "{sv}", "uploaded", g_variant_new_uint64 (p.total_upload));
      g_variant_builder_add (&b, "{sv}", "seed", g_variant_new_boolean (bool (p.flags & lt::peer_info::seed)));
      g_variant_builder_add (&b, "{sv}", "encrypted",
                             g_variant_new_boolean (bool (p.flags & (lt::peer_info::rc4_encrypted
                                                                     | lt::peer_info::plaintext_encrypted))));
      g_variant_builder_add (&b, "{sv}", "utp", g_variant_new_boolean (bool (p.flags & lt::peer_info::utp_socket)));
      g_variant_builder_add (&b, "{sv}", "incoming",
                             g_variant_new_boolean (!(p.flags & lt::peer_info::outgoing_connection)));
      g_variant_builder_add (&b, "{sv}", "source", g_variant_new_string (source));
      g_variant_builder_add_value (&list, g_variant_builder_end (&b));
    }
  return g_variant_ref_sink (g_variant_builder_end (&list));
}

GBytes *
gt_engine_pieces (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return nullptr;
  lt::torrent_status st = t->h.status (lt::torrent_handle::query_pieces);
  int n = st.pieces.size ();
  std::vector<guint8> out (n, 0);
  for (int i = 0; i < n; i++)
    if (st.pieces.get_bit (lt::piece_index_t (i)))
      out[i] = 2;
  for (const auto &pp : t->h.get_download_queue ())
    {
      int i = static_cast<int> (pp.piece_index);
      if (i >= 0 && i < n && out[i] == 0)
        out[i] = 1;
    }
  return g_bytes_new (out.data (), out.size ());
}

char *
gt_engine_magnet (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  return t ? g_strdup (lt::make_magnet_uri (t->h).c_str ()) : nullptr;
}

char *
gt_engine_data_path (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return nullptr;
  lt::torrent_status st = t->h.status (lt::torrent_handle::query_name | lt::torrent_handle::query_save_path);
  return g_build_filename (st.save_path.c_str (), st.name.c_str (), NULL);
}

/* ---- acting --------------------------------------------------------------------------------------------------- */

gboolean
gt_engine_pause (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  t->h.unset_flags (lt::torrent_flags::auto_managed);
  t->h.pause ();
  save (self, t);
  emit (self, GT_EVENT_CHANGED, t->id);
  return TRUE;
}

gboolean
gt_engine_resume (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  if (!t->error_kind.empty () || t->h.status ({}).errc)
    {
      /* a disk error leaves the torrent stopped, or only uploading: both go */
      t->h.clear_error ();
      t->h.unset_flags (lt::torrent_flags::upload_mode);
      t->error_kind.clear ();
      t->error_message.clear ();
      t->cleared = lt::clock_type::now ();
    }
  t->h.set_flags (lt::torrent_flags::auto_managed);
  t->h.resume ();
  save (self, t);
  emit (self, GT_EVENT_CHANGED, t->id);
  return TRUE;
}

void
gt_engine_pause_all (GtEngine *self)
{
  for (auto &kv : self->tors)
    if (!kv.second.preview && kv.second.h.is_valid ())
      gt_engine_pause (self, kv.first.c_str (), NULL);
}

void
gt_engine_resume_all (GtEngine *self)
{
  for (auto &kv : self->tors)
    if (!kv.second.preview && kv.second.h.is_valid ())
      gt_engine_resume (self, kv.first.c_str (), NULL);
}

gboolean
gt_engine_remove (GtEngine *self, const char *id, gboolean with_data, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  std::string tid = t->id;
  self->ses->remove_torrent (t->h, with_data ? lt::session::delete_files : lt::remove_flags_t {});
  g_unlink (resume_path (self, tid).c_str ());
  bool preview = t->preview;
  self->tors.erase (tid);
  if (!preview)
    emit (self, GT_EVENT_REMOVED, tid);
  return TRUE;
}

gboolean
gt_engine_recheck (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  t->h.clear_error ();
  t->h.unset_flags (lt::torrent_flags::upload_mode);
  t->error_kind.clear ();
  t->error_message.clear ();
  t->cleared = lt::clock_type::now ();
  t->h.force_recheck ();
  return TRUE;
}

gboolean
gt_engine_reannounce (GtEngine *self, const char *id, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  t->h.force_reannounce (0, -1, lt::torrent_handle::ignore_min_interval);
  if (self->settings.dht)
    t->h.force_dht_announce ();
  return TRUE;
}

gboolean
gt_engine_set_priorities (GtEngine *self, const char *id, GVariant *priorities, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  auto ti = t->h.torrent_file ();
  if (!ti)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_INITIALIZED, "No metadata yet");
      return FALSE;
    }
  const lt::file_storage &fs = ti->files ();
  std::vector<lt::download_priority_t> prios = t->h.get_file_priorities ();
  prios.resize (fs.num_files (), lt::default_priority);
  gsize n = 0;
  const gint32 *p = (const gint32 *) g_variant_get_fixed_array (priorities, &n, sizeof (gint32));
  gsize k = 0;
  for (lt::file_index_t i : fs.file_range ())
    {
      if (fs.file_flags (i) & lt::file_storage::flag_pad_file)
        continue;
      if (k < n)
        prios[static_cast<int> (i)] = lt::download_priority_t (static_cast<std::uint8_t> (CLAMP (p[k], PRIO_SKIP, PRIO_TOP)));
      k++;
    }
  t->h.prioritize_files (prios);
  if (t->first_last)
    apply_first_last (t);
  save (self, t);
  return TRUE;
}

gboolean
gt_engine_set_sequential (GtEngine *self, const char *id, gboolean on, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  if (on)
    t->h.set_flags (lt::torrent_flags::sequential_download);
  else
    t->h.unset_flags (lt::torrent_flags::sequential_download);
  save (self, t);
  return TRUE;
}

gboolean
gt_engine_set_first_last (GtEngine *self, const char *id, gboolean on, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  t->first_last = on;
  apply_first_last (t);
  save (self, t);
  return TRUE;
}

gboolean
gt_engine_set_limits (GtEngine *self, const char *id, int down, int up, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  t->h.set_download_limit (down > 0 ? down : -1);
  t->h.set_upload_limit (up > 0 ? up : -1);
  save (self, t);
  return TRUE;
}

gboolean
gt_engine_move (GtEngine *self, const char *id, const char *path, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  if (g_mkdir_with_parents (path, 0755) < 0)
    {
      int err = errno;
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (err), "%s: %s", path, g_strerror (err));
      return FALSE;
    }
  t->h.move_storage (path, lt::move_flags_t::dont_replace);
  return TRUE;
}

gboolean
gt_engine_add_trackers (GtEngine *self, const char *id, const char *const *urls, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  int tier = 0;
  for (const auto &ae : t->h.trackers ())
    tier = std::max (tier, ae.tier + 1);
  for (int i = 0; urls && urls[i]; i++)
    {
      g_autofree char *url = g_strstrip (g_strdup (urls[i]));
      if (!*url)
        continue;
      if (!g_str_has_prefix (url, "http://") && !g_str_has_prefix (url, "https://") && !g_str_has_prefix (url, "udp://"))
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Not a tracker address: %s", url);
          return FALSE;
        }
      lt::announce_entry ae (url);
      ae.tier = (std::uint8_t) std::min (tier, 255);
      t->h.add_tracker (ae);
    }
  t->h.force_reannounce ();
  save (self, t);
  return TRUE;
}

gboolean
gt_engine_remove_trackers (GtEngine *self, const char *id, const char *const *urls, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  std::vector<lt::announce_entry> keep;
  for (const auto &ae : t->h.trackers ())
    if (!urls || !g_strv_contains (urls, ae.url.c_str ()))
      keep.push_back (ae);
  t->h.replace_trackers (keep);
  save (self, t);
  return TRUE;
}

gboolean
gt_engine_add_peer (GtEngine *self, const char *id, const char *address, GError **error)
{
  Tor *t = find (self, id, error);
  if (!t)
    return FALSE;
  g_autoptr (GSocketConnectable) parsed = g_network_address_parse (address, 0, error);
  if (!parsed)
    return FALSE;
  const char *host = g_network_address_get_hostname (G_NETWORK_ADDRESS (parsed));
  guint16 port = g_network_address_get_port (G_NETWORK_ADDRESS (parsed));
  lt::error_code ec;
  lt::address ip = lt::make_address (host, ec);
  if (ec || port == 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Not an IP address and port: %s", address);
      return FALSE;
    }
  t->h.connect_peer (lt::tcp::endpoint (ip, port));
  return TRUE;
}

void
gt_engine_set_session_paused (GtEngine *self, gboolean paused)
{
  if (self->session_paused == bool (paused))
    return;
  self->session_paused = paused;
  if (paused)
    self->ses->pause ();
  else
    self->ses->resume ();
}

static bool
is_active (const Tor &t, bool downloading_only)
{
  if (t.preview || !t.h.is_valid () || !t.error_kind.empty ())
    return false;
  lt::torrent_status st = t.h.status ({});
  bool running = !(st.flags & lt::torrent_flags::paused) || (st.flags & lt::torrent_flags::auto_managed);
  if (!running)
    return false;
  return downloading_only ? !st.is_finished : true;
}

gboolean
gt_engine_has_active (GtEngine *self)
{
  for (auto &kv : self->tors)
    if (is_active (kv.second, false))
      return TRUE;
  return FALSE;
}

gboolean
gt_engine_has_downloading (GtEngine *self)
{
  for (auto &kv : self->tors)
    if (is_active (kv.second, true))
      return TRUE;
  return FALSE;
}

gboolean
gt_engine_state_has_active (const char *state_dir)
{
  g_autofree char *dir = g_build_filename (state_dir, "torrents", NULL);
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;
  while (d && (name = g_dir_read_name (d)))
    {
      if (!g_str_has_suffix (name, ".resume"))
        continue;
      g_autofree char *path = g_build_filename (dir, name, NULL);
      std::vector<char> buf;
      if (!read_file (path, buf))
        continue;
      lt::error_code ec;
      lt::bdecode_node node = lt::bdecode (buf, ec);
      if (ec || node.type () != lt::bdecode_node::dict_t)
        continue;
      if (node.dict_find_int_value ("paused", 0) == 0 || node.dict_find_int_value ("auto_managed", 0) != 0)
        return TRUE;
    }
  return FALSE;
}

/* ---- making a .torrent ---------------------------------------------------------------------------------------- */

namespace {
struct Cancelled : std::exception {};
}

GBytes *
gt_engine_create_torrent (const char *path, GVariant *options, GtCreateProgress progress, gpointer data,
                          GCancellable *cancellable, GError **error)
{
  try
    {
      g_autofree char *abs = g_canonicalize_filename (path, NULL);
      lt::file_storage fs;
      /* hidden files and folders (.git, .DS_Store) stay out, as they do in most clients */
      lt::add_files (fs, abs, [] (std::string const &p) {
        g_autofree char *base = g_path_get_basename (p.c_str ());
        return base[0] != '.';
      }, {});
      if (fs.num_files () == 0)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Nothing to share in %s", abs);
          return nullptr;
        }
      const char *kind = "hybrid";
      int piece_length = 0;
      if (options)
        {
          g_variant_lookup (options, "kind", "&s", &kind);
          g_variant_lookup (options, "piece-length", "i", &piece_length);
        }
      lt::create_flags_t flags = {};
      if (g_str_equal (kind, "v1"))
        flags = lt::create_torrent::v1_only;
      else if (g_str_equal (kind, "v2"))
        flags = lt::create_torrent::v2_only;
      lt::create_torrent ct (fs, piece_length, flags);
      g_autofree const char **trackers = NULL, **seeds = NULL;
      const char *comment = NULL;
      gboolean priv = FALSE;
      if (options)
        {
          g_variant_lookup (options, "trackers", "^a&s", &trackers);
          g_variant_lookup (options, "web-seeds", "^a&s", &seeds);
          g_variant_lookup (options, "comment", "&s", &comment);
          g_variant_lookup (options, "private", "b", &priv);
        }
      for (int i = 0; trackers && trackers[i]; i++)
        if (*trackers[i])
          ct.add_tracker (trackers[i], i);
      for (int i = 0; seeds && seeds[i]; i++)
        if (*seeds[i])
          ct.add_url_seed (seeds[i]);
      if (comment && *comment)
        ct.set_comment (comment);
      ct.set_creator ("Getit");
      ct.set_priv (priv);
      int n = ct.num_pieces ();
      int done = 0;
      g_autofree char *parent = g_path_get_dirname (abs);
      lt::error_code ec;
      lt::set_piece_hashes (ct, parent, [&] (lt::piece_index_t) {
        done++;
        if (g_cancellable_is_cancelled (cancellable))
          throw Cancelled ();
        if (progress && (done % 16 == 0 || done == n))
          progress ((double) done / (double) MAX (n, 1), data);
      }, ec);
      if (ec)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", ec.message ().c_str ());
          return nullptr;
        }
      std::vector<char> buf;
      lt::bencode (std::back_inserter (buf), ct.generate ());
      return g_bytes_new (buf.data (), buf.size ());
    }
  catch (const Cancelled &)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
      return nullptr;
    }
  catch (const std::exception &e)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", e.what ());
      return nullptr;
    }
}
