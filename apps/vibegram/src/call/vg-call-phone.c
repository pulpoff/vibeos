/* The phone's own calls (vg-call-phone.h). */
#include "vg-call-phone.h"

#define DIALER_NAME "vibeos.Dialer.Calls"
#define DIALER_PATH "/vibeos/Dialer/Calls"
#define DIALER_INTERFACE "vibeos.Dialer.Calls"
#define MM_NAME "org.freedesktop.ModemManager1"
#define MM_PATH "/org/freedesktop/ModemManager1"
#define MM_VOICE "org.freedesktop.ModemManager1.Modem.Voice"
#define MM_CALL "org.freedesktop.ModemManager1.Call"

/* the Phone's CallState (apps/dialer/src/call-types.h) */
enum {
  DIALER_CONNECTING, DIALER_DIALING, DIALER_INCOMING, DIALER_CALL_WAITING, DIALER_ACTIVE, DIALER_ONHOLD,
  DIALER_DISCONNECTING, DIALER_DISCONNECTED,
};

/* ModemManager's MMCallState */
enum {
  MM_UNKNOWN, MM_DIALING, MM_RINGING_OUT, MM_RINGING_IN, MM_ACTIVE, MM_HELD, MM_WAITING, MM_TERMINATED,
};

struct _VgCallPhone {
  VgCallPhoneChanged changed;
  gpointer           user;
  GCancellable      *cancellable;
  VgCallPhoneState   state;

  GDBusProxy        *dialer;      /* the Phone's service, while it is on the bus */
  GDBusObjectManager *mm;         /* ModemManager's modems: read only while the Phone's service is not there */
  GHashTable        *mm_calls;    /* object path -> GDBusProxy (a ModemManager call) */
};

/* each pending D-Bus step holds a reference: the watcher may be freed (cancelled) before it answers */
static VgCallPhone *
phone_ref (VgCallPhone *self)
{
  return g_atomic_rc_box_acquire (self);
}

static void
phone_clear (gpointer data)
{
  VgCallPhone *self = data;

  g_clear_object (&self->cancellable);
  g_clear_object (&self->dialer);
  g_clear_object (&self->mm);
  g_clear_pointer (&self->mm_calls, g_hash_table_unref);
}

static void
phone_unref (VgCallPhone *self)
{
  g_atomic_rc_box_release_full (self, phone_clear);
}

/* the step's answer came after the watcher was freed */
static gboolean
gone (VgCallPhone *self)
{
  if (!g_cancellable_is_cancelled (self->cancellable))
    return FALSE;
  phone_unref (self);
  return TRUE;
}

VgCallPhoneState
vg_call_phone_state_from_dialer (GVariant *calls)
{
  VgCallPhoneState state = VG_CALL_PHONE_IDLE;
  GVariantIter iter;
  GVariant *call;

  if (!calls || !g_variant_is_of_type (calls, G_VARIANT_TYPE ("aa{sv}")))
    return VG_CALL_PHONE_IDLE;
  g_variant_iter_init (&iter, calls);
  while ((call = g_variant_iter_next_value (&iter)))
    {
      guint32 s = DIALER_DISCONNECTED;

      g_variant_lookup (call, "state", "u", &s);
      g_variant_unref (call);
      if (s == DIALER_INCOMING || s == DIALER_CALL_WAITING)
        state = MAX (state, VG_CALL_PHONE_RINGING);
      else if (s != DIALER_DISCONNECTED)
        state = VG_CALL_PHONE_IN_CALL;
    }
  return state;
}

static VgCallPhoneState
mm_state (VgCallPhone *self)
{
  VgCallPhoneState state = VG_CALL_PHONE_IDLE;
  GHashTableIter iter;
  GDBusProxy *call;

  if (!self->mm_calls)
    return VG_CALL_PHONE_IDLE;
  g_hash_table_iter_init (&iter, self->mm_calls);
  while (g_hash_table_iter_next (&iter, NULL, (gpointer *) &call))
    {
      g_autoptr (GVariant) v = call ? g_dbus_proxy_get_cached_property (call, "State") : NULL;
      gint32 s = v && g_variant_is_of_type (v, G_VARIANT_TYPE_INT32) ? g_variant_get_int32 (v) : MM_UNKNOWN;

      if (s == MM_RINGING_IN || s == MM_WAITING)
        state = MAX (state, VG_CALL_PHONE_RINGING);
      else if (s == MM_DIALING || s == MM_RINGING_OUT || s == MM_ACTIVE || s == MM_HELD)
        state = VG_CALL_PHONE_IN_CALL;
    }
  return state;
}

