/* The apps' labels at the system's Font size (labels.c), on a fontconfig of the test's own: the repository's VibeOS
 * Roboto, and DejaVu Sans where the system has it (Hebrew's letters), as on the phone.
 *   - The curve is libvibeos's: 12 sp at 1, 1.5 and 2 is 12, 18 and 24 px, and at 2.5 still 24 (the labels stop at 2).
 *   - At a font size of 1 a name that fits the narrow room on one line is laid out as it always was.
 *   - Every name of the apps a phone comes with, in the ten languages VibeOS speaks, fits the home's and the drawer's
 *     rooms of a 5-column phone at 1, 1.5 and 2 without "…", no deeper than the room, on at most two lines.
 *   - A long single word breaks with a hyphen at a syllable's start; a short one never does.
 * VIBEOS_TEST_LABELS_TABLE=1 prints what each name became. */
#include "gfx.h"
#include "labels.h"
#include "text.h"

#include <glib.h>
#include <stdio.h>
#include <string.h>

/* ---- the renderer, made up ---- */

static GfxTex atlas;
static GfxInst quad;

GfxTex *
gfx_tex_new (int w, int h, GfxFormat format)
{
  atlas = (GfxTex) { w, h, format, false };
  return &atlas;
}

void
gfx_tex_write (GfxTex *t, int x, int y, int w, int h, const void *pixels, int stride)
{
}

GfxInst *
gfx_push (GfxTex *tex, GfxPipe pipe)
{
  quad = (GfxInst) { .a = 1 };
  return &quad;
}

/* ---- the phone: 360 x 760 dp at 1 px per dp, the 5 x 5 grid, 56 dp icons, 12 sp labels (vibeos.h) ---- */

#define BASE 12.0f

static TextFont *
label_font (float px)
{
  return text_font_axes ("VibeOS Roboto", 700, px, "opsz=72,ROND=100");
}

/* home.c's and drawer.c's rooms on that phone: the cells 68.8 wide less 3 a side; a home cell 116 high, its last
 * row's icon 109.67 above the page dots' top less 3, a drawer row 120, the next icon less 6 */
static const LabelRoom HOME = { 52, 68.8f - 6, 74.5f, 109.67f - (74.5f - 0.711f * BASE) };
static const LabelRoom DRAWER = { 54.6f, 68.8f - 6, 231.5f / 3, 120 - 6 - (231.5f / 3 - 0.711f * BASE) };

/* the default apps' names (their desktop files', Loupe's and Papers' included), as each language has them */
static const struct {
  const char *lang;
  const char *names[20];
} NAMES[] = {
  { "en", { "Image Viewer", "Document Viewer", "Vibe", "Browser", "Calculator", "Calendar", "Camera", "Clock", "Compass",
            "Contacts", "Phone", "Dictate", "Files", "Messaging", "Navi", "Settings", "Software", "Terminal",
            "Weather", NULL } },
  { "de", { "Bildbetrachter", "Dokumentenbetrachter", "Vibe", "Browser", "Rechner", "Kalender", "Kamera", "Uhr",
            "Kompass", "Kontakte", "Telefon", "Diktieren", "Dateien", "Nachrichten", "Navi", "Einstellungen",
            "Software", "Terminal", "Wetter", NULL } },
  { "es", { "Visor de imágenes", "Visor de documentos", "Vibe", "Navegador", "Calculadora", "Calendario", "Cámara",
            "Reloj", "Brújula", "Contactos", "Teléfono", "Dictado", "Archivos", "Mensajes", "Navi", "Ajustes",
            "Software", "Terminal", "El tiempo", NULL } },
  { "fr", { "Visionneur d’images", "Document Viewer", "Vibe", "Navigateur", "Calculatrice", "Agenda",
            "Appareil photo", "Horloge", "Boussole", "Contacts", "Téléphone", "Dictée", "Fichiers", "Messages", "Navi",
            "Paramètres", "Logiciels", "Terminal", "Météo", NULL } },
  { "it", { "Visualizzatore immagini", "Visualizzatore documenti", "Vibe", "Browser", "Calcolatrice", "Calendario",
            "Fotocamera", "Orologio", "Bussola", "Contatti", "Telefono", "Dettatura", "File", "Messaggi", "Navi",
            "Impostazioni", "Software", "Terminale", "Meteo", NULL } },
  { "nl", { "Afbeeldingsweergave", "Documentweergave", "Vibe", "Browser", "Rekenmachine", "Agenda", "Camera", "Klok",
            "Kompas", "Contacten", "Telefoon", "Dicteren", "Bestanden", "Berichten", "Navi", "Instellingen",
            "Software", "Terminal", "Weer", NULL } },
  { "pl", { "Przeglądarka obrazów", "Przeglądarka dokumentów", "Vibe", "Przeglądarka", "Kalkulator", "Kalendarz",
            "Aparat", "Zegar", "Kompas", "Kontakty", "Telefon", "Dyktowanie", "Pliki", "Wiadomości", "Navi",
            "Ustawienia", "Oprogramowanie", "Terminal", "Pogoda", NULL } },
  { "ru", { "Просмотрщик изображений", "Просмотрщик документов", "Vibe", "Браузер", "Калькулятор", "Календарь",
            "Камера", "Часы", "Компас", "Контакты", "Телефон", "Диктовка", "Файлы", "Сообщения", "Navi", "Настройки",
            "Центр приложений", "Терминал", "Погода", NULL } },
  { "uk", { "Перегляд зображень", "Преглядач документів", "Vibe", "Вебпереглядач", "Калькулятор", "Календар",
            "Камера", "Годинник", "Компас", "Контакти", "Телефон", "Диктування", "Файли", "Повідомлення", "Navi",
            "Налаштування", "Центр додатків", "Термінал", "Погода", NULL } },
  { "he", { "מציג תמונות", "מציג מסמכים", "Vibe", "דפדפן", "מחשבון", "יומן", "מצלמה", "שעון", "מצפן", "אנשי קשר",
            "טלפון", "הכתבה", "קבצים", "הודעות", "Navi", "הגדרות", "תוכנות", "מסוף", "מזג אוויר", NULL } },
};

