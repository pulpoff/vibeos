/* Diagnostic trouble codes (obd-dtc.h). The generic codes' titles and descriptions are OBDex's (CC0: data/codes/README),
 * compressed into the app (obd-dtc-data, made from data/codes/codes.gresource.xml); the words for the rest are the
 * app's own. */
#include "obd-dtc.h"
#include "obd-dtc-data.h"

#include <glib/gi18n.h>
#include <stdio.h>
#include <string.h>

gboolean
obd_dtc_format (guint8 a, guint8 b, char out[6])
{
  static const char systems[] = "PCBU";

  if (a == 0 && b == 0) {
    out[0] = 0;
    return FALSE;
  }
  out[0] = systems[a >> 6];
  out[1] = '0' + ((a >> 4) & 3);
  g_snprintf (out + 2, 4, "%X%02X", a & 0x0f, b);
  return TRUE;
}

int
obd_dtc_parse (const char *code)
{
  const char *systems = "PCBU";
  const char *s;
  unsigned int rest;

  if (!code || strlen (code) != 5 || !(s = strchr (systems, g_ascii_toupper (code[0]))) || code[1] < '0'
      || code[1] > '3')
    return -1;
  for (int i = 2; i < 5; i++)
    if (!g_ascii_isxdigit (code[i]))
      return -1;
  sscanf (code + 2, "%3x", &rest);
  return (int) (s - systems) << 14 | (code[1] - '0') << 12 | (int) rest;
}

/* ---- the language: German, or English ---- */

static int german = -1;

void
obd_dtc_set_language (const char *language)
{
  german = language && g_str_has_prefix (language, "de") && strchr ("_.@", language[2]) != NULL;
}

static gboolean
in_german (void)
{
  if (german < 0)
    obd_dtc_set_language (g_get_language_names ()[0]);
  return german;
}

/* one of the app's own texts, in the language */
typedef struct {
  const char *en, *de;
} Words;

static const char *
say (const Words *w)
{
  return in_german () ? w->de : w->en;
}

/* ---- OBDex's codes: a file of them for each code's first three characters, read when first needed ---- */

typedef struct {
  char *code, *title[2], *text[2];   /* [0] English, [1] German ("" when it has none) */
} Code;

static GHashTable *files;            /* "P03" -> GHashTable of the file's codes, "P0300" -> Code (empty: no file) */

