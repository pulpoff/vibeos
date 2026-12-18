/* Diagnostic trouble codes: the five characters of a code from its two bytes (SAE J2012: P, C, B or U, then four
 * digits), and what a code means.
 *
 * The generic codes' meanings (P0xxx, P2xxx, P3xxx, B0xxx, C0xxx, U0xxx, U3xxx: 9,533 of them) are OBDex's, the open
 * database of generic OBD-II codes (https://github.com/foerbsnavi/OBDex, CC0 1.0: data/codes/README), a title and a
 * description each, in English and German: German when the app speaks German, English in every other language. A
 * code it does not have gets the app's own words: its group's ("Ignition system or misfire"), or, for a
 * manufacturer's own code (P1xxx, P30xx-P33xx, ...), that it is one. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* the code of two bytes ("P0301"); FALSE for 0000 (an empty slot) */
gboolean    obd_dtc_format      (guint8 a, guint8 b, char out[6]);
/* the two bytes of a code ("P0301" -> 0x0301); -1 when it is not one */
int         obd_dtc_parse       (const char *code);
/* what the code means, its title ("Random/multiple cylinder misfire detected"), never NULL (kept for good) */
const char *obd_dtc_description (const char *code);
/* what the code means at length: what is checked, when the code is set; NULL when there is no such text */
const char *obd_dtc_explanation (const char *code);
/* TRUE when the description is for this very code, not only its group's */
gboolean    obd_dtc_is_known    (const char *code);
/* the language of the descriptions: German for "de" ("de_AT.UTF-8" ...), English for any other; the default is the
 * first of g_get_language_names () */
void        obd_dtc_set_language (const char *language);
/* the system: 'P' powertrain, 'C' chassis, 'B' body, 'U' network */
const char *obd_dtc_system_name (char system);
/* TRUE for a generic code (the standard's), FALSE for a manufacturer's */
gboolean    obd_dtc_is_generic  (const char *code);

/* the codes in a reply to service 03, 07 or 0A, after its first byte: with `counted` (CAN) a count byte first, then
 * pairs; otherwise pairs, 0000 skipped. Returns the codes, NULL-terminated; never NULL. */
char      **obd_dtc_list_parse  (const guint8 *d, int n, gboolean counted);

G_END_DECLS
