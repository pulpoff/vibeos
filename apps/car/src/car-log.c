/* The connection log (car-log.h). */
#include "car-log.h"

#include "car-pb.h"

#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>

#ifndef CAR_VERSION
#define CAR_VERSION "0"
#endif

/* the log keeps this many lines, the newest */
#define MAX_LINES 20000

struct _CarLog {
    GQueue lines;
    gint64 start;
    bool echo;
};

CarLog *
car_log_new (void)
{
    CarLog *log = g_new0 (CarLog, 1);
    g_queue_init (&log->lines);
    log->start = g_get_monotonic_time ();
    return log;
}

void
car_log_free (CarLog *log)
{
    if (!log)
        return;
    g_queue_clear_full (&log->lines, g_free);
    g_free (log);
}

void
car_log_set_echo (CarLog *log, bool echo)
{
    log->echo = echo;
}

static void
push (CarLog *log, char *line)
{
    if (log->echo)
        fprintf (stderr, "car: %s\n", line);
    g_queue_push_tail (&log->lines, line);
    while (log->lines.length > MAX_LINES)
        g_free (g_queue_pop_head (&log->lines));
}

void
car_log_begin (CarLog *log, const char *transport)
{
    log->start = g_get_monotonic_time ();
    g_autoptr (GDateTime) now = g_date_time_new_now_utc ();
    /* the date only: the time of day, with a place, could say where someone was */
    g_autofree char *day = g_date_time_format (now, "%Y-%m-%d");
    push (log, g_strdup_printf ("---- %s: a new connection, %s", day, transport));
}

void
car_log_add (CarLog *log, const char *format, ...)
{
    va_list args;
    va_start (args, format);
    g_autofree char *text = g_strdup_vprintf (format, args);
    va_end (args);
    gint64 ms = (g_get_monotonic_time () - log->start) / 1000;
    push (log, g_strdup_printf ("%5" G_GINT64_FORMAT ".%03d %s", ms / 1000, (int) (ms % 1000), text));
}

/* YYYY-MM-DD, which the log writes itself */
static bool
is_date (const char *p, size_t len)
{
    return len == 10 && g_ascii_isdigit (p[0]) && g_ascii_isdigit (p[3]) && p[4] == '-' && g_ascii_isdigit (p[5]) &&
           g_ascii_isdigit (p[6]) && p[7] == '-' && g_ascii_isdigit (p[8]) && g_ascii_isdigit (p[9]);
}

char *
car_log_scrub (const char *text)
{
    GString *out = g_string_sized_new (strlen (text));
    const char *p = text;
    while (*p) {
        bool starts_word = p == text || !g_ascii_isalnum (p[-1]);
        if (!starts_word || !(g_ascii_isdigit (*p) || ((*p == '+' || *p == '(') && g_ascii_isdigit (p[1])))) {
            g_string_append_c (out, *p++);
            continue;
        }
        /* a run: digits, with single spaces, dashes or brackets between them, as phone numbers are written. Dots
         * do not join a run, so that versions and addresses stay. */
        const char *q = p, *end = p;
        int digits = 0;
        if (*q == '+' || *q == '(')
            q++;
        while (*q) {
            if (g_ascii_isdigit (*q)) {
                digits++;
                end = ++q;
            } else if ((*q == ' ' || *q == '-' || *q == '(' || *q == ')') &&
                       (g_ascii_isdigit (q[1]) || (q[1] == ' ' && g_ascii_isdigit (q[2])))) {
                q++;
            } else {
                break;
            }
        }
        if (digits >= 7 && !is_date (p, (size_t) (end - p))) {
            g_string_append (out, "[number]");
            p = end;
        } else {
            /* a shorter number or a date: copy the first word whole, so a long number is not caught from its middle */
            const char *e = p + 1;
            while (g_ascii_isalnum (*e))
                e++;
            g_string_append_len (out, p, e - p);
            p = e;
        }
    }
    return g_string_free (out, FALSE);
}

static void
shape (GString *out, const void *data, size_t len, int depth)
{
    CarPbReader r;
    CarPbField f;
    car_pb_reader_init (&r, data, len);
    bool first = true;
    while (car_pb_next (&r, &f)) {
        if (!first)
            g_string_append_c (out, ' ');
        first = false;
        g_string_append_printf (out, "%u:", f.number);
        switch (f.wire) {
        case CAR_PB_VARINT:
            g_string_append_c (out, 'v');
            break;
        case CAR_PB_FIXED64:
            g_string_append (out, "f64");
            break;
        case CAR_PB_FIXED32:
            g_string_append (out, "f32");
            break;
        case CAR_PB_BYTES: {
            /* a nested message if it reads as one, else bytes and their length */
            CarPbReader nested;
            CarPbField nf;
            car_pb_reader_init (&nested, f.bytes, f.len);
            while (car_pb_next (&nested, &nf))
                ;
            if (depth < 4 && f.len > 0 && !nested.error) {
                g_string_append_c (out, '{');
                shape (out, f.bytes, f.len, depth + 1);
                g_string_append_c (out, '}');
            } else {
                g_string_append_printf (out, "b(%zu)", f.len);
            }
            break;
        }
        }
    }
    if (r.error)
        g_string_append_printf (out, "%s!bad at %zu", first ? "" : " ", r.pos);
}

char *
car_log_shape (const void *data, size_t len)
{
    GString *out = g_string_new (NULL);
    shape (out, data, len, 0);
    return g_string_free (out, FALSE);
}

char *
car_log_text (CarLog *log)
{
    GString *out = g_string_new (NULL);
    struct utsname u;
    g_string_append_printf (out, "VibeOS Car %s connection log\n", CAR_VERSION);
    if (uname (&u) == 0)
        g_string_append_printf (out, "System: %s %s %s\n", u.sysname, u.release, u.machine);
    g_autofree char *os = g_get_os_info (G_OS_INFO_KEY_PRETTY_NAME);
    if (os)
        g_string_append_printf (out, "OS: %s\n", os);
    g_string_append (out, "This log has no serial numbers, locations, phone numbers or names.\n\n");
    for (GList *l = log->lines.head; l; l = l->next) {
        g_string_append (out, l->data);
        g_string_append_c (out, '\n');
    }
    g_autofree char *raw = g_string_free (out, FALSE);
    return car_log_scrub (raw);
}

bool
car_log_export (CarLog *log, const char *path, GError **error)
{
    g_autofree char *text = car_log_text (log);
    return g_file_set_contents_full (path, text, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0644, error);
}
