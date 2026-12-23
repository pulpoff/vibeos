/* mmi: which dial strings are numbers and which are codes, as Android tells them apart (GsmMmiCode, TS 22.030), and
 * what of a code the logs may show */
#include "../src/mmi.h"

typedef struct {
  const char *dialed;
  gboolean in_call;
  MmiKind kind;
  const char *code;             /* what is sent or acted on; NULL for a number */
  MmiService service;
} Case;

static const Case cases[] = {
  /* the owner's operators' codes (2026-12-22): o2 Germany ... */
  { "*101#", FALSE, MMI_USSD, "*101#" },                         /* prepaid balance */
  { "*103*1234567890123456#", FALSE, MMI_USSD, "*103*1234567890123456#" },     /* top up with a voucher */
  { "*100#", FALSE, MMI_USSD, "*100#" },                         /* account manager: a menu */
  { "*107#", FALSE, MMI_USSD, "*107#" },
  { "*100*1#", FALSE, MMI_USSD, "*100*1#" },                     /* straight to a submenu */
  { "*100*2#", FALSE, MMI_USSD, "*100*2#" },
  { "*135#", FALSE, MMI_USSD, "*135#" },                         /* own number */
  /* ... and the S10e's SIM */
  { "*131#", FALSE, MMI_USSD, "*131#" },                         /* balance */
  { "94#", FALSE, MMI_USSD, "94#" },                             /* no leading *: still USSD (ends in #) */
  { "321", FALSE, MMI_NUMBER, NULL },                            /* balance by voice: a call */
  { "95#", FALSE, MMI_USSD, "95#" },
  { "*132#", FALSE, MMI_USSD, "*132#" },                         /* own number */
  { "97#", FALSE, MMI_USSD, "97#" },
  { "*137#", FALSE, MMI_USSD, "*137#" },                         /* plan and bundles */
  { "*131*1234567890123456#", FALSE, MMI_USSD, "*131*1234567890123456#" },     /* voucher top-up */
  { "*185*0123456789012345*10#", FALSE, MMI_USSD, "*185*0123456789012345*10#" }, /* paysafecard and amount */
  { "*135*01761234567#", FALSE, MMI_USSD, "*135*01761234567#" },  /* rate check, a number inside */
  { "*135*+491761234567#", FALSE, MMI_USSD, "*135*+491761234567#" },
  { "*177#", FALSE, MMI_USSD, "*177#" },                         /* airtime transfer: a menu */
  { "121", FALSE, MMI_NUMBER, NULL },                            /* voicemail: a call */
  { "*187#", FALSE, MMI_USSD, "*187#" },                         /* voicemail settings: a menu */
  /* the phone's own */
  { "*#06#", FALSE, MMI_IMEI, "*#06#" },
  { "*#06#", TRUE, MMI_IMEI, "*#06#" },
  { "*#07#", FALSE, MMI_LOCAL, "*#07#" },
  { "*#*#4636#*#*", FALSE, MMI_LOCAL, "*#*#4636#*#*" },
  /* emergency numbers are calls, as typed in any way, in a call or not */
  { "112", FALSE, MMI_NUMBER, NULL },
  { "110", FALSE, MMI_NUMBER, NULL },
  { "911", FALSE, MMI_NUMBER, NULL },
  { "999", FALSE, MMI_NUMBER, NULL },
  { "000", FALSE, MMI_NUMBER, NULL },
  { "08", FALSE, MMI_NUMBER, NULL },                             /* 2 digits, not starting with 1: not a short code */
  { "08", TRUE, MMI_NUMBER, NULL },
  { "118", FALSE, MMI_NUMBER, NULL },
  { "119", TRUE, MMI_NUMBER, NULL },
  { "1 1 2", FALSE, MMI_NUMBER, NULL },
  { "112", TRUE, MMI_NUMBER, NULL },
  { "112,1", FALSE, MMI_NUMBER, NULL },
  { "112#", FALSE, MMI_USSD, "112#" },                           /* not 112: Android sends it as USSD too */
  /* numbers */
  { "030 1234-5", FALSE, MMI_NUMBER, NULL },
  { "+49 (30) 23575124", FALSE, MMI_NUMBER, NULL },
  { "0301234,5;67", FALSE, MMI_NUMBER, NULL },
  { "123", FALSE, MMI_NUMBER, NULL },
  { "12", FALSE, MMI_NUMBER, NULL },                             /* 2 digits starting with 1: a call */
  { "", FALSE, MMI_NUMBER, NULL },
  /* short codes (TS 22.030 6.5.3.2) */
  { "5", FALSE, MMI_USSD, "5" },
  { "22", FALSE, MMI_USSD, "22" },
  { "1", FALSE, MMI_USSD, "1" },
  { "12", TRUE, MMI_CALL_CONTROL, "12" },
  { "7", TRUE, MMI_USSD, "7" },
  { "99", TRUE, MMI_USSD, "99" },
  /* call control in a call: 0, 1, 1x, 2, 2x, 3, 4, 5 */
  { "0", TRUE, MMI_CALL_CONTROL, "0" },
  { "1", TRUE, MMI_CALL_CONTROL, "1" },
  { "2", TRUE, MMI_CALL_CONTROL, "2" },
  { "21", TRUE, MMI_CALL_CONTROL, "21" },
  { "3", TRUE, MMI_CALL_CONTROL, "3" },
  { "4", TRUE, MMI_CALL_CONTROL, "4" },
  { "5", TRUE, MMI_CALL_CONTROL, "5" },
  { "31", TRUE, MMI_USSD, "31" },
  /* supplementary services: never sent as USSD */
  { "**21*01761234567#", FALSE, MMI_SUPPLEMENTARY, "**21*01761234567#", MMI_SS_FORWARDING },
  { "*21#", FALSE, MMI_SUPPLEMENTARY, "*21#", MMI_SS_FORWARDING },
  { "#21#", FALSE, MMI_SUPPLEMENTARY, "#21#", MMI_SS_FORWARDING },
  { "*#21#", FALSE, MMI_SUPPLEMENTARY, "*#21#", MMI_SS_FORWARDING },
  { "##21#", FALSE, MMI_SUPPLEMENTARY, "##21#", MMI_SS_FORWARDING },
  { "**67*0301234#", FALSE, MMI_SUPPLEMENTARY, "**67*0301234#", MMI_SS_FORWARDING },
  { "**61*0301234*11*20#", FALSE, MMI_SUPPLEMENTARY, "**61*0301234*11*20#", MMI_SS_FORWARDING },
  { "*#62#", FALSE, MMI_SUPPLEMENTARY, "*#62#", MMI_SS_FORWARDING },
  { "##002#", FALSE, MMI_SUPPLEMENTARY, "##002#", MMI_SS_FORWARDING },
  { "##004#", FALSE, MMI_SUPPLEMENTARY, "##004#", MMI_SS_FORWARDING },
  { "*43#", FALSE, MMI_SUPPLEMENTARY, "*43#", MMI_SS_WAITING },
  { "#43#", FALSE, MMI_SUPPLEMENTARY, "#43#", MMI_SS_WAITING },
  { "*#43#", FALSE, MMI_SUPPLEMENTARY, "*#43#", MMI_SS_WAITING },
  { "*31#", FALSE, MMI_SUPPLEMENTARY, "*31#", MMI_SS_CALLER_ID },
  { "#31#", FALSE, MMI_SUPPLEMENTARY, "#31#", MMI_SS_CALLER_ID },
  { "*#31#", FALSE, MMI_SUPPLEMENTARY, "*#31#", MMI_SS_CALLER_ID },
  { "*#30#", FALSE, MMI_SUPPLEMENTARY, "*#30#", MMI_SS_CALLER_ID },
  { "*33*0000#", FALSE, MMI_SUPPLEMENTARY, "*33*0000#", MMI_SS_BARRING },
  { "#330*0000#", FALSE, MMI_SUPPLEMENTARY, "#330*0000#", MMI_SS_BARRING },
  { "*#351#", FALSE, MMI_SUPPLEMENTARY, "*#351#", MMI_SS_BARRING },
  { "**03*330*0000*1111*1111#", FALSE, MMI_SUPPLEMENTARY, "**03*330*0000*1111*1111#", MMI_SS_BARRING },
  /* the SIM's PIN and PUK */
  { "**04*1234*5678*5678#", FALSE, MMI_SIM, "**04*1234*5678*5678#" },
  { "**042*1234*5678*5678#", FALSE, MMI_SIM, "**042*1234*5678*5678#" },
  { "**05*12345678*5678*5678#", FALSE, MMI_SIM, "**05*12345678*5678*5678#" },
  { "**052*12345678*5678*5678#", FALSE, MMI_SIM, "**052*12345678*5678*5678#" },
  /* a call with the caller ID hidden or shown this once */
  { "#31#0301234", FALSE, MMI_CALLER_ID_CALL, "#31#0301234" },
  { "*31#+49301234", FALSE, MMI_CALLER_ID_CALL, "*31#+49301234" },
  /* digits after a code: invalid, nothing sent; but a "number" that ends in # makes the whole a USSD code */
  { "*100#123", FALSE, MMI_INVALID, "*100#123" },
  { "*400#1234567890123456#", FALSE, MMI_USSD, "*400#1234567890123456#" },
  /* the separators go, a pause or wait and what follows it is not part of a code */
  { "*1 0 1#", FALSE, MMI_USSD, "*101#" },
  { "*100#,1", FALSE, MMI_USSD, "*100#" },
  { "*#06#;", FALSE, MMI_IMEI, "*#06#" },
  /* anything else that ends in # */
  { "0301234#", FALSE, MMI_USSD, "0301234#" },
  { "#", FALSE, MMI_USSD, "#" },
  { "*", FALSE, MMI_USSD, "*" },
};