static void
update (VgCallPhone *self)
{
  VgCallPhoneState state;
  g_autofree char *owner = self->dialer ? g_dbus_proxy_get_name_owner (self->dialer) : NULL;

  if (owner)
    {
      g_autoptr (GVariant) calls = g_dbus_proxy_get_cached_property (self->dialer, "Calls");

      state = vg_call_phone_state_from_dialer (calls);
    }
  else
    state = mm_state (self);
  if (state == self->state)
    return;
  self->state = state;
  g_message ("[call] phone: %s", state == VG_CALL_PHONE_IN_CALL ? "in a call"
                                 : state == VG_CALL_PHONE_RINGING ? "ringing" : "no call");
  if (self->changed)
    self->changed (state, self->user);
}

/* ---- ModemManager, with no Phone app ---- */

static void
on_mm_call_changed (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, gpointer data)
{
  update (data);
}

static void
on_mm_call_proxy (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  GDBusProxy *proxy = g_dbus_proxy_new_finish (result, &error);
  VgCallPhone *self = data;
  const char *path;

  if (gone (self))
    {
      g_clear_object (&proxy);
      return;
    }
  if (proxy)
    {
      path = g_dbus_proxy_get_object_path (proxy);
      /* the call went while its proxy was being made */
      if (!g_hash_table_contains (self->mm_calls, path))
        g_object_unref (proxy);
      else
        {
          g_signal_connect (proxy, "g-properties-changed", G_CALLBACK (on_mm_call_changed), self);
          g_hash_table_replace (self->mm_calls, g_strdup (path), proxy);
          update (self);
        }
    }
  phone_unref (self);
}

static void
drop_mm_call (gpointer data)
{
  if (data)
    {
      g_signal_handlers_disconnect_matched (data, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, on_mm_call_changed, NULL);
      g_object_unref (data);
    }
}

/* every modem's Voice.Calls: a proxy for each call not known yet, the ones gone dropped */
static void
read_mm_calls (VgCallPhone *self)
{
  g_autolist (GDBusObject) objects = self->mm ? g_dbus_object_manager_get_objects (self->mm) : NULL;
  g_autoptr (GHashTable) now = g_hash_table_new (g_str_hash, g_str_equal);
  GHashTableIter iter;
  const char *path;

  for (GList *l = objects; l; l = l->next)
    {
      g_autoptr (GDBusInterface) voice = g_dbus_object_get_interface (l->data, MM_VOICE);
      g_autoptr (GVariant) calls = voice ? g_dbus_proxy_get_cached_property (G_DBUS_PROXY (voice), "Calls") : NULL;
      GVariantIter each;

      if (!calls || !g_variant_is_of_type (calls, G_VARIANT_TYPE_OBJECT_PATH_ARRAY))
        continue;
      g_variant_iter_init (&each, calls);
      while (g_variant_iter_next (&each, "&o", &path))
        {
          g_hash_table_add (now, (gpointer) path);
          if (g_hash_table_contains (self->mm_calls, path))
            continue;
          g_hash_table_insert (self->mm_calls, g_strdup (path), NULL);
          g_dbus_proxy_new (g_dbus_object_manager_client_get_connection (G_DBUS_OBJECT_MANAGER_CLIENT (self->mm)),
                            G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, MM_NAME, path, MM_CALL, self->cancellable,
                            on_mm_call_proxy, phone_ref (self));
        }
    }
  g_hash_table_iter_init (&iter, self->mm_calls);
  while (g_hash_table_iter_next (&iter, (gpointer *) &path, NULL))
    if (!g_hash_table_contains (now, path))
      g_hash_table_iter_remove (&iter);
  update (self);
}

