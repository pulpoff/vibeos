/* pdf-msole: see pdf-msole.h */
#include "pdf-msole.h"

#include <gio/gio.h>
#include <string.h>

#include "pdf-txt.h"

#define FILE_MAX    (256 * 1024 * 1024)  /* a file read at most this long, to find what it is */
#define SECONDS     "60"                 /* a tool's time, then it is stopped */
#define CELLS_MAX   256
#define ROWS_MAX    20000

G_DEFINE_QUARK (pdf-msole-error-quark, pdf_msole_error)

gboolean
pdf_msole_recognize (const guint8 *head, gsize length)
{
  return length >= 8 && memcmp (head, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8) == 0;
}

/* `name` in UTF-16LE, as a compound file's directory has its streams' names, ended by a NUL */
static gboolean
has_stream (const guint8 *data, gsize length, const char *name)
{
  guint8 wide[80];
  gsize n = 0;

  for (const char *p = name; *p && n + 4 <= sizeof wide; p++)
    {
      wide[n++] = (guint8) *p;
      wide[n++] = 0;
    }
  wide[n++] = 0;
  wide[n++] = 0;
  return memmem (data, length, wide, n) != NULL;
}

PdfMsoleKind
pdf_msole_kind (const char *path)
{
  g_autoptr (GMappedFile) map = g_mapped_file_new (path, FALSE, NULL);
  g_autofree char *lower = g_ascii_strdown (path, -1);
  const guint8 *data;
  gsize length;

  if (map && (length = g_mapped_file_get_length (map)) <= FILE_MAX
      && pdf_msole_recognize ((data = (const guint8 *) g_mapped_file_get_contents (map)), length))
    {
      if (has_stream (data, length, "PowerPoint Document"))
        return PDF_MSOLE_POWERPOINT;
      if (has_stream (data, length, "WordDocument"))
        return PDF_MSOLE_WORD;
      if (has_stream (data, length, "Workbook") || has_stream (data, length, "Book"))
        return PDF_MSOLE_EXCEL;
    }
  if (g_str_has_suffix (lower, ".doc") || g_str_has_suffix (lower, ".dot"))
    return PDF_MSOLE_WORD;
  if (g_str_has_suffix (lower, ".xls") || g_str_has_suffix (lower, ".xlt"))
    return PDF_MSOLE_EXCEL;
  if (g_str_has_suffix (lower, ".ppt") || g_str_has_suffix (lower, ".pps") || g_str_has_suffix (lower, ".pot"))
    return PDF_MSOLE_POWERPOINT;
  return PDF_MSOLE_NONE;
}

/* ---- a spreadsheet's CSV ------------------------------------------------------------------------------------------- */

static void
escape (GString *out, const char *text, gsize length)
{
  for (gsize i = 0; i < length; i++)
    switch (text[i])
      {
      case '&':
        g_string_append (out, "&amp;");
        break;
      case '<':
        g_string_append (out, "&lt;");
        break;
      case '>':
        g_string_append (out, "&gt;");
        break;
      case '\r':
        break;
      case '\n':
        g_string_append (out, "<br/>");
        break;
      default:
        g_string_append_c (out, text[i]);
      }
}

static gboolean
is_number (const char *text)
{
  char *end = NULL;

  if (!*text)
    return FALSE;
  g_ascii_strtod (text, &end);
  return end && end != text && (*end == 0 || (*end == '%' && end[1] == 0));
}

/* one sheet's rows: a field, quoted or not, a "" in quotes one ", a comma between fields, a line between rows */
static gboolean
sheet (GString *html, const char *csv, gsize length)
{
  g_autoptr (GPtrArray) row = g_ptr_array_new_with_free_func (g_free);
  GString *field = g_string_new (NULL), *rows = g_string_new (NULL);
  gsize i = 0, used = 0, empty = 0, n_rows = 0;
  gboolean any = FALSE;

  while (i <= length)
    {
      gboolean end_row;

      g_string_truncate (field, 0);
      if (i < length && csv[i] == '"')
        {
          for (i++; i < length; i++)
            if (csv[i] == '"' && i + 1 < length && csv[i + 1] == '"')
              g_string_append_c (field, '"'), i++;
            else if (csv[i] == '"')
              {
                i++;
                break;
              }
            else
              g_string_append_c (field, csv[i]);
        }
      for (; i < length && csv[i] != ',' && csv[i] != '\n'; i++)
        if (csv[i] != '\r')
          g_string_append_c (field, csv[i]);
      end_row = i >= length || csv[i] == '\n';
      i++;
      if (row->len < CELLS_MAX)
        g_ptr_array_add (row, g_strdup (field->str));
      if (!end_row)
        continue;
      /* the row less its empty cells at the end */
      used = row->len;
      while (used > 0 && !*(char *) row->pdata[used - 1])
        used--;
      if (used == 0)
        empty++;
      else if (n_rows < ROWS_MAX)
        {
          for (; empty > 0 && any; empty--)
            g_string_append (rows, "<tr><td></td></tr>");
          empty = 0;
          g_string_append (rows, "<tr>");
          for (gsize c = 0; c < used; c++)
            {
              const char *text = row->pdata[c];

              g_string_append (rows, is_number (text) ? "<td style=\"text-align:right\">" : "<td>");
              escape (rows, text, strlen (text));
              g_string_append (rows, "</td>");
            }
          g_string_append (rows, "</tr>\n");
          any = TRUE;
          n_rows++;
        }
      g_ptr_array_set_size (row, 0);
    }
  if (any)
    {
      g_string_append (html, "<table>");
      g_string_append_len (html, rows->str, rows->len);
      g_string_append (html, "</table>\n");
    }
  g_string_free (field, TRUE);
  g_string_free (rows, TRUE);
  return any;
}

