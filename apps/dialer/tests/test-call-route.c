/* call-route: where a call's sound goes, from cards as PipeWire's pulse server describes them */
#include "../src/call-route.h"

#include <pulse/proplist.h>

#define N_MAX 8

typedef struct {
  pa_card_info card;
  pa_card_profile_info2 profiles[N_MAX], *profile_list[N_MAX];
  pa_card_port_info ports[N_MAX], *port_list[N_MAX];
} Card;

static void
card (Card *c, const char *name, const char *api)
{
  *c = (Card) { .card = { .name = name, .proplist = pa_proplist_new () } };
  if (api)
    pa_proplist_sets (c->card.proplist, PA_PROP_DEVICE_API, api);
  c->card.profiles2 = c->profile_list;
  c->card.ports = c->port_list;
}

static void
card_clear (Card *c)
{
  pa_proplist_free (c->card.proplist);
}

static pa_card_profile_info2 *
profile (Card *c, const char *name, int available)
{
  pa_card_profile_info2 *p = &c->profiles[c->card.n_profiles];

  *p = (pa_card_profile_info2) { .name = name, .description = name, .priority = 1, .available = available };
  c->profile_list[c->card.n_profiles++] = p;
  return p;
}

static pa_card_port_info *
port (Card *c, const char *name, pa_direction_t direction, pa_device_port_type_t type, int available)
{
  pa_card_port_info *p = &c->ports[c->card.n_ports];

  *p = (pa_card_port_info) { .name = name, .description = name, .direction = direction, .type = type,
                             .available = available };
  c->port_list[c->card.n_ports++] = p;
  return p;
}

/* the Galaxy S10e's card in a call: the Voice Call profile's earpiece, no jack in its UCM; its DisplayPort audio */
static void
test_s10e (void)
{
  Card c, dp;

  card (&c, "alsa_card.platform-sound", "alsa");
  profile (&c, "HiFi", 1);
  profile (&c, "Voice Call", 1);
  port (&c, "[Out] Earpiece", PA_DIRECTION_OUTPUT, PA_DEVICE_PORT_TYPE_EARPIECE, PA_PORT_AVAILABLE_UNKNOWN);
  port (&c, "[Out] Speaker", PA_DIRECTION_OUTPUT, PA_DEVICE_PORT_TYPE_SPEAKER, PA_PORT_AVAILABLE_UNKNOWN);
  port (&c, "[In] Mic", PA_DIRECTION_INPUT, PA_DEVICE_PORT_TYPE_MIC, PA_PORT_AVAILABLE_UNKNOWN);
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_EARPIECE);
  /* a TV docked: its sound is no headset */
  card (&dp, "alsa_card.platform-dp-sound", "alsa");
  profile (&dp, "HiFi", 1);
  port (&dp, "[Out] HDMI", PA_DIRECTION_OUTPUT, PA_DEVICE_PORT_TYPE_HDMI, PA_PORT_AVAILABLE_YES);
  g_assert_cmpint (call_route_of_card (&dp.card), ==, CALL_ROUTE_EARPIECE);
  card_clear (&c);
  card_clear (&dp);
}

/* a wired headset counts only while its jack says it is in */
static void
test_wired (void)
{
  Card c;
  pa_card_port_info *phones, *mic;

  card (&c, "alsa_card.platform-sound", "alsa");
  profile (&c, "Voice Call", 1);
  port (&c, "[Out] Earpiece", PA_DIRECTION_OUTPUT, PA_DEVICE_PORT_TYPE_EARPIECE, PA_PORT_AVAILABLE_UNKNOWN);
  phones = port (&c, "[Out] Headphones", PA_DIRECTION_OUTPUT, PA_DEVICE_PORT_TYPE_HEADPHONES, PA_PORT_AVAILABLE_NO);
  mic = port (&c, "[In] Headset", PA_DIRECTION_INPUT, PA_DEVICE_PORT_TYPE_HEADSET, PA_PORT_AVAILABLE_YES);
  /* out, and its microphone side alone does not carry the call's sound */
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_EARPIECE);
  phones->available = PA_PORT_AVAILABLE_YES;
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_HEADSET);
  /* no jack detection: never taken for one plugged in */
  phones->available = PA_PORT_AVAILABLE_UNKNOWN;
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_EARPIECE);
  /* a headset port of its own */
  phones->type = PA_DEVICE_PORT_TYPE_HEADSET;
  phones->available = PA_PORT_AVAILABLE_YES;
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_HEADSET);
  (void) mic;
  card_clear (&c);
}

