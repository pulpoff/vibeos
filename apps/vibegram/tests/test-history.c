/* The local history (vg-history.c): messages noted as TDLib tells of them, kept when deleted for good, their earlier
 * texts kept when edited; read back, counted, cleared; nothing kept while keeping is off, nor of what is meant to go
 * (self-destructing, auto-deleted); the file the user's alone. */
#include "vg-history.h"

#include <glib/gstdio.h>
#include <sys/stat.h>

static VgEvent *
event (const char *json)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) error = NULL;

  g_assert_true (json_parser_load_from_data (parser, json, -1, &error));
  return vg_event_new_from_json (json_parser_get_root (parser));
}

static void
feed (VgHistory *history, const char *json)
{
  VgEvent *e = event (json);

  vg_history_hook (e, history);
  vg_event_free (e);
}

static char *
text_message (gint64 chat, gint64 id, const char *text)
{
  return g_strdup_printf ("{\"@type\":\"updateNewMessage\",\"message\":{\"@type\":\"message\",\"id\":%" G_GINT64_FORMAT
                          ",\"sender_id\":{\"@type\":\"messageSenderUser\",\"user_id\":42},\"chat_id\":%"
                          G_GINT64_FORMAT ",\"date\":%" G_GINT64_FORMAT ",\"content\":{\"@type\":\"messageText\","
                          "\"text\":{\"@type\":\"formattedText\",\"text\":\"%s\",\"entities\":[]}}}}",
                          id, chat, g_get_real_time () / G_USEC_PER_SEC, text);
}

/* a message meant to go: `ttl` "self_destruct_type" (a timer or once viewed) or "auto_delete_in" (the chat's timer) */
static char *
ephemeral_message (gint64 chat, gint64 id, const char *ttl)
{
  const char *what = g_str_equal (ttl, "self_destruct_type")
                     ? "\"self_destruct_type\":{\"@type\":\"messageSelfDestructTypeImmediately\"}"
                     : "\"auto_delete_in\":86400.0";
  return g_strdup_printf ("{\"@type\":\"updateNewMessage\",\"message\":{\"@type\":\"message\",\"id\":%" G_GINT64_FORMAT
                          ",\"sender_id\":{\"@type\":\"messageSenderUser\",\"user_id\":42},\"chat_id\":%"
                          G_GINT64_FORMAT ",\"date\":%" G_GINT64_FORMAT ",%s,\"content\":{\"@type\":\"messageText\","
                          "\"text\":{\"@type\":\"formattedText\",\"text\":\"gone soon\",\"entities\":[]}}}}",
                          id, chat, g_get_real_time () / G_USEC_PER_SEC, what);
}

static char *
edit (gint64 chat, gint64 id, const char *text)
{
  return g_strdup_printf ("{\"@type\":\"updateMessageContent\",\"chat_id\":%" G_GINT64_FORMAT ",\"message_id\":%"
                          G_GINT64_FORMAT ",\"new_content\":{\"@type\":\"messageText\",\"text\":{\"@type\":"
                          "\"formattedText\",\"text\":\"%s\",\"entities\":[]}}}", chat, id, text);
}

static char *
delete (gint64 chat, gint64 id, gboolean permanent)
{
  return g_strdup_printf ("{\"@type\":\"updateDeleteMessages\",\"chat_id\":%" G_GINT64_FORMAT ",\"message_ids\":[%"
                          G_GINT64_FORMAT "],\"is_permanent\":%s,\"from_cache\":%s}", chat, id,
                          permanent ? "true" : "false", permanent ? "false" : "true");
}

#define FEED(h, call) G_STMT_START { g_autofree char *j_ = call; feed (h, j_); } G_STMT_END

