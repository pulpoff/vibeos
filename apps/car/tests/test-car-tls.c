/* TLS with the head unit (car-tls.c), against an in-memory client. */
#include "car-tls.h"

#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

static char *dir;

/* run the handshake between the phone (server) and a head unit (client) until both are done */
static void
handshake (CarTls *phone, CarTls *hu)
{
    g_autoptr (GByteArray) to_phone = g_byte_array_new ();
    g_autoptr (GByteArray) to_hu = g_byte_array_new ();
    CarTlsStep p = CAR_TLS_AGAIN, h = CAR_TLS_AGAIN;
    g_assert_cmpint (car_tls_handshake (hu, NULL, 0, to_phone, NULL), ==, CAR_TLS_AGAIN);
    for (int round = 0; round < 10 && (p != CAR_TLS_DONE || h != CAR_TLS_DONE); round++) {
        g_autoptr (GByteArray) in = g_byte_array_new ();
        g_byte_array_append (in, to_phone->data, to_phone->len);
        g_byte_array_set_size (to_phone, 0);
        g_autoptr (GError) error = NULL;
        p = car_tls_handshake (phone, in->data, in->len, to_hu, &error);
        g_assert_no_error (error);
        g_byte_array_set_size (in, 0);
        g_byte_array_append (in, to_hu->data, to_hu->len);
        g_byte_array_set_size (to_hu, 0);
        h = car_tls_handshake (hu, in->data, in->len, to_phone, &error);
        g_assert_no_error (error);
    }
    g_assert_cmpint (p, ==, CAR_TLS_DONE);
    g_assert_cmpint (h, ==, CAR_TLS_DONE);
}

static void
test_identity (void)
{
    g_autoptr (GError) error = NULL;
    g_assert_true (car_tls_ensure_identity (dir, &error));
    g_autofree char *path = g_build_filename (dir, "identity.pem", NULL);
    GStatBuf st;
    g_assert_cmpint (g_stat (path, &st), ==, 0);
    g_assert_cmpint (st.st_mode & 0777, ==, 0600);
    g_autofree char *first = NULL;
    g_assert_true (g_file_get_contents (path, &first, NULL, NULL));
    g_assert_nonnull (strstr (first, "PRIVATE KEY"));
    g_assert_nonnull (strstr (first, "CERTIFICATE"));
    /* made once */
    g_assert_true (car_tls_ensure_identity (dir, &error));
    g_autofree char *second = NULL;
    g_assert_true (g_file_get_contents (path, &second, NULL, NULL));
    g_assert_cmpstr (first, ==, second);
}

static void
test_session (void)
{
    g_autoptr (GError) error = NULL;
    CarTls *phone = car_tls_new (dir, &error);
    g_assert_no_error (error);
    CarTls *hu = car_tls_new_test_client (&error);
    g_assert_no_error (error);
    handshake (phone, hu);

    g_autofree char *how = car_tls_describe (phone);
    g_assert_true (g_str_has_prefix (how, "TLSv1.2"));
    g_autofree char *issuer = car_tls_peer_issuer (phone);
    g_assert_cmpstr (issuer, ==, "Car test head unit");
    g_autofree char *fp = car_tls_peer_fingerprint (phone);
    g_assert_cmpuint (strlen (fp), ==, 64);

    /* both ways, one record per frame as the protocol does it */
    static const char hello[] = "\x00\x05service discovery";
    g_autoptr (GByteArray) rec = g_byte_array_new ();
    g_assert_true (car_tls_encrypt (phone, (const uint8_t *) hello, sizeof hello, rec, &error));
    g_assert_cmpuint (rec->len, >, sizeof hello);
    g_autoptr (GByteArray) plain = g_byte_array_new ();
    g_assert_true (car_tls_decrypt (hu, rec->data, rec->len, plain, &error));
    g_assert_cmpmem (plain->data, plain->len, hello, sizeof hello);

    g_autofree uint8_t *big = g_malloc (16128);
    memset (big, 0x5a, 16128);
    g_byte_array_set_size (rec, 0);
    g_byte_array_set_size (plain, 0);
    g_assert_true (car_tls_encrypt (hu, big, 16128, rec, &error));
    g_assert_cmpuint (rec->len, <=, 0xffff);
    g_assert_true (car_tls_decrypt (phone, rec->data, rec->len, plain, &error));
    g_assert_cmpmem (plain->data, plain->len, big, 16128);

    /* a broken record */
    g_byte_array_set_size (rec, 0);
    g_byte_array_set_size (plain, 0);
    g_assert_true (car_tls_encrypt (hu, big, 100, rec, &error));
    rec->data[rec->len - 1] ^= 1;
    g_assert_false (car_tls_decrypt (phone, rec->data, rec->len, plain, &error));
    g_assert_error (error, CAR_TLS_ERROR, CAR_TLS_ERROR_RECORD);
    car_tls_free (phone);
    car_tls_free (hu);
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    dir = g_dir_make_tmp ("car-tls-XXXXXX", NULL);
    g_test_add_func ("/tls/identity", test_identity);
    g_test_add_func ("/tls/session", test_session);
    int r = g_test_run ();
    g_autofree char *path = g_build_filename (dir, "identity.pem", NULL);
    g_unlink (path);
    g_rmdir (dir);
    g_free (dir);
    return r;
}