static GHashTable *
load (const char *prefix)
{
  g_autofree char *path = g_strdup_printf ("/vibeos/Obd2/codes/%s.tsv", prefix);
  g_autoptr (GBytes) bytes = g_resource_lookup_data (obd_dtc_data_get_resource (), path,
                                                     G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  GHashTable *codes = g_hash_table_new (g_str_hash, g_str_equal);
  g_auto (GStrv) lines = NULL;

  if (!bytes)
    return codes;
  /* (a resource's data always ends in a zero byte) */
  lines = g_strsplit (g_bytes_get_data (bytes, NULL), "\n", -1);
  for (char **l = lines; *l; l++) {
    g_auto (GStrv) f = g_strsplit (*l, "\t", 5);
    Code *c;
    if (g_strv_length (f) != 5)
      continue;
    c = g_new (Code, 1);
    c->code = g_strdup (f[0]);
    c->title[0] = g_strdup (f[1]);
    c->title[1] = g_strdup (f[2]);
    c->text[0] = g_strdup (f[3]);
    c->text[1] = g_strdup (f[4]);
    g_hash_table_insert (codes, c->code, c);
  }
  return codes;
}

static const Code *
find (const char *code)
{
  char key[6], prefix[4];
  GHashTable *codes;

  if (obd_dtc_parse (code) < 0)
    return NULL;
  for (int i = 0; i < 5; i++)
    key[i] = g_ascii_toupper (code[i]);
  key[5] = 0;
  g_strlcpy (prefix, key, sizeof prefix);
  if (!files)
    files = g_hash_table_new (g_str_hash, g_str_equal);
  if (!(codes = g_hash_table_lookup (files, prefix))) {
    codes = load (prefix);
    g_hash_table_insert (files, g_strdup (prefix), codes);
  }
  return g_hash_table_lookup (codes, key);
}

/* the code's title or description in the language: OBDex's German when it has one */
static const char *
pick (char *const text[2])
{
  return in_german () && *text[1] ? text[1] : text[0];
}

/* ---- the app's own words, for the codes OBDex does not have ---- */

static const Words not_a_code = { "Not a trouble code", "Kein Fehlercode" };
static const Words maker[] = {
  { "Manufacturer-specific powertrain code", "Herstellerspezifischer Antriebscode" },
  { "Manufacturer-specific chassis code", "Herstellerspezifischer Fahrwerkscode" },
  { "Manufacturer-specific body code", "Herstellerspezifischer Karosseriecode" },
  { "Manufacturer-specific network code", "Herstellerspezifischer Netzwerkcode" },
};
static const Words systems[] = {
  { "Powertrain", "Antrieb" },
  { "Chassis", "Fahrwerk" },
  { "Body", "Karosserie" },
  { "Network communication", "Netzwerkkommunikation" },
};
static const Words fuel_air = { "Fuel and air metering", "Kraftstoff- und Luftzumessung" };
static const Words ignition = { "Ignition system or misfire", "Zündsystem oder Verbrennungsaussetzer" };
static const Words emission = { "Auxiliary emission controls", "Zusätzliche Abgasregelung" };
static const Words speed_idle = { "Vehicle speed, idle control and auxiliary inputs",
                                  "Fahrgeschwindigkeit, Leerlaufregelung und Zusatzeingänge" };
static const Words module = { "Control module and outputs", "Steuergerät und Ausgänge" };
static const Words gearbox = { "Transmission", "Getriebe" };
static const Words hybrid = { "Hybrid or electric propulsion", "Hybrid- oder Elektroantrieb" };
static const Words deactivation = { "Cylinder deactivation", "Zylinderabschaltung" };

/* a P code's group, by its third character: what the standard puts in each hundred */
static const Words *
powertrain_group (int value)
{
  switch ((value >> 8) & 0x3f) {
  case 0x00: case 0x01: case 0x02: return &fuel_air;
  case 0x03: return &ignition;
  case 0x04: return &emission;
  case 0x05: return &speed_idle;
  case 0x06: return &module;
  case 0x07: case 0x08: case 0x09: return &gearbox;
  case 0x0a: case 0x0b: case 0x0c: return &hybrid;
  case 0x20: case 0x21: case 0x22: return &fuel_air;
  case 0x23: return &ignition;
  case 0x24: case 0x25: return &emission;
  case 0x26: return &module;
  case 0x27: return &gearbox;
  case 0x2a: return &fuel_air;
  case 0x34: return &deactivation;
  default:   return NULL;
  }
}

gboolean
obd_dtc_is_generic (const char *code)
{
  int value = obd_dtc_parse (code);
  int digit;

  if (value < 0)
    return FALSE;
  digit = (value >> 12) & 3;
  switch (value >> 14) {
  case 0:   /* P0, P2 and P34-P39 are the standard's; P1 and P30-P33 the manufacturers' */
    return digit == 0 || digit == 2 || (digit == 3 && ((value >> 8) & 0x0f) >= 4);
  default:  /* C0, B0, U0 (and U3) are the standard's */
    return digit == 0 || (value >> 14 == 3 && digit == 3);
  }
}

static const char *
describe (const char *code, gboolean *known)
{
  int value = obd_dtc_parse (code);
  const Code *c;
  const Words *group;

  *known = FALSE;
  if (value < 0)
    return say (&not_a_code);
  if ((c = find (code))) {
    *known = TRUE;
    return pick (c->title);
  }
  if (!obd_dtc_is_generic (code))
    return say (&maker[value >> 14]);
  if (value >> 14 == 0 && (group = powertrain_group (value & 0x3fff)))
    return say (group);
  return say (&systems[value >> 14]);
}

const char *
obd_dtc_description (const char *code)
{
  gboolean known;
  return describe (code, &known);
}

const char *
obd_dtc_explanation (const char *code)
{
  const Code *c = find (code);
  const char *text = c ? pick (c->text) : NULL;

  return text && *text ? text : NULL;
}

gboolean
obd_dtc_is_known (const char *code)
{
  gboolean known;
  describe (code, &known);
  return known;
}

const char *
obd_dtc_system_name (char system)
{
  switch (system) {
  case 'P': return _("Powertrain");
  case 'C': return _("Chassis");
  case 'B': return _("Body");
  case 'U': return _("Network");
  default:  return "";
  }
}

char **
obd_dtc_list_parse (const guint8 *d, int n, gboolean counted)
{
  GPtrArray *codes = g_ptr_array_new ();
  int i = 0, count = -1;

  if (counted && n > 0) {
    count = d[0];
    i = 1;
  }
  for (int pairs = 0; i + 1 < n && (count < 0 || pairs < count); i += 2, pairs++) {
    char code[6];
    if (obd_dtc_format (d[i], d[i + 1], code)) {
      gboolean dup = FALSE;
      for (guint j = 0; j < codes->len && !dup; j++)
        dup = !strcmp (codes->pdata[j], code);
      if (!dup)
        g_ptr_array_add (codes, g_strdup (code));
    }
  }
  g_ptr_array_add (codes, NULL);
  return (char **) g_ptr_array_free (codes, FALSE);
}