static void
test_keep (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *dir = g_dir_make_tmp ("vg-history-XXXXXX", &error);
  g_autofree char *path = g_build_filename (dir, "history.sqlite", NULL);
  VgHistory *history = vg_history_open (path, &error);
  gint64 a = 1 << 20, b = 2 << 20, c = 3 << 20, ids[] = { a, b, c };
  GPtrArray *kept;
  GArray *edits;
  GHashTable *counts;
  GStatBuf st;

  g_assert_no_error (error);
  g_assert_nonnull (history);
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);
  vg_history_set_keep (history, TRUE, TRUE);

  FEED (history, text_message (-1005, a, "first"));
  FEED (history, text_message (-1005, b, "second"));
  FEED (history, text_message (-1005, c, "third"));
  FEED (history, edit (-1005, a, "first, edited"));
  FEED (history, edit (-1005, a, "first, edited again"));
  /* gone from the cache only: nothing kept */
  FEED (history, delete (-1005, c, FALSE));
  /* deleted for good */
  FEED (history, delete (-1005, a, TRUE));

  kept = vg_history_deleted_in (history, -1005, 0, 0);
  g_assert_cmpuint (kept->len, ==, 1);
  g_assert_cmpint (((VgMessage *) kept->pdata[0])->id, ==, a);
  g_assert_true (((VgMessage *) kept->pdata[0])->deleted);
  g_assert_cmpstr (((VgMessage *) kept->pdata[0])->text.text, ==, "first, edited again");
  g_assert_cmpint (((VgMessage *) kept->pdata[0])->sender_id, ==, 42);
  g_ptr_array_unref (kept);
  /* out of the range asked for */
  kept = vg_history_deleted_in (history, -1005, b, 0);
  g_assert_cmpuint (kept->len, ==, 0);
  g_ptr_array_unref (kept);

  edits = vg_history_edits (history, -1005, a);
  g_assert_cmpuint (edits->len, ==, 2);
  /* newest first */
  g_assert_cmpstr (g_array_index (edits, VgEdit, 0).text, ==, "first, edited");
  g_assert_cmpstr (g_array_index (edits, VgEdit, 1).text, ==, "first");
  g_array_unref (edits);
  counts = vg_history_edit_counts (history, -1005, ids, 3);
  g_assert_cmpint (GPOINTER_TO_INT (g_hash_table_lookup (counts, &a)), ==, 2);
  g_assert_false (g_hash_table_contains (counts, &b));
  g_hash_table_unref (counts);
  g_assert_cmpuint (vg_history_count_deleted (history), ==, 1);

  /* what is meant to go is never kept: neither its earlier text nor itself once deleted */
  {
    gint64 d = 4 << 20, e = 5 << 20;
    GArray *none;

    FEED (history, ephemeral_message (-1005, d, "self_destruct_type"));
    FEED (history, ephemeral_message (-1005, e, "auto_delete_in"));
    FEED (history, edit (-1005, e, "gone soon, edited"));
    FEED (history, delete (-1005, d, TRUE));
    FEED (history, delete (-1005, e, TRUE));
    g_assert_cmpuint (vg_history_count_deleted (history), ==, 1);
    none = vg_history_edits (history, -1005, e);
    g_assert_cmpuint (none->len, ==, 0);
    g_array_unref (none);
  }

  /* keeping off: a deletion keeps nothing */
  vg_history_set_keep (history, FALSE, FALSE);
  FEED (history, delete (-1005, b, TRUE));
  g_assert_cmpuint (vg_history_count_deleted (history), ==, 1);

  /* kept across a restart */
  vg_history_close (history);
  history = vg_history_open (path, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (vg_history_count_deleted (history), ==, 1);
  vg_history_clear (history);
  g_assert_cmpuint (vg_history_count_deleted (history), ==, 0);
  edits = vg_history_edits (history, -1005, a);
  g_assert_cmpuint (edits->len, ==, 0);
  g_array_unref (edits);
  vg_history_prune (history);
  vg_history_close (history);

  {
    GDir *d = g_dir_open (dir, 0, NULL);
    const char *name;

    while ((name = g_dir_read_name (d)))
      {
        g_autofree char *child = g_build_filename (dir, name, NULL);

        g_unlink (child);
      }
    g_dir_close (d);
    g_rmdir (dir);
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/history/keep", test_keep);
  return g_test_run ();
}