GBytes *
pdf_msole_csv_to_html (const char *csv, gsize length, const char *title)
{
  GString *html = g_string_new ("<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"/><title>");
  g_auto (GStrv) sheets = NULL;
  g_autofree char *text = g_strndup (csv, length);

  escape (html, title, strlen (title));
  g_string_append (html, "</title><style>"
                         "table{border-collapse:collapse;margin:0.4em 0}"
                         "td{border:1px solid #888;padding:0.1em 0.3em;vertical-align:top}"
                         "</style></head><body>\n");
  g_autoptr (GPtrArray) tables = g_ptr_array_new ();
  g_autoptr (GArray) numbers = g_array_new (FALSE, FALSE, sizeof (int));

  sheets = g_strsplit (text, "\f", -1);
  for (char **s = sheets; *s; s++)
    {
      GString *one = g_string_new (NULL);
      int number = (int) (s - sheets) + 1;

      if (sheet (one, *s, strlen (*s)))
        {
          g_ptr_array_add (tables, one);
          g_array_append_val (numbers, number);
        }
      else
        g_string_free (one, TRUE);
    }
  for (guint i = 0; i < tables->len; i++)
    {
      GString *one = tables->pdata[i];

      /* the sheets' names are not in xls2csv's CSV: their numbers, when there are more than one */
      if (tables->len > 1)
        g_string_append_printf (html, "<h2>%d</h2>\n", g_array_index (numbers, int, i));
      g_string_append_len (html, one->str, one->len);
      g_string_free (one, TRUE);
    }
  g_string_append (html, "</body></html>\n");
  return g_string_free_to_bytes (html);
}

/* ---- the tools ----------------------------------------------------------------------------------------------------- */

GBytes *
pdf_msole_to_html (const char *path, GError **error)
{
  PdfMsoleKind kind = pdf_msole_kind (path);
  const char *tool = kind == PDF_MSOLE_EXCEL ? "xls2csv" : kind == PDF_MSOLE_POWERPOINT ? "catppt" : "catdoc";
  g_autofree char *found = g_find_program_in_path (tool), *out = NULL, *err = NULL;
  g_autoptr (GError) failure = NULL;
  int status = 0;
  gsize length;

  if (kind == PDF_MSOLE_NONE)
    {
      g_set_error (error, PDF_MSOLE_ERROR, PDF_MSOLE_ERROR_FORMAT, "not a Word, Excel or PowerPoint file");
      return NULL;
    }
  if (!found)
    {
      g_set_error (error, PDF_MSOLE_ERROR, PDF_MSOLE_ERROR_NO_READER, "%s is not installed", tool);
      return NULL;
    }
  {
    /* catdoc: paragraphs a line each, not wrapped */
    const char *argv[] = { "timeout", "-k", "5", SECONDS, found, "-d", "utf-8", kind == PDF_MSOLE_WORD ? "-w" : path,
                           kind == PDF_MSOLE_WORD ? path : NULL, NULL };

    if (!g_spawn_sync (NULL, (char **) argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, &out, &err, &status, &failure))
      {
        g_set_error (error, PDF_MSOLE_ERROR, PDF_MSOLE_ERROR_NO_READER, "%s: %s", tool, failure->message);
        return NULL;
      }
  }
  length = out ? strlen (out) : 0;
  if (!g_spawn_check_wait_status (status, &failure) || length == 0)
    {
      g_debug ("pdf: %s on %s: %s %s", tool, path, failure ? failure->message : "no text", err ? err : "");
      g_set_error (error, PDF_MSOLE_ERROR, PDF_MSOLE_ERROR_FORMAT, "%s read nothing", tool);
      return NULL;
    }
  if (kind == PDF_MSOLE_EXCEL)
    {
      g_autofree char *title = g_path_get_basename (path);

      return pdf_msole_csv_to_html (out, length, title);
    }
  return pdf_txt_to_html ((const guint8 *) out, length, path, error);
}
