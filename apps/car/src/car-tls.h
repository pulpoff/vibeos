/* TLS with the head unit. The head unit is the TLS client and the phone the server; the records travel inside the
 * protocol's own frames (handshake records in control message 3, then each frame's payload encrypted on its own), so
 * OpenSSL works on memory buffers here, never on a socket.
 *
 * The phone's certificate is VibeOS's own: a key and a self-signed certificate made on the phone the first time Car
 * runs, kept in the user's data folder. Head units that check phones against Google's certificate authority refuse it
 * (RESEARCH.md, section 2); Car says so in plain words (car-session.c). */
#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

#define CAR_TLS_ERROR (car_tls_error_quark ())
GQuark car_tls_error_quark (void);

typedef enum {
    CAR_TLS_ERROR_SETUP,       /* the key, the certificate, OpenSSL */
    CAR_TLS_ERROR_HANDSHAKE,   /* the handshake failed on the phone's side */
    CAR_TLS_ERROR_REFUSED,     /* the head unit sent an alert that refuses the phone's certificate */
    CAR_TLS_ERROR_ALERT,       /* the head unit sent another fatal alert */
    CAR_TLS_ERROR_RECORD,      /* a record that does not decrypt */
} CarTlsError;

typedef enum {
    CAR_TLS_AGAIN,             /* more handshake records are needed */
    CAR_TLS_DONE,              /* the handshake is complete */
    CAR_TLS_FAILED,
} CarTlsStep;

typedef struct _CarTls CarTls;

/* The phone's identity, in dir/identity.pem (key and certificate, mode 0600): made if it is not there. */
bool car_tls_ensure_identity (const char *dir, GError **error);

CarTls *car_tls_new (const char *identity_dir, GError **error);
void car_tls_free (CarTls *tls);

/* The head unit's handshake records in, the phone's out (appended to out, may be empty). */
CarTlsStep car_tls_handshake (CarTls *tls, const uint8_t *in, size_t len, GByteArray *out, GError **error);

bool car_tls_encrypt (CarTls *tls, const uint8_t *in, size_t len, GByteArray *out, GError **error);
bool car_tls_decrypt (CarTls *tls, const uint8_t *in, size_t len, GByteArray *out, GError **error);

/* for the log: the protocol and cipher agreed, and the organisation or name that issued the head unit's certificate
 * (as "Google Automotive Link"), or NULL */
char *car_tls_describe (CarTls *tls);
char *car_tls_peer_issuer (CarTls *tls);
/* the last alert the head unit sent, as OpenSSL names it ("unknown CA"), or NULL */
const char *car_tls_peer_alert (CarTls *tls);

/* the SHA-256 of the head unit's certificate, hex, to recognise a car again (kept on the phone, never logged) */
char *car_tls_peer_fingerprint (CarTls *tls);

/* An in-memory TLS client, for the tests: what a head unit does. */
CarTls *car_tls_new_test_client (GError **error);