/* a port without a type (an older server): its name says it */
static void
test_named (void)
{
  Card c;
  pa_card_port_info *out;

  card (&c, "alsa_card.platform-sound", NULL);
  out = port (&c, "analog-output-headphones", PA_DIRECTION_OUTPUT, PA_DEVICE_PORT_TYPE_UNKNOWN, PA_PORT_AVAILABLE_YES);
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_HEADSET);
  out->name = "[Out] Headset";
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_HEADSET);
  out->name = "[Out] Speaker";
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_EARPIECE);
  /* a type that says otherwise wins over the name */
  out->name = "[Out] Headphones";
  out->type = PA_DEVICE_PORT_TYPE_LINE;
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_EARPIECE);
  card_clear (&c);
}

/* Bluetooth: a device that can take a call (hands-free or headset), connected; music-only headphones cannot, and
 * their headphone port is no wired headset */
static void
test_bluetooth (void)
{
  Card c;
  pa_card_profile_info2 *hfp;

  card (&c, "bluez_card.00_11_22_33_44_55", "bluez5");
  profile (&c, "off", 1);
  profile (&c, "a2dp-sink", 1);
  hfp = profile (&c, "headset-head-unit", 1);
  port (&c, "headphone-output", PA_DIRECTION_OUTPUT, PA_DEVICE_PORT_TYPE_HEADPHONES, PA_PORT_AVAILABLE_YES);
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_BLUETOOTH);
  hfp->name = "headset-head-unit-msbc";
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_BLUETOOTH);
  /* the profile there but not available (the device does not offer it now) */
  hfp->available = 0;
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_EARPIECE);
  /* PulseAudio's own names */
  hfp->available = 1;
  hfp->name = "handsfree_head_unit";
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_BLUETOOTH);
  hfp->name = "headset_head_unit";
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_BLUETOOTH);
  /* A2DP only */
  hfp->name = "a2dp-sink-sbc";
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_EARPIECE);
  card_clear (&c);
  /* known by its name alone */
  card (&c, "bluez_card.00_11_22_33_44_66", NULL);
  profile (&c, "headset-head-unit-cvsd", 1);
  g_assert_cmpint (call_route_of_card (&c.card), ==, CALL_ROUTE_BLUETOOTH);
  card_clear (&c);
}

static void
test_combine (void)
{
  CallRouteKind cards[] = { CALL_ROUTE_EARPIECE, CALL_ROUTE_HEADSET, CALL_ROUTE_EARPIECE };
  CallRouteKind route = CALL_ROUTE_EARPIECE;

  for (guint i = 0; i < G_N_ELEMENTS (cards); i++)
    route = call_route_combine (route, cards[i]);
  g_assert_cmpint (route, ==, CALL_ROUTE_HEADSET);
  g_assert_cmpint (call_route_combine (CALL_ROUTE_HEADSET, CALL_ROUTE_BLUETOOTH), ==, CALL_ROUTE_BLUETOOTH);
  g_assert_cmpint (call_route_combine (CALL_ROUTE_BLUETOOTH, CALL_ROUTE_EARPIECE), ==, CALL_ROUTE_BLUETOOTH);
  g_assert_cmpint (call_route_combine (CALL_ROUTE_UNKNOWN, CALL_ROUTE_EARPIECE), ==, CALL_ROUTE_EARPIECE);
  g_assert_cmpstr (call_route_name (CALL_ROUTE_EARPIECE), ==, "earpiece");
  g_assert_cmpstr (call_route_name (CALL_ROUTE_HEADSET), ==, "headset");
  g_assert_cmpstr (call_route_name (CALL_ROUTE_BLUETOOTH), ==, "bluetooth");
  g_assert_cmpstr (call_route_name (CALL_ROUTE_UNKNOWN), ==, "");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/call-route/s10e", test_s10e);
  g_test_add_func ("/call-route/wired", test_wired);
  g_test_add_func ("/call-route/named", test_named);
  g_test_add_func ("/call-route/bluetooth", test_bluetooth);
  g_test_add_func ("/call-route/combine", test_combine);
  return g_test_run ();
}
