/* Dial strings and codes: see mmi.h. */
#include "mmi.h"
#include "phone-number.h"

#include <string.h>

/* TS 22.030 6.5.2, as GsmMmiCode's sPatternSuppService: an action (* activate, # deactivate, *# interrogate,
 * ** register, ## erase), a service code of 2 or 3 digits, up to four parameters each after a *, the #, and whatever
 * follows (a number to dial). Group 1: action, 2: service code, 4, 6, 8, 10: the parameters, 11: what follows */
#define SS_PATTERN "^(\\*|#|\\*#|\\*\\*|##)(\\d{2,3})(\\*([^*#]*)(\\*([^*#]*)(\\*([^*#]*)(\\*([^*#]*))?)?)?)?#(.*)$"

static const char * const forwarding[] = { "21", "67", "61", "62", "002", "004", NULL };
/* Android's config_callBarringMMI, and 03: the barring password */
static const char * const barring[] = { "33", "331", "332", "35", "351", "330", "333", "353", "03", NULL };
static const char * const sim[] = { "04", "042", "05", "052", NULL };

/* what Android's PhoneNumberUtils.stripSeparators keeps of a dial string: the digits, * # + and the pause and wait
 * (its letters N, w and p are not ours: the dialpad's pause and wait are , and ;) */
static char *
strip_separators (const char *dialed)
{
  GString *out = g_string_new (NULL);

  for (const char *c = dialed; *c; c++)
    if (g_ascii_isdigit (*c) || strchr ("*#+,;", *c))
      g_string_append_c (out, *c);
  return g_string_free (out, FALSE);
}

/* GsmCdmaPhone.handleInCallMmiCommands: with a call up, 0 (release the held or waiting call), 1 and 1x (release the
 * active one, or one of them), 2 and 2x (hold and accept, or one to keep), 3 (join), 4 (transfer), 5 (CCBS) */
static gboolean
is_call_control (const char *s)
{
  size_t n = strlen (s);

  switch (s[0])
    {
    case '0': case '3': case '4': case '5':
      return n == 1;
    case '1': case '2':
      return n == 1 || (n == 2 && g_ascii_isdigit (s[1]));
    default:
      return FALSE;
    }
}

static MmiKind
classify_code (const char *network, gboolean in_call, MmiService *service)
{
  static GRegex *pattern;
  g_autoptr(GMatchInfo) match = NULL;
  size_t n = strlen (network);

  /* the Dialer's own (SpecialCharSequenceMgr): the IMEI, the regulatory labels, Android's secret codes */
  if (g_str_equal (network, "*#06#"))
    return MMI_IMEI;
  if (g_str_equal (network, "*#07#")
      || (g_str_has_prefix (network, "*#*#") && g_str_has_suffix (network, "#*#*") && n > 8))
    return MMI_LOCAL;

  if (!pattern)
    pattern = g_regex_new (SS_PATTERN, G_REGEX_OPTIMIZE, 0, NULL);
  if (g_regex_match (pattern, network, 0, &match))
    {
      g_autofree char *action = g_match_info_fetch (match, 1);
      g_autofree char *sc = g_match_info_fetch (match, 2);
      g_autofree char *after = g_match_info_fetch (match, 11);

      if (*after)
        {
          /* a "number" that ends in # is one USSD code all along: *400#<16 digits># to top up in Mumbai */
          if (g_str_has_suffix (after, "#"))
            return MMI_USSD;
          /* #31#number, *31#number: this call with the caller ID hidden or shown (TS 22.030 Annex B) */
          if (g_str_equal (sc, "31") && (g_str_equal (action, "*") || g_str_equal (action, "#")))
            return MMI_CALLER_ID_CALL;
          return MMI_INVALID;
        }
      if (g_strv_contains (forwarding, sc))
        *service = MMI_SS_FORWARDING;
      else if (g_strv_contains (barring, sc))
        *service = MMI_SS_BARRING;
      else if (g_str_equal (sc, "43"))
        *service = MMI_SS_WAITING;
      else if (g_str_equal (sc, "30") || g_str_equal (sc, "31"))
        *service = MMI_SS_CALLER_ID;
      else if (g_strv_contains (sim, sc))
        return MMI_SIM;
      /* any other service code is the network's own: USSD */
      return *service == MMI_SS_NONE ? MMI_USSD : MMI_SUPPLEMENTARY;
    }
  /* TS 22.030 6.5.3.2: any characters followed by # */
  if (n > 0 && network[n - 1] == '#')
    return MMI_USSD;
  /* a short code: 1 or 2 characters are USSD in a call, and out of one unless they are 2 starting with 1
   * (GsmMmiCode.isShortCodeUSSD; Android's per-carrier list of 2-digit numbers to call is empty by default) */
  if (n > 0 && n <= 2 && (in_call || n == 1 || network[0] != '1'))
    return MMI_USSD;
  return MMI_NUMBER;
}

MmiKind
mmi_classify (const char *dialed, gboolean in_call, char **code, MmiService *service)
{
  g_autofree char *stripped = strip_separators (dialed ? dialed : "");
  g_autofree char *network = g_strndup (stripped, strcspn (stripped, ",;"));
  MmiService ss = MMI_SS_NONE;
  MmiKind kind;

  /* an emergency number is called, whatever it looks like as a code */
  if (!*network || phone_number_is_emergency (network))
    kind = MMI_NUMBER;
  else if (in_call && g_str_equal (network, stripped) && is_call_control (stripped))
    kind = MMI_CALL_CONTROL;
  else
    kind = classify_code (network, in_call, &ss);
  if (code)
    *code = kind == MMI_NUMBER ? NULL : g_steal_pointer (&network);
  if (service)
    *service = ss;
  return kind;
}

char *
mmi_mask (const char *code)
{
  GString *out = g_string_new (NULL);
  gboolean first = TRUE;

  for (const char *c = code ? code : ""; *c;)
    {
      size_t run = strspn (c, "0123456789");

      if (!run)
        {
          g_string_append_c (out, *c++);
          continue;
        }
      /* the service code (2 to 4 digits) stays; every later run of digits, and a long first one, goes */
      if (first && run <= 4)
        g_string_append_len (out, c, run);
      else
        g_string_append (out, "…");
      first = FALSE;
      c += run;
    }
  return g_string_free (out, FALSE);
}
