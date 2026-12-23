/* What a dial string is, before anything is called: a number, or a code ("MMI code", 3GPP TS 22.030), as Android
 * tells them apart (frameworks/opt/telephony GsmMmiCode.newFromDialString and processCode, GsmCdmaPhone's in-call
 * commands, and the Dialer's SpecialCharSequenceMgr for the phone's own codes). The behaviour is Android's; the code
 * is ours.
 *
 *   *#06#                       the phone's own: its IMEI, shown here and never sent
 *   *100#  *101*1#  94#         USSD: sent to the network as typed, its answer shown (TS 22.030 6.5.3.2: anything
 *   *131*<voucher>#             that ends in #, and a service code the phone does not know)
 *   **21*<number>#  *#43#  *31# supplementary services (forwarding, waiting, barring, caller ID; Annex B): Android
 *                               sets them through the modem, not as USSD. Not done here yet, and never sent as USSD
 *   **04*<old>*<new>*<new>#     the SIM's PIN and PUK: not done here yet
 *   #31#<number>                a call with the caller ID hidden (*31#: shown) this once: not done yet
 *   5, 22                       a short code of 1 or 2 digits is USSD too, except 2 digits starting with 1 (TS 22.030);
 *                               in a call 0, 1, 1x, 2, 2x, 3, 4 and 5 are call control (hold, swap, release)
 *
 * An emergency number is always a number to call, whatever else it looks like. */
#pragma once

#include <glib.h>

typedef enum {
  MMI_NUMBER,           /* a number: call it */
  MMI_IMEI,             /* *#06#: show the IMEI */
  MMI_USSD,             /* send it to the network as USSD */
  MMI_SUPPLEMENTARY,    /* call forwarding, waiting, barring, the password for barring, caller ID */
  MMI_SIM,              /* change the SIM's PIN or PIN2, or unblock it with the PUK */
  MMI_CALLER_ID_CALL,   /* #31#number or *31#number: a call with the caller ID hidden or shown */
  MMI_CALL_CONTROL,     /* in a call, 0-5: GSM's call control (hold, swap, release, join) */
  MMI_LOCAL,            /* another code for the phone itself (*#07#, *#*#…#*#*) that this phone has nothing for */
  MMI_INVALID,          /* a code with digits after it (*100#123): Android's "invalid MMI code" */
} MmiKind;

/* the supplementary services MMI_SUPPLEMENTARY stands for */
typedef enum {
  MMI_SS_NONE,
  MMI_SS_FORWARDING,    /* 21, 67, 61, 62, 002, 004 */
  MMI_SS_BARRING,       /* 33, 331, 332, 35, 351, 330, 333, 353, and 03 (its password) */
  MMI_SS_WAITING,       /* 43 */
  MMI_SS_CALLER_ID,     /* 30 (CLIP), 31 (CLIR) */
} MmiService;

/* @dialed as the user typed it (spaces and dashes allowed); @in_call: a call is up or held, where a short code is
 * call control. @code, if not NULL, gets what is sent or acted on: the network part (up to a pause or wait) with the
 * separators dropped, or NULL for MMI_NUMBER. @service, if not NULL, says which service an MMI_SUPPLEMENTARY is */
MmiKind     mmi_classify (const char *dialed, gboolean in_call, char **code, MmiService *service);

/* a code as the logs may show it: the service code kept, each parameter's digits hidden ("*131*…#", "*185*…*…#"),
 * so that a voucher, a card number or a PIN never reaches a log */
char       *mmi_mask (const char *code);
