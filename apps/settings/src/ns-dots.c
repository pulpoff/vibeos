/* The unlock pattern's dots as the lock screen joins them, and its tick for each (see ns-dots.h).
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "ns-dots.h"

static gboolean
joined (const char *seq, guint len, guint dot)
{
  for (guint i = 0; i < len; i++)
    if (seq[i] == (char) ('1' + dot))
      return TRUE;
  return FALSE;
}

static guint
append (char *seq, guint *len, guint dot)
{
  if (*len >= 9 || dot > 8 || joined (seq, *len, dot))
    return 0;
  seq[(*len)++] = (char) ('1' + dot);
  seq[*len] = '\0';
  return 1;
}

guint
ns_dots_join (char *seq, guint *len, guint dot)
{
  guint n = 0;

  if (dot > 8 || joined (seq, *len, dot))
    return 0;
  if (*len > 0) {
    int last = seq[*len - 1] - '1';
    int dr = (int) (dot / 3) - last / 3, dc = (int) (dot % 3) - last % 3;

    /* bouncer.js _join: rows and columns both an even step apart (0 or 2, never 1) put a dot halfway */
    if (dr % 2 == 0 && dc % 2 == 0)
      n += append (seq, len, (guint) (last + dr / 2 * 3 + dc / 2));
  }
  return n + append (seq, len, dot);
}

void
ns_dots_tick (GDBusConnection *bus, const char *app_id)
{
  GVariantBuilder steps;

  if (!bus)
    return;
  g_variant_builder_init (&steps, G_VARIANT_TYPE ("a(du)"));
  g_variant_builder_add (&steps, "(du)", NS_DOT_TICK_MAGNITUDE, (guint32) NS_DOT_TICK_MS);
  g_dbus_connection_call (bus, "org.sigxcpu.Feedback", "/org/sigxcpu/Feedback", "org.sigxcpu.Feedback.Haptic",
                          "Vibrate", g_variant_new ("(sa(du))", app_id, &steps), NULL,
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, NULL, NULL, NULL);
}

guint
ns_dots_reach (GDBusConnection *bus, const char *app_id, char *seq, guint *len, guint dot)
{
  guint n = ns_dots_join (seq, len, dot);

  /* bouncer.js _move: one vibrateRaw (DOT_TICK) per dot the finger reaches */
  if (n > 0)
    ns_dots_tick (bus, app_id);
  return n;
}