static const char *
kind_name (MmiKind kind)
{
  static const char * const names[] = { "number", "imei", "ussd", "supplementary", "sim", "caller-id-call",
                                        "call-control", "local", "invalid" };

  return names[kind];
}

static void
test_classify (void)
{
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      const Case *c = &cases[i];
      g_autofree char *code = NULL;
      MmiService service = 42;
      MmiKind kind = mmi_classify (c->dialed, c->in_call, &code, &service);

      if (kind != c->kind || g_strcmp0 (code, c->code) != 0 || service != c->service)
        g_error ("\"%s\"%s: %s \"%s\" (service %d), not %s \"%s\" (service %d)", c->dialed,
                 c->in_call ? " in a call" : "", kind_name (kind), code ? code : "(null)", service,
                 kind_name (c->kind), c->code ? c->code : "(null)", c->service);
    }
  /* the out arguments may be left out */
  g_assert_cmpint (mmi_classify ("*101#", FALSE, NULL, NULL), ==, MMI_USSD);
  g_assert_cmpint (mmi_classify (NULL, FALSE, NULL, NULL), ==, MMI_NUMBER);
}

static void
test_mask (void)
{
  static const char * const masks[][2] = {
    { "*131*1234567890123456#", "*131*…#" },
    { "*103*1234567890123456#", "*103*…#" },
    { "*185*0123456789012345*10#", "*185*…*…#" },
    { "*135*01761234567#", "*135*…#" },
    { "*135*+491761234567#", "*135*+…#" },
    { "*100*1#", "*100*…#" },
    { "*101#", "*101#" },
    { "94#", "94#" },
    { "*#06#", "*#06#" },
    { "**04*1234*5678*5678#", "**04*…*…*…#" },
    { "12345678901#", "…#" },           /* digits alone: a long first run is no service code */
    { "1234#", "1234#" },
    { "", "" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (masks); i++)
    {
      g_autofree char *masked = mmi_mask (masks[i][0]);

      g_assert_cmpstr (masked, ==, masks[i][1]);
    }
  {
    g_autofree char *none = mmi_mask (NULL);

    g_assert_cmpstr (none, ==, "");
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/mmi/classify", test_classify);
  g_test_add_func ("/mmi/mask", test_mask);
  return g_test_run ();
}
