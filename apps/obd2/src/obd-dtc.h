/* Diagnostic trouble codes: the five characters of a code from its two bytes (SAE J2012: P, C, B or U, then four
 * digits), and what a code means.
 *
 * The meanings are the app's own words for the generic codes (P0xxx, P2xxx, P3400–P34xx, U0xxx and a few C0xxx), most
 * of them made from the families the standard numbers its codes in (one sensor's circuit, low, high ...; one code per
 * cylinder, per bank and sensor); no list of another program's was used. A code the app has no words for gets its
 * group's ("Ignition system or misfire"), and a manufacturer's own code (P1xxx, P30xx–P33xx, ...) says so. The words
 * are English: they are the codes' technical names, as a workshop manual has them. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* the code of two bytes ("P0301"); FALSE for 0000 (an empty slot) */
gboolean    obd_dtc_format      (guint8 a, guint8 b, char out[6]);
/* the two bytes of a code ("P0301" -> 0x0301); -1 when it is not one */
int         obd_dtc_parse       (const char *code);
/* what the code means, never NULL (static) */
const char *obd_dtc_description (const char *code);
/* TRUE when the description is the app's own for this very code, not only its group's */
gboolean    obd_dtc_is_known    (const char *code);
/* the system: 'P' powertrain, 'C' chassis, 'B' body, 'U' network */
const char *obd_dtc_system_name (char system);
/* TRUE for a generic code (the standard's), FALSE for a manufacturer's */
gboolean    obd_dtc_is_generic  (const char *code);

/* the codes in a reply to service 03, 07 or 0A, after its first byte: with `counted` (CAN) a count byte first, then
 * pairs; otherwise pairs, 0000 skipped. Returns the codes, NULL-terminated; never NULL. */
char      **obd_dtc_list_parse  (const guint8 *d, int n, gboolean counted);

G_END_DECLS
