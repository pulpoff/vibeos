/* TLS with the head unit (car-tls.h). */
#include "car-tls.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

G_DEFINE_QUARK (car-tls-error-quark, car_tls_error)

struct _CarTls {
    SSL_CTX *ctx;
    SSL *ssl;
    BIO *rbio;     /* what came from the other side */
    BIO *wbio;     /* what goes to it */
    char *alert;   /* the last alert received */
    int alert_code;
};

/* OpenSSL's queued errors as one line */
static char *
ssl_errors (void)
{
    GString *s = g_string_new (NULL);
    unsigned long e;
    while ((e = ERR_get_error ())) {
        char buf[256];
        ERR_error_string_n (e, buf, sizeof buf);
        if (s->len)
            g_string_append (s, "; ");
        g_string_append (s, buf);
    }
    if (!s->len)
        g_string_append (s, "no detail");
    return g_string_free (s, FALSE);
}

/* A key and a self-signed certificate. The validity starts in 2015: a head unit's clock is often wrong after a
 * battery change, and it should not see the phone's certificate as not yet valid. It ends in 2049, the last year
 * the short time format holds, which every TLS library reads. */
static bool
make_identity (const char *org, const char *name, EVP_PKEY **key_out, X509 **cert_out, GError **error)
{
    EVP_PKEY *key = EVP_RSA_gen (2048);
    X509 *cert = X509_new ();
    unsigned char serial[16];
    bool ok = key && cert && RAND_bytes (serial, sizeof serial) == 1;
    if (ok) {
        serial[0] &= 0x7f;   /* positive */
        BIGNUM *bn = BN_bin2bn (serial, sizeof serial, NULL);
        ok = bn && BN_to_ASN1_INTEGER (bn, X509_get_serialNumber (cert));
        BN_free (bn);
    }
    if (ok) {
        X509_set_version (cert, 2);
        ok = ASN1_TIME_set_string_X509 (X509_getm_notBefore (cert), "20150101000000Z") &&
             ASN1_TIME_set_string_X509 (X509_getm_notAfter (cert), "20491231235959Z");
    }
    if (ok) {
        X509_NAME *subject = X509_get_subject_name (cert);
        X509_NAME_add_entry_by_txt (subject, "O", MBSTRING_UTF8, (const unsigned char *) org, -1, -1, 0);
        X509_NAME_add_entry_by_txt (subject, "CN", MBSTRING_UTF8, (const unsigned char *) name, -1, -1, 0);
        X509_set_issuer_name (cert, subject);
        ok = X509_set_pubkey (cert, key) && X509_sign (cert, key, EVP_sha256 ()) > 0;
    }
    if (!ok) {
        g_autofree char *why = ssl_errors ();
        g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_SETUP, "could not make a certificate: %s", why);
        EVP_PKEY_free (key);
        X509_free (cert);
        return false;
    }
    *key_out = key;
    *cert_out = cert;
    return true;
}

bool
car_tls_ensure_identity (const char *dir, GError **error)
{
    g_autofree char *path = g_build_filename (dir, "identity.pem", NULL);
    if (g_file_test (path, G_FILE_TEST_EXISTS))
        return true;
    if (g_mkdir_with_parents (dir, 0700) != 0) {
        int err = errno;
        g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (err), "could not make %s: %s", dir,
                     g_strerror (err));
        return false;
    }
    EVP_PKEY *key;
    X509 *cert;
    if (!make_identity ("VibeOS", "VibeOS Car", &key, &cert, error))
        return false;
    BIO *mem = BIO_new (BIO_s_mem ());
    bool ok = PEM_write_bio_PrivateKey (mem, key, NULL, NULL, 0, NULL, NULL) && PEM_write_bio_X509 (mem, cert);
    EVP_PKEY_free (key);
    X509_free (cert);
    if (ok) {
        char *data;
        long len = BIO_get_mem_data (mem, &data);
        ok = g_file_set_contents_full (path, data, len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, error);
    } else {
        g_autofree char *why = ssl_errors ();
        g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_SETUP, "could not write the certificate: %s", why);
    }
    BIO_free (mem);
    return ok;
}

/* The phone takes whatever certificate the head unit shows: there is no authority for head units that a phone could
 * check, and Android's own phone software does not refuse a car either. Its fingerprint is kept to know a car
 * again. */
static int
accept_any (int preverify, X509_STORE_CTX *store)
{
    return 1;
}

