/* Where a call's sound goes (call-route.h), through PulseAudio's API (PipeWire's pulse server). */
#include "call-route.h"

#include <pulse/glib-mainloop.h>
#include <pulse/pulseaudio.h>
#include <string.h>

/* PipeWire's Bluetooth profiles that carry a call: HFP and HSP as the phone's side ("headset-head-unit",
 * "headset-head-unit-cvsd", "headset-head-unit-msbc"); PulseAudio's names them "handsfree_head_unit" and
 * "headset_head_unit" */
static gboolean
is_call_profile (const pa_card_profile_info2 *profile)
{
  return profile->available
         && (g_str_has_prefix (profile->name, "headset-head-unit") || g_str_has_prefix (profile->name, "headset_head_unit")
             || g_str_has_prefix (profile->name, "handsfree_head_unit"));
}

static gboolean
is_bluetooth (const pa_card_info *card)
{
  const char *api = card->proplist ? pa_proplist_gets (card->proplist, PA_PROP_DEVICE_API) : NULL;

  return g_strcmp0 (api, "bluez5") == 0 || g_str_has_prefix (card->name, "bluez_card.");
}

/* a headphone or headset output: by its type where the sound server gives one, else by its name ("[Out] Headphones",
 * "analog-output-headphones", "[Out] Headset") */
static gboolean
is_headset_port (const pa_card_port_info *port)
{
  g_autofree char *name = NULL;

  if (port->direction != PA_DIRECTION_OUTPUT)
    return FALSE;
  if (port->type == PA_DEVICE_PORT_TYPE_HEADPHONES || port->type == PA_DEVICE_PORT_TYPE_HEADSET)
    return TRUE;
  if (port->type != PA_DEVICE_PORT_TYPE_UNKNOWN)
    return FALSE;
  name = g_ascii_strdown (port->name, -1);
  return strstr (name, "headphone") || strstr (name, "headset");
}

CallRouteKind
call_route_of_card (const pa_card_info *card)
{
  if (is_bluetooth (card))
    {
      for (guint32 i = 0; i < card->n_profiles; i++)
        if (is_call_profile (card->profiles2[i]))
          return CALL_ROUTE_BLUETOOTH;
      return CALL_ROUTE_EARPIECE;
    }
  /* plugged in, as its jack says: a port with no jack detection (available unknown) is no headset in the phone */
  for (guint32 i = 0; i < card->n_ports; i++)
    if (card->ports[i]->available == PA_PORT_AVAILABLE_YES && is_headset_port (card->ports[i]))
      return CALL_ROUTE_HEADSET;
  return CALL_ROUTE_EARPIECE;
}

CallRouteKind
call_route_combine (CallRouteKind a, CallRouteKind b)
{
  /* the enum's order is the precedence: unknown, earpiece, headset, Bluetooth */
  return MAX (a, b);
}

const char *
call_route_name (CallRouteKind kind)
{
  switch (kind)
    {
    case CALL_ROUTE_EARPIECE:
      return "earpiece";
    case CALL_ROUTE_HEADSET:
      return "headset";
    case CALL_ROUTE_BLUETOOTH:
      return "bluetooth";
    case CALL_ROUTE_UNKNOWN:
    default:
      return "";
    }
}

struct _CallRoute {
  void (*changed) (gpointer data);
  gpointer data;
  pa_glib_mainloop *loop;
  pa_context *pa;               /* only between a start and a stop */
  CallRouteKind route;
  CallRouteKind reading;        /* the cards read so far by the listing under way */
  gboolean listing;             /* a listing of the cards is under way */
  gboolean again;               /* a card changed during it: list them again once it is done */
};

static void
set_route (CallRoute *self, CallRouteKind route)
{
  if (route == self->route)
    return;
  g_message ("call audio: %s", route == CALL_ROUTE_UNKNOWN ? "where it goes not known" : call_route_name (route));
  self->route = route;
  self->changed (self->data);
}

static void list_cards (CallRoute *self);

static void
on_card (pa_context *pa, const pa_card_info *card, int eol, void *data)
{
  CallRoute *self = data;

  if (eol < 0)
    {
      /* the server went away during the listing: the state callback says it */
      self->listing = FALSE;
      return;
    }
  if (!eol)
    {
      self->reading = call_route_combine (self->reading, call_route_of_card (card));
      return;
    }
  self->listing = FALSE;
  if (self->again)
    {
      list_cards (self);
      return;
    }
  set_route (self, self->reading);
}

static void
list_cards (CallRoute *self)
{
  pa_operation *op;

  self->again = FALSE;
  self->reading = CALL_ROUTE_EARPIECE;
  op = pa_context_get_card_info_list (self->pa, on_card, self);
  if (!op)
    return;
  self->listing = TRUE;
  pa_operation_unref (op);
}

/* a card plugged in, out, or changed (a jack, a Bluetooth profile, the call's profile): the cards read again, one
 * listing at a time */
static void
on_pa_event (pa_context *pa, pa_subscription_event_type_t type, uint32_t index, void *data)
{
  CallRoute *self = data;

  if ((type & PA_SUBSCRIPTION_EVENT_FACILITY_MASK) != PA_SUBSCRIPTION_EVENT_CARD)
    return;
  if (self->listing)
    self->again = TRUE;
  else
    list_cards (self);
}

static void
on_pa_state (pa_context *pa, void *data)
{
  CallRoute *self = data;

  switch (pa_context_get_state (pa))
    {
    case PA_CONTEXT_READY:
      pa_context_set_subscribe_callback (pa, on_pa_event, self);
      pa_operation_unref (pa_context_subscribe (pa, PA_SUBSCRIPTION_MASK_CARD, NULL, NULL));
      list_cards (self);
      break;
    case PA_CONTEXT_FAILED:
    case PA_CONTEXT_TERMINATED:
      /* no sound server (it went, or it is not there): nothing is known of the call's route */
      self->listing = self->again = FALSE;
      set_route (self, CALL_ROUTE_UNKNOWN);
      break;
    default:
      break;
    }
}

CallRoute *
call_route_new (void (*changed) (gpointer data), gpointer data)
{
  CallRoute *self = g_new0 (CallRoute, 1);

  self->changed = changed;
  self->data = data;
  self->loop = pa_glib_mainloop_new (NULL);
  return self;
}

void
call_route_start (CallRoute *self)
{
  if (self->pa)
    return;
  self->pa = pa_context_new (pa_glib_mainloop_get_api (self->loop), "Phone call route");
  pa_context_set_state_callback (self->pa, on_pa_state, self);
  if (pa_context_connect (self->pa, NULL, PA_CONTEXT_NOFAIL, NULL) < 0)
    g_warning ("call route: cannot reach the sound server: %s", pa_strerror (pa_context_errno (self->pa)));
}

void
call_route_stop (CallRoute *self)
{
  if (!self->pa)
    return;
  pa_context_set_state_callback (self->pa, NULL, NULL);
  pa_context_set_subscribe_callback (self->pa, NULL, NULL);
  pa_context_disconnect (self->pa);
  pa_context_unref (self->pa);
  self->pa = NULL;
  self->listing = self->again = FALSE;
  /* quietly: the call's audio is going, and the service tells of that itself */
  self->route = CALL_ROUTE_UNKNOWN;
}

CallRouteKind
call_route_get (CallRoute *self)
{
  return self->route;
}

void
call_route_free (CallRoute *self)
{
  call_route_stop (self);
  pa_glib_mainloop_free (self->loop);
  g_free (self);
}