static void
on_mm_interface_changed (GDBusObjectManagerClient *manager, GDBusObjectProxy *object, GDBusProxy *proxy,
                         GVariant *changed, GStrv invalidated, gpointer data)
{
  if (g_str_equal (g_dbus_proxy_get_interface_name (proxy), MM_VOICE))
    read_mm_calls (data);
}

static void
on_mm_objects (GDBusObjectManager *manager, GDBusObject *object, gpointer data)
{
  read_mm_calls (data);
}

static void
on_mm_manager (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  GDBusObjectManager *mm = g_dbus_object_manager_client_new_finish (result, &error);
  VgCallPhone *self = data;

  if (gone (self))
    {
      g_clear_object (&mm);
      return;
    }
  if (!mm)
    {
      phone_unref (self);   /* no system bus (a desk): no phone calls to know of */
      return;
    }
  self->mm = mm;
  g_signal_connect (mm, "object-added", G_CALLBACK (on_mm_objects), self);
  g_signal_connect (mm, "object-removed", G_CALLBACK (on_mm_objects), self);
  g_signal_connect (mm, "interface-added", G_CALLBACK (on_mm_objects), self);
  g_signal_connect (mm, "interface-removed", G_CALLBACK (on_mm_objects), self);
  g_signal_connect (mm, "interface-proxy-properties-changed", G_CALLBACK (on_mm_interface_changed), self);
  read_mm_calls (self);
  phone_unref (self);
}

static void
on_system_bus (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusConnection) system = g_bus_get_finish (result, &error);
  VgCallPhone *self = data;

  if (gone (self))
    return;
  /* the reference goes on to the manager's step */
  if (system)
    g_dbus_object_manager_client_new (system, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START, MM_NAME, MM_PATH,
                                      NULL, NULL, NULL, self->cancellable, on_mm_manager, self);
  else
    phone_unref (self);
}

/* ---- the Phone's service ---- */

static void
on_dialer_changed (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, gpointer data)
{
  update (data);
}

static void
on_dialer_owner (GObject *proxy, GParamSpec *pspec, gpointer data)
{
  update (data);
}

static void
on_dialer_proxy (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  GDBusProxy *proxy = g_dbus_proxy_new_for_bus_finish (result, &error);
  VgCallPhone *self = data;

  if (gone (self))
    {
      g_clear_object (&proxy);
      return;
    }
  if (proxy)
    {
      self->dialer = proxy;
      g_signal_connect (proxy, "g-properties-changed", G_CALLBACK (on_dialer_changed), self);
      g_signal_connect (proxy, "notify::g-name-owner", G_CALLBACK (on_dialer_owner), self);
      update (self);
    }
  phone_unref (self);
}

VgCallPhone *
vg_call_phone_new (VgCallPhoneChanged changed, gpointer user)
{
  VgCallPhone *self = g_atomic_rc_box_new0 (VgCallPhone);

  self->changed = changed;
  self->user = user;
  self->cancellable = g_cancellable_new ();
  self->mm_calls = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, drop_mm_call);
  /* never started for this: a Phone service that is not running has no calls */
  g_dbus_proxy_new_for_bus (G_BUS_TYPE_SESSION, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, DIALER_NAME,
                            DIALER_PATH, DIALER_INTERFACE, self->cancellable, on_dialer_proxy, phone_ref (self));
  g_bus_get (G_BUS_TYPE_SYSTEM, self->cancellable, on_system_bus, phone_ref (self));
  return self;
}

void
vg_call_phone_free (VgCallPhone *self)
{
  if (!self)
    return;
  g_cancellable_cancel (self->cancellable);
  self->changed = NULL;
  if (self->dialer)
    g_signal_handlers_disconnect_by_data (self->dialer, self);
  if (self->mm)
    g_signal_handlers_disconnect_by_data (self->mm, self);
  g_hash_table_remove_all (self->mm_calls);
  phone_unref (self);
}

VgCallPhoneState
vg_call_phone_state (VgCallPhone *self)
{
  return self ? self->state : VG_CALL_PHONE_IDLE;
}