static void
info (const SSL *ssl, int where, int ret)
{
    CarTls *tls = SSL_get_app_data (ssl);
    if ((where & SSL_CB_READ_ALERT) && tls) {
        g_free (tls->alert);
        tls->alert = g_strdup_printf ("%s (%s)", SSL_alert_desc_string_long (ret), SSL_alert_type_string_long (ret));
        tls->alert_code = ret & 0xff;
    }
}

static CarTls *
tls_new (SSL_CTX *ctx, bool server)
{
    CarTls *tls = g_new0 (CarTls, 1);
    tls->ctx = ctx;
    tls->ssl = SSL_new (ctx);
    tls->rbio = BIO_new (BIO_s_mem ());
    tls->wbio = BIO_new (BIO_s_mem ());
    BIO_set_mem_eof_return (tls->rbio, -1);
    BIO_set_mem_eof_return (tls->wbio, -1);
    SSL_set_bio (tls->ssl, tls->rbio, tls->wbio);
    SSL_set_app_data (tls->ssl, tls);
    SSL_set_info_callback (tls->ssl, info);
    if (server)
        SSL_set_accept_state (tls->ssl);
    else
        SSL_set_connect_state (tls->ssl);
    return tls;
}

/* What every head unit can speak. Head units run TLS 1.2 (some older ones may only offer 1.0 or 1.1), often with an
 * old library, so the oldest protocol and the weakest ciphers OpenSSL still has are allowed, apart from those with
 * no authentication or no encryption: the link is a cable or the car's own Wi-Fi, and a car that cannot be
 * updated must still work. TLS 1.3 is not offered: its server sends tickets after the handshake, which the
 * protocol's frames do not carry. */
static void
compatible (SSL_CTX *ctx)
{
    SSL_CTX_set_security_level (ctx, 0);
    SSL_CTX_set_min_proto_version (ctx, TLS1_VERSION);
    SSL_CTX_set_max_proto_version (ctx, TLS1_2_VERSION);
    SSL_CTX_set_cipher_list (ctx, "DEFAULT:!aNULL:!eNULL:@SECLEVEL=0");
    SSL_CTX_set_options (ctx, SSL_OP_NO_TICKET | SSL_OP_NO_RENEGOTIATION);
    SSL_CTX_set_session_cache_mode (ctx, SSL_SESS_CACHE_OFF);
}

CarTls *
car_tls_new (const char *identity_dir, GError **error)
{
    if (!car_tls_ensure_identity (identity_dir, error))
        return NULL;
    g_autofree char *path = g_build_filename (identity_dir, "identity.pem", NULL);
    SSL_CTX *ctx = SSL_CTX_new (TLS_server_method ());
    if (!ctx || SSL_CTX_use_certificate_chain_file (ctx, path) != 1 ||
        SSL_CTX_use_PrivateKey_file (ctx, path, SSL_FILETYPE_PEM) != 1 || SSL_CTX_check_private_key (ctx) != 1) {
        g_autofree char *why = ssl_errors ();
        g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_SETUP, "could not load %s: %s", path, why);
        SSL_CTX_free (ctx);
        return NULL;
    }
    compatible (ctx);
    /* the head unit's certificate is asked for (it identifies the car) but not required */
    SSL_CTX_set_verify (ctx, SSL_VERIFY_PEER, accept_any);
    return tls_new (ctx, true);
}

CarTls *
car_tls_new_test_client (GError **error)
{
    EVP_PKEY *key;
    X509 *cert;
    if (!make_identity ("Car test head unit", "test head unit", &key, &cert, error))
        return NULL;
    SSL_CTX *ctx = SSL_CTX_new (TLS_client_method ());
    SSL_CTX_use_certificate (ctx, cert);
    SSL_CTX_use_PrivateKey (ctx, key);
    X509_free (cert);
    EVP_PKEY_free (key);
    compatible (ctx);
    SSL_CTX_set_verify (ctx, SSL_VERIFY_NONE, NULL);
    return tls_new (ctx, false);
}

void
car_tls_free (CarTls *tls)
{
    if (!tls)
        return;
    SSL_free (tls->ssl);   /* and its BIOs */
    SSL_CTX_free (tls->ctx);
    g_free (tls->alert);
    g_free (tls);
}