static Label
fit (const char *name, double scale, const LabelRoom *room)
{
  float px = (float) label_sp_at_scale (BASE, label_scale (scale));
  return label_fit (name, px, BASE, MIN (0.75f * BASE, px), 0.5f, room, label_font);
}

static void
test_curve (void)
{
  g_assert_cmpfloat_with_epsilon (label_sp_at_scale (12, 1), 12, 1e-4);
  g_assert_cmpfloat_with_epsilon (label_sp_at_scale (12, 1.5), 18, 1e-4);
  g_assert_cmpfloat_with_epsilon (label_sp_at_scale (12, 2), 24, 1e-4);
  g_assert_cmpfloat_with_epsilon (label_sp_at_scale (14, 2), 26, 1e-4);
  g_assert_cmpfloat_with_epsilon (label_sp_at_scale (12, 0.85), 10.2, 1e-4);
  g_assert_cmpfloat_with_epsilon (label_sp_at_scale (12, label_scale (2.5)), 24, 1e-4);
}

/* at 1, a name that fits is as it always was: one line of the narrow room, its baseline where it was */
static void
test_as_before (void)
{
  Label l = fit ("Camera", 1, &HOME);
  g_assert_cmpfloat (l.room, ==, HOME.narrow);
  g_assert_cmpfloat (l.px, ==, BASE);
  g_assert_cmpint (text_layout_lines (l.layout), ==, 1);
  g_assert_cmpfloat_with_epsilon (l.top, HOME.baseline - text_ascent (label_font (BASE)), 1e-3);
  g_assert_false (l.cut);
  label_clear (&l);
}

static void
test_all_fit (void)
{
  static const double scales[] = { 1, 1.5, 2 };
  const LabelRoom *rooms[] = { &HOME, &DRAWER };
  gboolean table = g_getenv ("VIBEOS_TEST_LABELS_TABLE") != NULL;

  for (guint s = 0; s < G_N_ELEMENTS (scales); s++)
    for (guint r = 0; r < G_N_ELEMENTS (rooms); r++)
      for (guint n = 0; n < G_N_ELEMENTS (NAMES); n++)
        for (const char *const *name = NAMES[n].names; *name; name++) {
          Label l = fit (*name, scales[s], rooms[r]);
          int lines = text_layout_lines (l.layout);
          float px = l.px;
          TextFont *f = label_font (px);
          float depth = lines * text_line_height (f) - (text_ascent (f) - 0.711f * px);
          if (table)
            fprintf (stderr, "%.1f %-6s %s %-26s %5.2f px %d line(s)%s\n", scales[s], r ? "drawer" : "home",
                        NAMES[n].lang, *name, px, lines, l.cut ? " CUT" : "");
          if (l.cut)
            g_error ("%s at %.1f (%s, %s) ends in …", *name, scales[s], r ? "drawer" : "home", NAMES[n].lang);
          g_assert_cmpint (lines, <=, 2);
          g_assert_cmpfloat (text_layout_width (l.layout), <=, l.room + 0.01f);
          if (lines == 2)
            g_assert_cmpfloat (depth, <=, rooms[r]->depth + 0.01f);
          g_assert_cmpfloat (px, >=, 0.75f * BASE - 0.01f);
          label_clear (&l);
        }
}

/* a long word: "Calculatrice" broken where a syllable starts, with a hyphen; a short one never; "Settings" at 2 on one
 * line, smaller, rather than broken */
static void
test_hyphen (void)
{
  TextFont *f = label_font (20);
  int lines = 0;

  g_assert_false (text_fits_words (f, "Calculatrice", 62.8f, 2, false, &lines));
  g_assert_true (text_fits_words (f, "Calculatrice", 62.8f, 2, true, &lines));
  g_assert_cmpint (lines, ==, 2);
  /* a word of seven letters is never broken */
  g_assert_false (text_fits_words (label_font (40), "Compass", 62.8f, 2, true, NULL));
  Label l = fit ("Settings", 2, &HOME);
  g_assert_cmpint (text_layout_lines (l.layout), ==, 1);
  label_clear (&l);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_assert_true (text_init ());
  g_test_add_func ("/labels/curve", test_curve);
  g_test_add_func ("/labels/as-before", test_as_before);
  g_test_add_func ("/labels/all-fit", test_all_fit);
  g_test_add_func ("/labels/hyphen", test_hyphen);
  return g_test_run ();
}