static void
drain (CarTls *tls, GByteArray *out)
{
    char buf[4096];
    int n;
    while (BIO_ctrl_pending (tls->wbio) > 0 && (n = BIO_read (tls->wbio, buf, sizeof buf)) > 0)
        g_byte_array_append (out, (const guint8 *) buf, (guint) n);
}

/* alerts by which a TLS peer refuses a certificate (RFC 5246, 7.2.2) */
static bool
refuses_certificate (int code)
{
    switch (code) {
    case 42:   /* bad_certificate */
    case 43:   /* unsupported_certificate */
    case 44:   /* certificate_revoked */
    case 45:   /* certificate_expired */
    case 46:   /* certificate_unknown */
    case 48:   /* unknown_ca */
    case 49:   /* access_denied */
        return true;
    default:
        return false;
    }
}

CarTlsStep
car_tls_handshake (CarTls *tls, const uint8_t *in, size_t len, GByteArray *out, GError **error)
{
    if (len && BIO_write (tls->rbio, in, (int) len) != (int) len) {
        g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_SETUP, "could not buffer a handshake record");
        return CAR_TLS_FAILED;
    }
    ERR_clear_error ();
    int r = SSL_do_handshake (tls->ssl);
    drain (tls, out);
    if (r == 1)
        return CAR_TLS_DONE;
    int e = SSL_get_error (tls->ssl, r);
    if (e == SSL_ERROR_WANT_READ)
        return CAR_TLS_AGAIN;
    g_autofree char *why = ssl_errors ();
    if (tls->alert && refuses_certificate (tls->alert_code))
        g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_REFUSED, "the head unit refused the phone's certificate: %s",
                     tls->alert);
    else if (tls->alert)
        g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_ALERT, "the head unit ended the handshake: %s", tls->alert);
    else
        g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_HANDSHAKE, "the handshake failed: %s", why);
    return CAR_TLS_FAILED;
}

bool
car_tls_encrypt (CarTls *tls, const uint8_t *in, size_t len, GByteArray *out, GError **error)
{
    ERR_clear_error ();
    if (len && SSL_write (tls->ssl, in, (int) len) != (int) len) {
        g_autofree char *why = ssl_errors ();
        g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_RECORD, "could not encrypt: %s", why);
        return false;
    }
    drain (tls, out);
    return true;
}

bool
car_tls_decrypt (CarTls *tls, const uint8_t *in, size_t len, GByteArray *out, GError **error)
{
    if (BIO_write (tls->rbio, in, (int) len) != (int) len) {
        g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_RECORD, "could not buffer a record");
        return false;
    }
    ERR_clear_error ();
    for (;;) {
        guint8 buf[16384];
        int n = SSL_read (tls->ssl, buf, sizeof buf);
        if (n > 0) {
            g_byte_array_append (out, buf, (guint) n);
            continue;
        }
        int e = SSL_get_error (tls->ssl, n);
        if (e == SSL_ERROR_WANT_READ)
            return true;
        g_autofree char *why = ssl_errors ();
        if (e == SSL_ERROR_ZERO_RETURN)
            g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_ALERT, "the head unit closed TLS");
        else
            g_set_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_RECORD, "a record did not decrypt: %s", why);
        return false;
    }
}

char *
car_tls_describe (CarTls *tls)
{
    return g_strdup_printf ("%s, %s", SSL_get_version (tls->ssl), SSL_get_cipher_name (tls->ssl));
}

char *
car_tls_peer_issuer (CarTls *tls)
{
    X509 *cert = SSL_get0_peer_certificate (tls->ssl);
    if (!cert)
        return NULL;
    X509_NAME *issuer = X509_get_issuer_name (cert);
    char buf[256];
    if (X509_NAME_get_text_by_NID (issuer, NID_organizationName, buf, sizeof buf) > 0 ||
        X509_NAME_get_text_by_NID (issuer, NID_commonName, buf, sizeof buf) > 0)
        return g_utf8_make_valid (buf, -1);
    return NULL;
}

const char *
car_tls_peer_alert (CarTls *tls)
{
    return tls->alert;
}

char *
car_tls_peer_fingerprint (CarTls *tls)
{
    X509 *cert = SSL_get0_peer_certificate (tls->ssl);
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int n = 0;
    if (!cert || X509_digest (cert, EVP_sha256 (), md, &n) != 1)
        return NULL;
    GString *s = g_string_new (NULL);
    for (unsigned int i = 0; i < n; i++)
        g_string_append_printf (s, "%02x", md[i]);
    return g_string_free (s, FALSE);
}
