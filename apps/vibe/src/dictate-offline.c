/* dictate-offline: see dictate-offline.h. What was said is cut into words (each kept twice: folded, lower case and
 * without accents, for matching; and as it was said, for a name to look up), numbers in words become numbers, and
 * the commands are tried in a fixed order, each a few word patterns per language. */
#include "dictate-offline.h"

#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- the languages' words ---------------- */

typedef enum { EN, DE, ES, FR, IT, RU, UK, N_LANG } Lang;

static Lang
lang_of (const char *language)
{
  static const char *codes[] = { "en", "de", "es", "fr", "it", "ru", "uk" };

  for (guint i = 0; i < G_N_ELEMENTS (codes); i++)
    if (language && g_str_has_prefix (language, codes[i]))
      return i;
  return EN;
}

typedef struct {
  const char *word;
  int value;
} Number;

/* the numbers to 59 as words, folded; "ein", "un", "una", "uno", "une" are left out: they are articles too */
static const Number NUMBERS[N_LANG][32] = {
  [EN] = { { "zero", 0 }, { "one", 1 }, { "two", 2 }, { "three", 3 }, { "four", 4 }, { "five", 5 }, { "six", 6 },
           { "seven", 7 }, { "eight", 8 }, { "nine", 9 }, { "ten", 10 }, { "eleven", 11 }, { "twelve", 12 },
           { "thirteen", 13 }, { "fourteen", 14 }, { "fifteen", 15 }, { "sixteen", 16 }, { "seventeen", 17 },
           { "eighteen", 18 }, { "nineteen", 19 }, { "twenty", 20 }, { "thirty", 30 }, { "forty", 40 },
           { "fifty", 50 } },
  [DE] = { { "null", 0 }, { "eins", 1 }, { "eine", 1 }, { "zwei", 2 }, { "drei", 3 }, { "vier", 4 }, { "funf", 5 },
           { "sechs", 6 }, { "sieben", 7 }, { "acht", 8 }, { "neun", 9 }, { "zehn", 10 }, { "elf", 11 },
           { "zwolf", 12 }, { "dreizehn", 13 }, { "vierzehn", 14 }, { "funfzehn", 15 }, { "sechzehn", 16 },
           { "siebzehn", 17 }, { "achtzehn", 18 }, { "neunzehn", 19 }, { "zwanzig", 20 }, { "dreissig", 30 },
           { "vierzig", 40 }, { "funfzig", 50 } },
  [ES] = { { "cero", 0 }, { "dos", 2 }, { "tres", 3 }, { "cuatro", 4 }, { "cinco", 5 }, { "seis", 6 },
           { "siete", 7 }, { "ocho", 8 }, { "nueve", 9 }, { "diez", 10 }, { "once", 11 }, { "doce", 12 },
           { "trece", 13 }, { "catorce", 14 }, { "quince", 15 }, { "dieciseis", 16 }, { "diecisiete", 17 },
           { "dieciocho", 18 }, { "diecinueve", 19 }, { "veinte", 20 }, { "treinta", 30 }, { "cuarenta", 40 },
           { "cincuenta", 50 } },
  [FR] = { { "zero", 0 }, { "deux", 2 }, { "trois", 3 }, { "quatre", 4 }, { "cinq", 5 }, { "six", 6 },
           { "sept", 7 }, { "huit", 8 }, { "neuf", 9 }, { "dix", 10 }, { "onze", 11 }, { "douze", 12 },
           { "treize", 13 }, { "quatorze", 14 }, { "quinze", 15 }, { "seize", 16 }, { "vingt", 20 },
           { "trente", 30 }, { "quarante", 40 }, { "cinquante", 50 } },
  [IT] = { { "zero", 0 }, { "due", 2 }, { "tre", 3 }, { "quattro", 4 }, { "cinque", 5 }, { "sei", 6 },
           { "sette", 7 }, { "otto", 8 }, { "nove", 9 }, { "dieci", 10 }, { "undici", 11 }, { "dodici", 12 },
           { "tredici", 13 }, { "quattordici", 14 }, { "quindici", 15 }, { "sedici", 16 }, { "diciassette", 17 },
           { "diciotto", 18 }, { "diciannove", 19 }, { "venti", 20 }, { "trenta", 30 }, { "quaranta", 40 },
           { "cinquanta", 50 } },
  [RU] = { { "ноль", 0 }, { "один", 1 }, { "одна", 1 }, { "одну", 1 }, { "два", 2 }, { "две", 2 }, { "три", 3 },
           { "четыре", 4 }, { "пять", 5 }, { "шесть", 6 }, { "семь", 7 }, { "восемь", 8 }, { "девять", 9 },
           { "десять", 10 }, { "одиннадцать", 11 }, { "двенадцать", 12 }, { "тринадцать", 13 },
           { "четырнадцать", 14 }, { "пятнадцать", 15 }, { "шестнадцать", 16 }, { "семнадцать", 17 },
           { "восемнадцать", 18 }, { "девятнадцать", 19 }, { "двадцать", 20 }, { "тридцать", 30 },
           { "сорок", 40 }, { "пятьдесят", 50 } },
  /* folded, so without the apostrophe: "п'ять" is "пять" */
  [UK] = { { "нуль", 0 }, { "один", 1 }, { "одна", 1 }, { "одну", 1 }, { "два", 2 }, { "дві", 2 }, { "три", 3 },
           { "чотири", 4 }, { "пять", 5 }, { "шість", 6 }, { "сім", 7 }, { "вісім", 8 }, { "девять", 9 },
           { "десять", 10 }, { "одинадцять", 11 }, { "дванадцять", 12 }, { "тринадцять", 13 },
           { "чотирнадцять", 14 }, { "пятнадцять", 15 }, { "шістнадцять", 16 }, { "сімнадцять", 17 },
           { "вісімнадцять", 18 }, { "девятнадцять", 19 }, { "двадцять", 20 }, { "тридцять", 30 },
           { "сорок", 40 }, { "пятдесят", 50 } },
};

/* the word between tens and units ("treinta y cinco", "vingt et un") */
static const char *const JOINS[N_LANG] = { "and", "und", "y", "et", "e", "", "" };

static int
number_word (Lang l, const char *w)
{
  for (guint i = 0; i < G_N_ELEMENTS (NUMBERS[l]) && NUMBERS[l][i].word; i++)
    if (!strcmp (NUMBERS[l][i].word, w))
      return NUMBERS[l][i].value;
  return -1;
}

/* a number in one word: digits, a number word, or a compound ("funfundzwanzig", "veinticinco", "ventotto") */
static int
number_of (Lang l, const char *w)
{
  static const char *const ES_UNITS[] = { "uno", "dos", "tres", "cuatro", "cinco", "seis", "siete", "ocho",
                                          "nueve" };
  static const char *const IT_STEMS[] = { "vent", "trent", "quarant", "cinquant" };
  static const char *const IT_UNITS[] = { "uno", "due", "tre", "quattro", "cinque", "sei", "sette", "otto",
                                          "nove" };
  /* Ukrainian says an hour as an ordinal, feminine (година): "о сьомій", "на сьому", "сьома", "до сьомої" */
  static const char *const UK_HOURS[] = { "перш", "друг", "трет", "четверт", "пят", "шост", "сьом", "восьм", "девят",
                                          "десят", "одинадцят", "дванадцят", "тринадцят", "чотирнадцят", "пятнадцят",
                                          "шістнадцят", "сімнадцят", "вісімнадцят", "девятнадцят", "двадцят" };
  static const char *const UK_ENDS[] = { "а", "у", "ій", "ої", "я", "ю", "ьої" };
  int v;

  if (*w && strspn (w, "0123456789") == strlen (w) && strlen (w) <= 4)
    return atoi (w);
  if ((v = number_word (l, w)) >= 0)
    return v;
  if (l == DE)
    {
      const char *und = strstr (w, "und");
      if (und && und != w)
        {
          g_autofree char *unit = g_strndup (w, und - w);
          int u = number_word (l, unit), t = number_word (l, und + 3);
          if (!strcmp (unit, "ein"))
            u = 1;
          if (u > 0 && u < 10 && t >= 20 && t % 10 == 0)
            return t + u;
        }
    }
  if (l == ES && g_str_has_prefix (w, "veinti"))
    for (guint i = 0; i < G_N_ELEMENTS (ES_UNITS); i++)
      if (!strcmp (w + 6, ES_UNITS[i]))
        return 21 + i;
  if (l == IT)
    for (guint s = 0; s < G_N_ELEMENTS (IT_STEMS); s++)
      if (g_str_has_prefix (w, IT_STEMS[s]))
        {
          const char *rest = w + strlen (IT_STEMS[s]);
          for (guint i = 0; i < G_N_ELEMENTS (IT_UNITS); i++)
            if (!strcmp (rest, IT_UNITS[i]) || (rest[0] && strchr ("ai", rest[0]) && !strcmp (rest + 1, IT_UNITS[i])))
              return (s + 2) * 10 + i + 1;
        }
  if (l == UK)
    for (guint h = 0; h < G_N_ELEMENTS (UK_HOURS); h++)
      if (g_str_has_prefix (w, UK_HOURS[h]))
        for (guint e = 0; e < G_N_ELEMENTS (UK_ENDS); e++)
          if (!strcmp (w + strlen (UK_HOURS[h]), UK_ENDS[e]))
            return h + 1;
  return -1;
}

/* ---------------- what was said, as words ---------------- */

typedef struct {
  char *fold;                   /* lower case, no accents (Russian: lower case, ё as е; Ukrainian: lower case, і ї є ґ
                                 * kept, no apostrophe) */
  char *orig;                   /* as it was said */
  int number;                   /* -1: not a number */
  gsize start, end;             /* where it is in what was said, in bytes */
} Word;

typedef struct {
  Lang lang;
  char *text;                   /* what was said */
  GArray *words;                /* Word */
} Said;

static void
word_clear (Word *w)
{
  g_free (w->fold);
  g_free (w->orig);
}

/* Ukrainian's apostrophe, as a recogniser or a keyboard writes it: ' ’ ʼ ‘ ` ´ */
static gboolean
is_apostrophe (gunichar c)
{
  return c == '\'' || c == 0x2019 || c == 0x02bc || c == 0x2018 || c == '`' || c == 0x00b4;
}

/* Ukrainian keeps its own letters (і ї є ґ: never the Russian и е г), and drops its apostrophe, which recognisers
 * write in three ways or leave out: "п'ять", "пʼять" and "пять" are one word */
static char *
fold (Lang l, const char *s)
{
  g_autofree char *down = g_utf8_strdown (s, -1);
  GString *out;

  if (l != RU && l != UK)
    return g_str_to_ascii (down, "C");
  out = g_string_new (NULL);
  for (const char *p = down; *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (l == UK && is_apostrophe (c))
        continue;
      g_string_append_unichar (out, l == RU && c == 0x0451 ? 0x0435 : c);
    }
  return g_string_free (out, FALSE);
}

/* `said` into words: letters and digits are words, "6:30" and "6.30" one word "6:30", everything else a space; in
 * Ukrainian an apostrophe between letters is in the word ("п'ять") */
static Said *
said_new (Lang l, const char *said)
{
  Said *s = g_new0 (Said, 1);
  GString *cur = g_string_new (NULL);
  gsize start = 0;

  s->lang = l;
  s->text = g_strdup (said);
  s->words = g_array_new (FALSE, TRUE, sizeof (Word));
  g_array_set_clear_func (s->words, (GDestroyNotify) word_clear);
  for (const char *p = said;; p = g_utf8_next_char (p))
    {
      gunichar c = *p ? g_utf8_get_char (p) : 0;
      gboolean time_mark = (c == ':' || c == '.') && cur->len && g_ascii_isdigit (cur->str[cur->len - 1])
                           && g_ascii_isdigit (p[1]);
      gboolean uk_apostrophe = l == UK && c && is_apostrophe (c);
      gboolean apostrophe = uk_apostrophe && cur->len && g_unichar_isalpha (g_utf8_get_char (g_utf8_next_char (p)));

      /* ʼ is a letter to GLib: in Ukrainian, as the other apostrophes, only between two letters */
      if (c && ((g_unichar_isalnum (c) && !uk_apostrophe) || time_mark || apostrophe))
        {
          if (!cur->len)
            start = p - said;
          g_string_append_unichar (cur, time_mark ? ':' : c);
          continue;
        }
      if (cur->len)
        {
          Word w = { fold (l, cur->str), g_strdup (cur->str), -1, start, p - said };
          w.number = strchr (w.fold, ':') ? -1 : number_of (l, w.fold);
          g_array_append_val (s->words, w);
          g_string_truncate (cur, 0);
        }
      if (!c)
        break;
    }
  g_string_free (cur, TRUE);
  /* tens and units said apart are one number: "twenty five", "treinta y cinco", "vingt et un", "dix sept" */
  for (guint i = 0; i + 1 < s->words->len; i++)
    {
      Word *a = &g_array_index (s->words, Word, i);
      guint j = i + 1;
      Word *b = &g_array_index (s->words, Word, j);
      gboolean tens = a->number >= 20 && a->number % 10 == 0 && a->number <= 50;

      if (!tens && !(l == FR && a->number == 10))
        continue;
      if (*JOINS[l] && !strcmp (b->fold, JOINS[l]) && j + 1 < s->words->len)
        b = &g_array_index (s->words, Word, ++j);
      if (l == FR && b->number < 0 && (!strcmp (b->fold, "un") || !strcmp (b->fold, "une")))
        b->number = 1;
      if (b->number > 0 && b->number < 10 && (tens || b->number >= 7))
        {
          a->number += b->number;
          a->end = b->end;
          g_array_remove_range (s->words, i + 1, j - i);
        }
    }
  return s;
}

static void
said_free (Said *s)
{
  g_array_unref (s->words);
  g_free (s->text);
  g_free (s);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (Said, said_free)

static Word *
word (Said *s, guint i)
{
  return i < s->words->len ? &g_array_index (s->words, Word, i) : NULL;
}

/* where the phrase (words apart by spaces; "*" any one word) starts, -1 for nowhere */
static int
find (Said *s, const char *phrase)
{
  g_auto (GStrv) parts = g_strsplit (phrase, " ", -1);
  guint n = g_strv_length (parts);

  for (guint i = 0; i + n <= s->words->len; i++)
    {
      guint k = 0;
      while (k < n && (!strcmp (parts[k], "*") || !strcmp (parts[k], word (s, i + k)->fold)))
        k++;
      if (k == n)
        return i;
    }
  return -1;
}

/* the first of `phrases` ("a|b c|d") found: its start, and through *end where it ends; -1 for none */
static int
find_any (Said *s, const char *phrases, guint *end)
{
  g_auto (GStrv) each = g_strsplit (phrases, "|", -1);
  int best = -1;
  guint best_end = 0;

  for (guint i = 0; each[i]; i++)
    {
      int at = find (s, each[i]);
      g_auto (GStrv) parts = g_strsplit (each[i], " ", -1);
      guint n = g_strv_length (parts);

      if (at >= 0 && (best < 0 || at < best))
        best = at, best_end = at + n;
    }
  if (end)
    *end = best_end;
  return best;
}

/* Russian or Ukrainian, whose words' endings change: their stems are looked for too */
static gboolean
slavic (Said *s)
{
  return s->lang == RU || s->lang == UK;
}

/* a word starting with one of `stems` ("a|b"), its index or -1: for Russian's endings and the like */
static int
find_stem (Said *s, const char *stems)
{
  g_auto (GStrv) each = g_strsplit (stems, "|", -1);

  for (guint i = 0; i < s->words->len; i++)
    for (guint k = 0; each[k]; k++)
      if (g_str_has_prefix (word (s, i)->fold, each[k]))
        return i;
  return -1;
}

static gboolean
has (Said *s, const char *phrases)
{
  return find_any (s, phrases, NULL) >= 0;
}

/* the words from `from` to `to` (exclusive) as they were said, with what is between them ("I'll", "Anna-Lena");
 * NULL when there are none */
static char *
span (Said *s, guint from, guint to)
{
  to = MIN (to, s->words->len);
  if (from >= to)
    return NULL;
  return g_strndup (s->text + word (s, from)->start, word (s, to - 1)->end - word (s, from)->start);
}

/* what was said from word `from` to the end, its last punctuation too (a message's text) */
static char *
rest (Said *s, guint from)
{
  if (from >= s->words->len)
    return NULL;
  return g_strstrip (g_strdup (s->text + word (s, from)->start));
}

/* ---------------- the commands' words, per language (folded) ---------------- */

typedef struct {
  const char *answer, *decline, *hangup;
  const char *did, *undo, *undo_bare;
  const char *wifi, *bluetooth, *on, *off;
  const char *timer, *alarm, *cancel, *time, *battery;
  const char *messages, *send, *saying, *call, *open;
  const char *at, *pm, *am;
  const char *minutes, *hours, *seconds, *half_hour, *one;
  const char *drop;             /* little words before a name: "to", "a", "an" */
} Words;

static const Words WORDS[N_LANG] = {
  [EN] = {
    .answer = "answer|pick up|accept the call|accept it",
    .decline = "decline|reject",
    .hangup = "hang up|end the call|end call",
    .did = "what did you do|what did you just do|what have you done|what have you just done|what was the last thing",
    .undo = "undo|take that back|take it back|put it back",
    .undo_bare = "",
    .wifi = "wifi|wi fi|wireless", .bluetooth = "bluetooth",
    .on = "on|enable|switch on|turn on", .off = "off|disable|switch off|turn off",
    .timer = "timer", .alarm = "alarm|alarms|wake me",
    .cancel = "cancel|delete|remove|stop|turn off|switch off|clear",
    .time = "what time|the time|time is it", .battery = "battery|charge",
    .messages = "messages|message|texts|text|sms",
    .send = "text|message|send a message to|send a text to|send an sms to|send message to|write to",
    .saying = "saying|that says|that|to say",
    .call = "call|phone|ring|dial",
    .open = "open|launch|start",
    .at = "at|for", .pm = "pm|p m|in the evening|tonight|in the afternoon", .am = "am|a m|in the morning",
    .minutes = "minute|minutes|min|mins", .hours = "hour|hours", .seconds = "second|seconds|sec|secs",
    .half_hour = "half an hour|half hour", .one = "a|an",
    .drop = "to|the|my|app|application",
  },
  [DE] = {
    .answer = "annehmen|nimm an|nimm ab|rangehen|abheben|heb ab|antworte|annehmen",
    .decline = "ablehnen|lehne ab|lehn ab|abweisen|wegdrucken",
    .hangup = "auflegen|leg auf|lege auf|beende den anruf|anruf beenden|gesprach beenden",
    .did = "was hast du gemacht|was hast du gerade gemacht|was hast du getan|was hast du gerade getan"
           "|was war das letzte",
    .undo = "ruckgangig|mach das ruckgangig|nimm das zuruck",
    .undo_bare = "",
    .wifi = "wlan|wifi|wi fi", .bluetooth = "bluetooth",
    .on = "an|ein|einschalten|anschalten|aktivieren|schalte * ein|schalte * an",
    .off = "aus|ausschalten|abschalten|deaktivieren",
    .timer = "timer|countdown", .alarm = "wecker|weck mich|wecke mich|alarm",
    .cancel = "losch|losche|loschen|entfern|entferne|entfernen|stopp|stoppe|stoppen|abbrechen|brich|aus|beende",
    .time = "wie spat|uhrzeit|wie viel uhr|wieviel uhr", .battery = "akku|batterie|ladestand",
    .messages = "nachrichten|nachricht|sms",
    .send = "schreib|schreibe|sms an|nachricht an|schick|schicke",
    .saying = "dass|mit dem text|mit|und sag",
    .call = "ruf|rufe|anrufen|telefoniere mit",
    .open = "offne|offnen|starte|starten|mach * auf",
    .at = "um|fur|auf", .pm = "abends|am abend|nachmittags|am nachmittag", .am = "morgens|fruh|am morgen",
    .minutes = "minute|minuten|min", .hours = "stunde|stunden", .seconds = "sekunde|sekunden|sek",
    .half_hour = "halbe stunde", .one = "ein|einen",
    .drop = "an|den|die|das|dem|der|app|bitte",
  },
  [ES] = {
    .answer = "contesta|contestar|responde|responder|acepta la llamada|aceptar la llamada|coge|cogela",
    .decline = "rechaza|rechazar|rechazala",
    .hangup = "cuelga|colgar|termina la llamada|terminar la llamada",
    .did = "que hiciste|que has hecho|que acabas de hacer|que fue lo ultimo",
    .undo = "deshaz|deshacer|deshazlo",
    .undo_bare = "",
    .wifi = "wifi|wi fi", .bluetooth = "bluetooth",
    .on = "enciende|encender|activa|activar|pon", .off = "apaga|apagar|desactiva|desactivar|quita",
    .timer = "temporizador|timer", .alarm = "alarma|alarmas|despiertame|despertador",
    .cancel = "cancela|cancelar|borra|borrar|elimina|eliminar|quita|quitar|para|parar|apaga|detén|deten",
    .time = "que hora|hora es", .battery = "bateria|carga",
    .messages = "mensajes|mensaje|sms",
    .send = "escribe a|escribele a|manda un mensaje a|envia un mensaje a|manda un sms a|envia un sms a",
    .saying = "que diga|diciendo|que",
    .call = "llama a|llamar a|llama al|marca a",
    .open = "abre|abrir|inicia|iniciar",
    .at = "a las|para las|a la", .pm = "de la tarde|de la noche|por la tarde|por la noche",
    .am = "de la manana|por la manana|de la madrugada",
    .minutes = "minuto|minutos|min", .hours = "hora|horas", .seconds = "segundo|segundos",
    .half_hour = "media hora", .one = "un|una",
    .drop = "a|al|la|el|los|las|app|aplicacion|de",
  },
  [FR] = {
    .answer = "reponds|repondre|decroche|decrocher|accepte l appel|accepter l appel",
    .decline = "refuse|refuser|rejette|rejeter|refuse l appel",
    .hangup = "raccroche|raccrocher|termine l appel|terminer l appel|mets fin a l appel",
    .did = "qu est ce que tu as fait|qu as tu fait|qu est ce que tu viens de faire|qu as tu fait a l instant",
    .undo = "annule ca|annuler ca|annule le dernier|annule la derniere|defais|defaire|reviens en arriere",
    .undo_bare = "annule|annuler",
    .wifi = "wifi|wi fi", .bluetooth = "bluetooth",
    .on = "allume|allumer|active|activer|mets", .off = "eteins|eteindre|desactive|desactiver|coupe|couper",
    .timer = "minuteur|minuterie|timer|compte a rebours", .alarm = "reveil|reveils|alarme|alarmes|reveille moi",
    .cancel = "annule|annuler|supprime|supprimer|efface|effacer|arrete|arreter|enleve|enlever|desactive",
    .time = "quelle heure|l heure|heure est il", .battery = "batterie|charge",
    .messages = "messages|message|sms|textos",
    .send = "ecris a|ecrire a|envoie un message a|envoie un sms a|envoyer un message a|ecris un message a",
    .saying = "disant|qui dit|pour dire|que",
    .call = "appelle|appeler|telephone a|compose",
    .open = "ouvre|ouvrir|lance|lancer|demarre",
    .at = "a|pour", .pm = "du soir|de l apres midi|ce soir", .am = "du matin|ce matin",
    .minutes = "minute|minutes|min", .hours = "heure|heures", .seconds = "seconde|secondes",
    .half_hour = "demi heure", .one = "un|une",
    .drop = "a|au|l|la|le|les|appli|application|de",
  },
  [IT] = {
    .answer = "rispondi|rispondere|accetta la chiamata|accettare la chiamata",
    .decline = "rifiuta|rifiutare|rifiutala",
    .hangup = "riattacca|riattaccare|riaggancia|chiudi la chiamata|termina la chiamata|metti giu",
    .did = "cosa hai fatto|che hai fatto|che cosa hai fatto|cosa hai appena fatto|qual e l ultima cosa",
    .undo = "annulla quello|annulla l ultima|annulla l ultimo|torna indietro",
    .undo_bare = "annulla|annullare",
    .wifi = "wifi|wi fi", .bluetooth = "bluetooth",
    .on = "accendi|accendere|attiva|attivare", .off = "spegni|spegnere|disattiva|disattivare",
    .timer = "timer|conto alla rovescia", .alarm = "sveglia|sveglie|svegliami|allarme",
    .cancel = "cancella|cancellare|elimina|eliminare|annulla|annullare|ferma|fermare|togli|togliere|disattiva",
    .time = "che ore|che ora|ore sono", .battery = "batteria|carica",
    .messages = "messaggi|messaggio|sms",
    .send = "scrivi a|scrivi ad|scrivere a|manda un messaggio a|invia un messaggio a|manda un sms a",
    .saying = "che dice|dicendo|per dire|che",
    .call = "chiama|chiamare|telefona a",
    .open = "apri|aprire|avvia|avviare|lancia",
    .at = "alle|per le|all", .pm = "di sera|del pomeriggio|stasera", .am = "di mattina|del mattino|stamattina",
    .minutes = "minuto|minuti|min", .hours = "ora|ore", .seconds = "secondo|secondi",
    .half_hour = "mezz ora|mezzora|mezza ora", .one = "un|una|uno",
    .drop = "a|ad|al|la|il|lo|l|app|applicazione|di",
  },
  [RU] = {
    .answer = "ответь|ответить|прими|принять|возьми трубку",
    .decline = "отклони|отклонить|сбрось|сбросить",
    .hangup = "положи трубку|заверши звонок|завершить звонок|повесь трубку",
    .did = "что ты сделал|что ты сейчас сделал|что ты только что сделал|что ты сделала",
    .undo = "отмени это|отмени последнее|верни как было",
    .undo_bare = "отмени|отменить",
    .wifi = "wifi|wi fi|вайфай|вай фай|wi|фай", .bluetooth = "bluetooth|блютуз|блютус",
    .on = "включи|включить|включай", .off = "выключи|выключить|отключи|отключить",
    .timer = "таймер|таймера", .alarm = "будильник|будильника|будильники|разбуди",
    .cancel = "отмени|отменить|удали|удалить|выключи|выключить|убери|убрать|останови|остановить|сбрось",
    .time = "который час|сколько времени|какое время|время", .battery = "батарея|батареи|заряд|аккумулятор",
    .messages = "сообщения|сообщение|сообщений|смс|эсэмэс",
    .send = "напиши|написать|отправь сообщение|отправь смс|пошли сообщение|пошли смс",
    .saying = "что|с текстом",
    .call = "позвони|позвонить|набери|звони",
    .open = "открой|открыть|запусти|запустить",
    .at = "на|в", .pm = "вечера|вечером|дня", .am = "утра|утром",
    .minutes = "минуту|минуты|минут|мин", .hours = "час|часа|часов", .seconds = "секунду|секунды|секунд",
    .half_hour = "полчаса", .one = "",
    .drop = "приложение",
  },
  /* folded, so with no apostrophe; "включи" and "відміни" are said as much as "увімкни" and "скасуй" */
  [UK] = {
    .answer = "відповідай|відповісти|прийми|прийняти|прийми дзвінок|візьми слухавку|візьми трубку|підніми слухавку",
    .decline = "відхили|відхилити|скинь|скинути",
    .hangup = "поклади слухавку|поклади трубку|заверши дзвінок|завершити дзвінок|заверши виклик|заверши розмову",
    .did = "що ти зробив|що ти щойно зробив|що ти зараз зробив|що ти зробила|що ти щойно зробила",
    .undo = "скасуй це|скасуй останнє|відміни це|відміни останнє|поверни як було",
    .undo_bare = "скасуй|скасувати|відміни",
    .wifi = "wifi|wi fi|вайфай|вай фай|wi|фай", .bluetooth = "bluetooth|блютуз|блютус",
    .on = "увімкни|ввімкни|увімкнути|ввімкнути|вмикай|включи|включити",
    .off = "вимкни|вимкнути|вимикай|виключи|виключити|відключи|відключити",
    .timer = "таймер|таймера", .alarm = "будильник|будильника|будильники|розбуди|збуди",
    .cancel = "скасуй|скасувати|відміни|видали|видалити|вимкни|вимкнути|прибери|прибрати|зупини|зупинити|скинь",
    .time = "котра година|котра зараз година|скільки часу|скільки зараз часу|який зараз час|час",
    .battery = "батарея|батареї|заряд|заряду|акумулятор",
    .messages = "повідомлення|повідомлень|смс|есемес|есемески",
    .send = "напиши повідомлення|напиши смс|напиши|написати|надішли повідомлення|надішли смс|відправ повідомлення|"
            "відправ смс",
    .saying = "що|текстом",
    .call = "подзвони|подзвонити|зателефонуй|зателефонувати|набери|дзвони",
    .open = "відкрий|відкрити|запусти|запустити",
    .at = "на|о|об|в|у", .pm = "вечора|увечері|ввечері|дня|пополудні", .am = "ранку|вранці|зранку",
    .minutes = "хвилину|хвилини|хвилин|хв", .hours = "годину|години|годин|год",
    .seconds = "секунду|секунди|секунд|сек",
    .half_hour = "пів години|півгодини", .one = "",
    .drop = "додаток|застосунок|програму|з|із",
  },
};


/* whether `w` is one of `list` ("a|b|c") */
static gboolean
in_list (const char *list, const char *w)
{
  g_auto (GStrv) each = g_strsplit (list, "|", -1);

  return w && g_strv_contains ((const char *const *) each, w);
}

/* minutes or seconds: what a timer's length is in ("sept heures" is a time, "sept minutes" is not) */
static gboolean
is_unit (Said *s, Word *w)
{
  const Words *ws = &WORDS[s->lang];

  return w && (in_list (ws->minutes, w->fold) || in_list (ws->seconds, w->fold));
}

/* "h", "uhr", "heures", "ore", "horas", "часов", "годині", "o" (of "o'clock"): the word after an hour */
static gboolean
is_hour_word (Word *w)
{
  return w && w->number < 0 && (!strcmp (w->fold, "h") || !strcmp (w->fold, "uhr") || !strcmp (w->fold, "o")
                                || g_str_has_prefix (w->fold, "heure") || !strcmp (w->fold, "ore")
                                || g_str_has_prefix (w->fold, "hora") || g_str_has_prefix (w->fold, "час")
                                || g_str_has_prefix (w->fold, "годин"));
}

/* a "don't" before word `upto`: "don't answer" is no command to answer */
static gboolean
negated (Said *s, guint upto)
{
  static const char *const NOT[N_LANG] = {
    [EN] = "don t|do not|not|never|dont", [DE] = "nicht|nein|kein|keine", [ES] = "no|nunca",
    [FR] = "ne|pas|n|jamais", [IT] = "non|mai", [RU] = "не|нет", [UK] = "не|ні",
  };
  int at = find_any (s, NOT[s->lang], NULL);

  return at >= 0 && (guint) at < upto;
}

/* the time in `s`, as HH:MM: "6:30", "6 30", "seven thirty pm", "halb sieben", "7 y media", "sept heures et demie",
 * "7 e mezza", "half past six"; FALSE when there is none */
static gboolean
time_in (Said *s, char **out)
{
  const Words *ws = &WORDS[s->lang];
  int hour = -1, minute = 0, at;
  guint after = 0, end;

  /* "half past six", "quarter to seven", "halb sieben", "viertel nach sieben" */
  if (s->lang == EN && (at = find_any (s, "half past|quarter past|quarter to", &end)) >= 0 && word (s, end)
      && word (s, end)->number > 0 && word (s, end)->number < 24)
    {
      hour = word (s, end)->number;
      if (!strcmp (word (s, at)->fold, "half"))
        minute = 30;
      else if (!strcmp (word (s, at + 1)->fold, "to"))
        minute = 45, hour = (hour + 23) % 24;
      else
        minute = 15;
    }
  else if (s->lang == DE && (at = find_any (s, "halb|viertel nach|viertel vor", &end)) >= 0 && word (s, end)
           && word (s, end)->number > 0 && word (s, end)->number < 24)
    {
      hour = word (s, end)->number;
      if (!strcmp (word (s, at)->fold, "halb"))
        hour = (hour + 23) % 24, minute = 30;
      else if (!strcmp (word (s, at + 1)->fold, "vor"))
        hour = (hour + 23) % 24, minute = 45;
      else
        minute = 15;
    }
  /* "пів на восьму" (7:30), "чверть на восьму" (7:15): of the hour that has begun */
  else if (s->lang == UK && (at = find_any (s, "пів на|чверть на", &end)) >= 0 && word (s, end)
           && word (s, end)->number > 0 && word (s, end)->number < 24)
    {
      hour = (word (s, end)->number + 23) % 24;
      minute = !strcmp (word (s, at)->fold, "пів") ? 30 : 15;
    }
  for (guint i = 0; i < s->words->len && hour < 0; i++)
    {
      Word *a = word (s, i);
      int h, m;
      guint j;

      if (strchr (a->fold, ':') && sscanf (a->fold, "%d:%d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60)
        {
          hour = h, minute = m, after = i + 1;
          break;
        }
      /* a timer's length ("10 minutes") is not a time */
      if (a->number < 0 || a->number > 23 || is_unit (s, word (s, i + 1)))
        continue;
      hour = a->number, after = j = i + 1;
      if (is_hour_word (word (s, j)))
        j++;
      if (word (s, j) && (!strcmp (word (s, j)->fold, "e") || !strcmp (word (s, j)->fold, "y")
                          || !strcmp (word (s, j)->fold, "clock")) && word (s, j + 1) && word (s, j + 1)->number >= 0)
        j++;
      if (word (s, j) && word (s, j)->number >= 0 && word (s, j)->number < 60 && !is_unit (s, word (s, j + 1)))
        minute = word (s, j)->number, after = j + 1;
    }
  if (hour < 0)
    return FALSE;
  if (minute == 0 && after)
    {
      /* "7 y media", "7 et demie", "7 e mezza", "7 y cuarto", "7 menos cuarto" just after the hour */
      if ((at = find_any (s, "y media|et demie|e mezza|e mezzo", &end)) >= 0 && at <= (int) after + 1)
        minute = 30;
      else if ((at = find_any (s, "y cuarto|et quart|e un quarto|e quarto", &end)) >= 0 && at <= (int) after + 1)
        minute = 15;
      else if ((at = find_any (s, "menos cuarto|moins le quart|moins quart|meno un quarto|meno quarto", &end)) >= 0
               && at <= (int) after + 1)
        minute = 45, hour = (hour + 23) % 24;
    }
  if (hour < 12 && has (s, ws->pm))
    hour += 12;
  else if (hour == 12 && has (s, ws->am))
    hour = 0;
  *out = g_strdup_printf ("%02d:%02d", hour, minute);
  return TRUE;
}

/* a timer's length in seconds: "10 minutes", "an hour 20 minutes", "half an hour", "полчаса"; 0 for none */
static int
length_in (Said *s)
{
  const Words *ws = &WORDS[s->lang];
  int total = has (s, ws->half_hour) ? 30 * 60 : 0;

  for (guint i = 1; i < s->words->len; i++)
    {
      Word *unit = word (s, i), *before = word (s, i - 1);
      int scale = in_list (ws->minutes, unit->fold) ? 60 : in_list (ws->hours, unit->fold) ? 3600
                  : in_list (ws->seconds, unit->fold) ? 1 : 0;
      int n = before->number;

      if (!scale)
        continue;
      if (n < 0 && *ws->one && in_list (ws->one, before->fold))
        n = 1;
      if (n > 0)
        total += n * scale;
    }
  /* "полчаса" is one word: also an hour word's prefix, so the hours above did not count it */
  return total;
}

/* the name after word `from`: the words up to `to` (or the end), the little words before it dropped */
static char *
name_from (Said *s, guint from, guint to)
{
  const Words *ws = &WORDS[s->lang];

  while (from < to && from < s->words->len && in_list (ws->drop, word (s, from)->fold))
    from++;
  while (to > from && to <= s->words->len && in_list (ws->drop, word (s, to - 1)->fold))
    to--;
  return span (s, from, to);
}

static char *
args_of (JsonBuilder *b)
{
  g_autoptr (JsonNode) root = json_builder_get_root (b);

  return json_to_string (root, FALSE);
}

static char *
one_string (const char *key, const char *value)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();

  json_builder_begin_object (b);
  if (key)
    {
      json_builder_set_member_name (b, key);
      json_builder_add_string_value (b, value);
    }
  json_builder_end_object (b);
  return args_of (b);
}

char *
dictate_offline_normalize (const char *language, const char *said)
{
  g_autoptr (Said) s = said_new (lang_of (language), said);
  GString *out = g_string_new (NULL);

  for (guint i = 0; i < s->words->len; i++)
    {
      if (out->len)
        g_string_append_c (out, ' ');
      if (word (s, i)->number >= 0)
        g_string_append_printf (out, "%d", word (s, i)->number);
      else
        g_string_append (out, word (s, i)->fold);
    }
  return g_string_free (out, FALSE);
}

char *
dictate_offline_parse (const char *language, const char *said, char **arguments)
{
  g_autoptr (Said) s = said_new (lang_of (language), said);
  const Words *ws = &WORDS[s->lang];
  g_autofree char *time = NULL;
  gboolean alarm, timer, cancel;
  guint end, cut;
  int at;

  *arguments = NULL;
  if (!s->words->len)
    return NULL;
  /* a call: declined (maybe with a text after it), answered, hung up; "don't" before it, none of them */
  if ((at = find_any (s, ws->decline, &end)) >= 0)
    {
      if (negated (s, at + 1))
        return NULL;
      g_autoptr (JsonBuilder) b = json_builder_new ();
      int t = find_any (s, ws->send, &cut);

      json_builder_begin_object (b);
      if (t > at)
        {
          int saying = find_any (s, ws->saying, &end);
          g_autofree char *text = rest (s, saying > t ? end : cut);
          if (text)
            {
              json_builder_set_member_name (b, "text");
              json_builder_add_string_value (b, text);
            }
        }
      json_builder_end_object (b);
      *arguments = args_of (b);
      return g_strdup ("decline_call");
    }
  if ((at = find_any (s, ws->hangup, NULL)) >= 0)
    {
      if (negated (s, at + 1))
        return NULL;
      *arguments = one_string ("action", "hang_up");
      return g_strdup ("call_control");
    }
  if ((at = find_any (s, ws->answer, NULL)) >= 0)
    {
      if (negated (s, at + 1))
        return NULL;
      *arguments = one_string (NULL, NULL);
      return g_strdup ("answer_call");
    }
  if (has (s, ws->did))
    {
      *arguments = one_string (NULL, NULL);
      return g_strdup ("get_action_log");
    }
  alarm = has (s, ws->alarm) || (slavic (s) && find_stem (s, "будильник") >= 0);
  timer = has (s, ws->timer) || (slavic (s) && find_stem (s, "таймер") >= 0);
  if (has (s, ws->undo) || (*ws->undo_bare && !alarm && !timer && word (s, 0) && in_list (ws->undo_bare,
                                                                                            word (s, 0)->fold)))
    {
      *arguments = one_string (NULL, NULL);
      return g_strdup ("undo_last_action");
    }
  /* Wi-Fi or Bluetooth on or off */
  {
    gboolean wifi = has (s, ws->wifi), bt = has (s, ws->bluetooth);
    if (wifi || bt)
      {
        gboolean off = has (s, ws->off), on = has (s, ws->on);
        g_autoptr (JsonBuilder) b = json_builder_new ();

        if (!off && !on)
          return NULL;
        json_builder_begin_object (b);
        json_builder_set_member_name (b, "radio");
        json_builder_add_string_value (b, wifi ? "wifi" : "bluetooth");
        json_builder_set_member_name (b, "on");
        /* "turn off" has "turn" … "off"; "ausschalten" is off even with "an" in it somewhere */
        json_builder_add_boolean_value (b, !off);
        json_builder_end_object (b);
        *arguments = args_of (b);
        return g_strdup ("set_wifi_bluetooth");
      }
  }
  cancel = has (s, ws->cancel);
  if (timer)
    {
      int seconds = length_in (s);
      if (cancel)
        {
          *arguments = one_string (NULL, NULL);
          return g_strdup ("cancel_timer");
        }
      if (seconds > 0)
        {
          g_autoptr (JsonBuilder) b = json_builder_new ();
          json_builder_begin_object (b);
          json_builder_set_member_name (b, "minutes");
          json_builder_add_int_value (b, seconds / 60);
          if (seconds % 60)
            {
              json_builder_set_member_name (b, "seconds");
              json_builder_add_int_value (b, seconds % 60);
            }
          json_builder_end_object (b);
          *arguments = args_of (b);
          return g_strdup ("set_timer");
        }
      *arguments = one_string (NULL, NULL);
      return g_strdup ("get_alarms");
    }
  if (alarm)
    {
      gboolean timed = time_in (s, &time);
      if (cancel)
        {
          *arguments = timed ? one_string ("time", time) : one_string (NULL, NULL);
          return g_strdup ("cancel_alarm");
        }
      if (timed)
        {
          *arguments = one_string ("time", time);
          return g_strdup ("set_alarm");
        }
      *arguments = one_string (NULL, NULL);
      return g_strdup ("get_alarms");
    }
  /* "text Anna saying I'm on my way": before "call" ("send a message" has no "call", but "messages" does) */
  if ((at = find_any (s, ws->send, &cut)) >= 0 && (at == 0 || s->lang != EN || strcmp (word (s, at)->fold, "text")))
    {
      int saying = -1;
      guint after = 0;
      g_autoptr (JsonBuilder) b = json_builder_new ();
      g_autofree char *to = NULL, *text = NULL;

      for (guint i = cut + 1; i < s->words->len && saying < 0; i++)
        if (in_list (ws->saying, word (s, i)->fold))
          saying = i, after = i + 1;
      /* two-word connectors: "that says", "que diga", "qui dit", "che dice", "с текстом" */
      if (saying >= 0 && word (s, after) && in_list ("says|diga|dit|dice|текстом|text", word (s, after)->fold))
        after++;
      to = name_from (s, cut, saying >= 0 ? (guint) saying : s->words->len);
      text = saying >= 0 ? rest (s, after) : NULL;
      /* "read my messages" is not a message to "my" */
      if (to && !in_list ("me|my|mir|meine|mis|mes|miei|mie|мне|мои|мені|мої",
                          word (s, cut) ? word (s, cut)->fold : ""))
        {
          json_builder_begin_object (b);
          json_builder_set_member_name (b, "to");
          json_builder_add_string_value (b, to);
          if (text)
            {
              json_builder_set_member_name (b, "text");
              json_builder_add_string_value (b, text);
            }
          json_builder_end_object (b);
          *arguments = args_of (b);
          return g_strdup ("propose_message");
        }
    }
  if (has (s, ws->messages) || (s->lang == RU && find_stem (s, "сообщен|смс") >= 0)
      || (s->lang == UK && find_stem (s, "повідомлен|смс|есемес") >= 0))
    {
      *arguments = one_string (NULL, NULL);
      return g_strdup ("read_messages");
    }
  if ((at = find_any (s, ws->call, &cut)) >= 0)
    {
      /* German: "ruf Anna an" */
      guint to = s->words->len;
      g_autofree char *who = NULL;

      if (s->lang == DE && to > cut && !strcmp (word (s, to - 1)->fold, "an"))
        to--;
      who = name_from (s, cut, to);
      if (!who && s->lang == DE && at > 0)
        who = name_from (s, 0, at);
      if (who && !in_list ("me|him|her|them|mich|ihn|sie|me|lo|la|le|lui|leur|mi|gli|меня|ему|ей|им|мене|мені|йому|"
                           "їй|їм", who))
        {
          *arguments = one_string ("to", who);
          return g_strdup ("propose_call");
        }
      return NULL;
    }
  if ((at = find_any (s, ws->open, &cut)) >= 0)
    {
      g_autofree char *app = name_from (s, cut, s->words->len);
      if (s->lang == DE && app && g_str_has_suffix (app, " auf"))
        app[strlen (app) - 4] = '\0';
      if (app)
        {
          *arguments = one_string ("name", app);
          return g_strdup ("open_app");
        }
      return NULL;
    }
  if (has (s, ws->battery) || (slavic (s) && find_stem (s, "батаре|заряд|акумулятор") >= 0))
    {
      *arguments = one_string (NULL, NULL);
      return g_strdup ("get_battery");
    }
  if (has (s, ws->time) || (s->lang == DE && find (s, "uhr ist") >= 0))
    {
      *arguments = one_string (NULL, NULL);
      return g_strdup ("get_time");
    }
  return NULL;
}

/* ---------------- the replies ---------------- */

typedef struct {
  const char *notice, *unknown, *failed, *time, *battery, *charging, *alarm_set, *alarm_gone, *alarms, *no_alarms,
             *off, *timers, *no_timers, *timer_set, *timer_gone, *minutes, *radio_on, *radio_off, *wifi, *app,
             *call_card, *message_card, *message_text, *messages, *no_messages, *from, *undone, *no_undo, *did,
             *did_nothing, *answered, *declined, *declined_text, *hung_up;
  /* what an action in the log was, by tool */
  const char *did_alarm, *did_alarm_gone, *did_timer, *did_timer_gone, *did_radio, *did_app, *did_call,
             *did_message, *did_undo, *did_answer, *did_decline, *did_call_control;
} Replies;

static const Replies REPLIES[N_LANG] = {
  [EN] = {
    "I can't reach the server, so I'm working offline with the basics.",
    "Offline I can tell the time and the battery, set alarms and timers, switch Wi-Fi and Bluetooth, open apps, call, "
    "text, and read your messages.",
    "That didn't work.", "It's %s.", "The battery is at %d percent%s.", ", charging",
    "Alarm set for %s. Say undo to remove it.", "The %s alarm is deleted. Say undo to put it back.",
    "Your alarms: %s.", "You have no alarms.", "off", "Timers running: %s.", "No timer is running.",
    "Timer set for %s. Say undo to stop it.", "The timer is stopped. Say undo to start it again.", "%d minutes",
    "%s is on. Say undo to switch it back.", "%s is off. Say undo to switch it back.", "Wi-Fi", "Opening %s.",
    "The call to %s is ready: tap Call to start it.", "The message to %s is ready: tap Send to send it.",
    "What should the message say? Say, for example: text Anna saying I'm on my way.",
    "Unread messages: %d.", "No new messages.", "The newest, from %s: %s", "Undone.", "There's nothing to undo.",
    "The last thing I did was %s.", "I haven't done anything yet.", "Answered.", "Declined.",
    "Declined. The message to %s is ready: tap Send to send it.", "Hung up.",
    "set an alarm", "delete an alarm", "start a timer", "stop a timer", "switch Wi-Fi or Bluetooth",
    "open an app", "get a call ready", "get a message ready", "undo the last thing", "answer a call",
    "decline a call", "change the call",
  },
  [DE] = {
    "Ich erreiche den Server nicht und arbeite offline, nur mit dem Nötigsten.",
    "Offline kann ich die Uhrzeit und den Akku sagen, Wecker und Timer stellen, WLAN und Bluetooth schalten, Apps "
    "öffnen, anrufen, Nachrichten schreiben und vorlesen.",
    "Das hat nicht geklappt.", "Es ist %s Uhr.", "Der Akku hat %d Prozent%s.", " und lädt",
    "Wecker auf %s gestellt. Sag „rückgängig“, um ihn zu löschen.",
    "Der Wecker um %s ist gelöscht. Sag „rückgängig“, um ihn zurückzuholen.",
    "Deine Wecker: %s.", "Du hast keine Wecker.", "aus", "Laufende Timer: %s.", "Es läuft kein Timer.",
    "Timer auf %s gestellt. Sag „rückgängig“, um ihn zu stoppen.",
    "Der Timer ist gestoppt. Sag „rückgängig“, um ihn wieder zu starten.", "%d Minuten",
    "%s ist an. Sag „rückgängig“, um es zurückzustellen.", "%s ist aus. Sag „rückgängig“, um es zurückzustellen.",
    "WLAN", "Ich öffne %s.", "Der Anruf an %s ist bereit: Tippe auf Anrufen.",
    "Die Nachricht an %s ist bereit: Tippe auf Senden.",
    "Was soll in der Nachricht stehen? Sag zum Beispiel: Schreib Anna, dass ich unterwegs bin.",
    "Ungelesene Nachrichten: %d.", "Keine neuen Nachrichten.", "Die neueste, von %s: %s", "Rückgängig gemacht.",
    "Es gibt nichts rückgängig zu machen.", "Zuletzt habe ich %s.", "Ich habe noch nichts getan.", "Angenommen.",
    "Abgelehnt.", "Abgelehnt. Die Nachricht an %s ist bereit: Tippe auf Senden.", "Aufgelegt.",
    "einen Wecker gestellt", "einen Wecker gelöscht", "einen Timer gestartet", "einen Timer gestoppt",
    "WLAN oder Bluetooth geschaltet", "eine App geöffnet", "einen Anruf vorbereitet", "eine Nachricht vorbereitet",
    "das Letzte rückgängig gemacht", "einen Anruf angenommen", "einen Anruf abgelehnt", "den Anruf geändert",
  },
  [ES] = {
    "No puedo conectar con el servidor, así que funciono sin conexión, solo con lo básico.",
    "Sin conexión puedo decirte la hora y la batería, poner alarmas y temporizadores, activar el Wi-Fi y el "
    "Bluetooth, abrir apps, llamar, escribir y leer tus mensajes.",
    "No ha funcionado.", "Son las %s.", "La batería está al %d por ciento%s.", " y cargando",
    "Alarma puesta a las %s. Di «deshacer» para quitarla.",
    "He quitado la alarma de las %s. Di «deshacer» para recuperarla.",
    "Tus alarmas: %s.", "No tienes alarmas.", "desactivada", "Temporizadores en marcha: %s.",
    "No hay ningún temporizador en marcha.", "Temporizador de %s. Di «deshacer» para pararlo.",
    "He parado el temporizador. Di «deshacer» para reanudarlo.", "%d minutos",
    "%s activado. Di «deshacer» para volver atrás.", "%s desactivado. Di «deshacer» para volver atrás.", "Wi-Fi",
    "Abriendo %s.", "La llamada a %s está lista: toca Llamar.", "El mensaje para %s está listo: toca Enviar.",
    "¿Qué debe decir el mensaje? Di, por ejemplo: escribe a Anna que voy de camino.",
    "Mensajes sin leer: %d.", "No hay mensajes nuevos.",
    "El más reciente, de %s: %s", "Deshecho.", "No hay nada que deshacer.",
    "Lo último que hice fue %s.", "Todavía no he hecho nada.", "Contestada.", "Rechazada.",
    "Rechazada. El mensaje para %s está listo: toca Enviar.", "Colgado.",
    "poner una alarma", "quitar una alarma", "poner un temporizador", "parar un temporizador",
    "cambiar el Wi-Fi o el Bluetooth", "abrir una app", "preparar una llamada", "preparar un mensaje",
    "deshacer lo último", "contestar una llamada", "rechazar una llamada", "cambiar la llamada",
  },
  [FR] = {
    "Je n'arrive pas à joindre le serveur, je fonctionne hors ligne avec l'essentiel.",
    "Hors ligne, je peux donner l'heure et la batterie, régler des réveils et des minuteurs, activer le Wi-Fi et le "
    "Bluetooth, ouvrir des applis, appeler, écrire et lire vos messages.",
    "Ça n'a pas marché.", "Il est %s.", "La batterie est à %d pour cent%s.", ", en charge",
    "Réveil réglé à %s. Dites « annuler » pour le supprimer.",
    "Le réveil de %s est supprimé. Dites « annuler » pour le remettre.",
    "Vos réveils : %s.", "Vous n'avez aucun réveil.", "désactivé", "Minuteurs en cours : %s.",
    "Aucun minuteur en cours.", "Minuteur de %s lancé. Dites « annuler » pour l'arrêter.",
    "Le minuteur est arrêté. Dites « annuler » pour le relancer.", "%d minutes",
    "%s est activé. Dites « annuler » pour revenir en arrière.",
    "%s est désactivé. Dites « annuler » pour revenir en arrière.", "Le Wi-Fi", "J'ouvre %s.",
    "L'appel à %s est prêt : touchez Appeler.", "Le message pour %s est prêt : touchez Envoyer.",
    "Que doit dire le message ? Dites par exemple : écris à Anna que j'arrive.",
    "Messages non lus : %d.", "Aucun nouveau message.",
    "Le plus récent, de %s : %s", "C'est annulé.", "Il n'y a rien à annuler.",
    "La dernière chose que j'ai faite : %s.", "Je n'ai encore rien fait.", "Appel pris.", "Appel refusé.",
    "Appel refusé. Le message pour %s est prêt : touchez Envoyer.", "Raccroché.",
    "régler un réveil", "supprimer un réveil", "lancer un minuteur", "arrêter un minuteur",
    "changer le Wi-Fi ou le Bluetooth", "ouvrir une appli", "préparer un appel", "préparer un message",
    "annuler la dernière action", "prendre un appel", "refuser un appel", "changer l'appel",
  },
  [IT] = {
    "Non riesco a raggiungere il server, quindi lavoro offline con le funzioni di base.",
    "Offline posso dirti l'ora e la batteria, impostare sveglie e timer, gestire Wi-Fi e Bluetooth, aprire app, "
    "chiamare, scrivere e leggere i messaggi.",
    "Non ha funzionato.", "Sono le %s.", "La batteria è al %d per cento%s.", ", in carica",
    "Sveglia impostata alle %s. Di' «annulla» per toglierla.",
    "Ho tolto la sveglia delle %s. Di' «annulla» per rimetterla.",
    "Le tue sveglie: %s.", "Non hai sveglie.", "disattivata", "Timer in corso: %s.", "Nessun timer in corso.",
    "Timer di %s avviato. Di' «annulla» per fermarlo.", "Ho fermato il timer. Di' «annulla» per farlo ripartire.",
    "%d minuti", "%s è attivo. Di' «annulla» per tornare indietro.",
    "%s è spento. Di' «annulla» per tornare indietro.", "Il Wi-Fi", "Apro %s.",
    "La chiamata a %s è pronta: tocca Chiama.", "Il messaggio per %s è pronto: tocca Invia.",
    "Cosa deve dire il messaggio? Di', per esempio: scrivi ad Anna che arrivo.",
    "Messaggi non letti: %d.", "Nessun messaggio nuovo.",
    "Il più recente, da %s: %s", "Annullato.", "Non c'è niente da annullare.",
    "L'ultima cosa che ho fatto: %s.", "Non ho ancora fatto niente.", "Risposto.", "Rifiutata.",
    "Rifiutata. Il messaggio per %s è pronto: tocca Invia.", "Ho riattaccato.",
    "impostare una sveglia", "togliere una sveglia", "avviare un timer", "fermare un timer",
    "cambiare il Wi-Fi o il Bluetooth", "aprire un'app", "preparare una chiamata", "preparare un messaggio",
    "annullare l'ultima azione", "rispondere a una chiamata", "rifiutare una chiamata", "cambiare la chiamata",
  },
  [RU] = {
    "Сервер недоступен, поэтому я работаю офлайн и умею только самое нужное.",
    "Офлайн я могу сказать время и заряд, ставить будильники и таймеры, включать Wi-Fi и Bluetooth, открывать "
    "приложения, звонить, писать и читать сообщения.",
    "Не получилось.", "Сейчас %s.", "Заряд батареи %d процентов%s.", ", идёт зарядка",
    "Будильник на %s. Скажите «отмени», чтобы убрать его.",
    "Будильник на %s удалён. Скажите «отмени», чтобы вернуть его.",
    "Ваши будильники: %s.", "Будильников нет.", "выключен", "Идут таймеры: %s.", "Таймеров нет.",
    "Таймер на %s. Скажите «отмени», чтобы остановить его.",
    "Таймер остановлен. Скажите «отмени», чтобы запустить его снова.", "%d мин",
    "%s включён. Скажите «отмени», чтобы вернуть как было.",
    "%s выключен. Скажите «отмени», чтобы вернуть как было.", "Wi-Fi", "Открываю %s.",
    "Звонок готов, %s: нажмите «Позвонить».", "Сообщение готово, %s: нажмите «Отправить».",
    "Что написать? Скажите, например: напиши Анне, что я еду.",
    "Непрочитанных сообщений: %d.", "Новых сообщений нет.", "Последнее, от %s: %s", "Отменено.", "Отменять нечего.",
    "Последнее, что я сделал: %s.", "Я пока ничего не делал.", "Ответил.", "Отклонил.",
    "Отклонил. Сообщение готово, %s: нажмите «Отправить».", "Положил трубку.",
    "поставил будильник", "удалил будильник", "запустил таймер", "остановил таймер",
    "переключил Wi-Fi или Bluetooth", "открыл приложение", "подготовил звонок", "подготовил сообщение",
    "отменил последнее действие", "ответил на звонок", "отклонил звонок", "изменил звонок",
  },
  /* the battery and a timer's minutes are numbers after a colon: the voice says "52%" and "5 хв" with no agreement
   * ("п'ятдесят два відсоток"), and "хв" as its letters */
  [UK] = {
    "Сервер недоступний, тож я працюю офлайн і вмію лише найнеобхідніше.",
    "Офлайн я можу сказати, котра година і який заряд батареї, ставити будильники й таймери, вмикати Wi-Fi і "
    "Bluetooth, відкривати застосунки, телефонувати, писати й читати повідомлення.",
    "Не вийшло.", "Зараз %s.", "Заряд батареї у відсотках: %d%s.", ", заряджається",
    "Будильник на %s. Скажіть «скасуй», щоб прибрати його.",
    "Будильник на %s видалено. Скажіть «скасуй», щоб повернути його.",
    "Ваші будильники: %s.", "Будильників немає.", "вимкнено", "Працюють таймери: %s.", "Таймерів немає.",
    "Таймер запущено, хвилин: %s. Скажіть «скасуй», щоб зупинити його.",
    "Таймер зупинено. Скажіть «скасуй», щоб запустити його знову.", "%d",
    "%s увімкнено. Скажіть «скасуй», щоб повернути як було.",
    "%s вимкнено. Скажіть «скасуй», щоб повернути як було.", "Wi-Fi", "Відкриваю %s.",
    "Дзвінок готовий, %s: натисніть «Зателефонувати».", "Повідомлення готове, %s: натисніть «Надіслати».",
    "Що написати? Скажіть, наприклад: напиши Анні, що я їду.",
    "Непрочитаних повідомлень: %d.", "Нових повідомлень немає.", "Останнє, від %s: %s", "Скасовано.",
    "Нема чого скасовувати.", "Останнє, що я зробив: %s.", "Я ще нічого не робив.", "Відповів.", "Відхилив.",
    "Відхилив. Повідомлення готове, %s: натисніть «Надіслати».", "Поклав слухавку.",
    "поставив будильник", "видалив будильник", "запустив таймер", "зупинив таймер",
    "перемкнув Wi-Fi або Bluetooth", "відкрив застосунок", "підготував дзвінок", "підготував повідомлення",
    "скасував останню дію", "відповів на дзвінок", "відхилив дзвінок", "змінив дзвінок",
  },
};

const char *
dictate_offline_notice (const char *language)
{
  return REPLIES[lang_of (language)].notice;
}

static JsonObject *
parse_result (const char *json, JsonNode **keep)
{
  *keep = json ? json_from_string (json, NULL) : NULL;
  return *keep && JSON_NODE_HOLDS_OBJECT (*keep) ? json_node_get_object (*keep) : NULL;
}

static const char *
member (JsonObject *o, const char *name)
{
  return o && json_object_has_member (o, name) && JSON_NODE_HOLDS_VALUE (json_object_get_member (o, name))
         ? json_object_get_string_member (o, name) : NULL;
}

/* what the log's tool did, in the user's language */
static const char *
did_of (const Replies *r, const char *tool)
{
  static const struct { const char *tool; gsize offset; } DID[] = {
    { "set_alarm", G_STRUCT_OFFSET (Replies, did_alarm) },
    { "cancel_alarm", G_STRUCT_OFFSET (Replies, did_alarm_gone) },
    { "set_timer", G_STRUCT_OFFSET (Replies, did_timer) },
    { "cancel_timer", G_STRUCT_OFFSET (Replies, did_timer_gone) },
    { "set_wifi_bluetooth", G_STRUCT_OFFSET (Replies, did_radio) },
    { "open_app", G_STRUCT_OFFSET (Replies, did_app) },
    { "propose_call", G_STRUCT_OFFSET (Replies, did_call) },
    { "propose_message", G_STRUCT_OFFSET (Replies, did_message) },
    { "undo_last_action", G_STRUCT_OFFSET (Replies, did_undo) },
    { "answer_call", G_STRUCT_OFFSET (Replies, did_answer) },
    { "decline_call", G_STRUCT_OFFSET (Replies, did_decline) },
    { "call_control", G_STRUCT_OFFSET (Replies, did_call_control) },
  };

  for (guint i = 0; i < G_N_ELEMENTS (DID); i++)
    if (!g_strcmp0 (tool, DID[i].tool))
      return G_STRUCT_MEMBER (const char *, r, DID[i].offset);
  return NULL;
}

/* "read my messages": how many are unread, and the newest one (in private mode on the speaker, only how many) */
static char *
read_messages (const Replies *r, gboolean private_speaker, DictateOfflineRun run, gpointer data)
{
  g_autofree char *list = run ("get_messages", "{\"unread_only\": true, \"count\": 3}", data);
  g_autoptr (JsonNode) keep = NULL;
  JsonObject *o = parse_result (list, &keep);
  JsonArray *conversations = o && json_object_has_member (o, "conversations")
                             ? json_object_get_array_member (o, "conversations") : NULL;
  GString *out;
  guint n = conversations ? json_array_get_length (conversations) : 0;

  if (!o || member (o, "error"))
    return g_strdup (r->failed);
  if (!n)
    return g_strdup (r->no_messages);
  out = g_string_new (NULL);
  {
    gint64 unread = 0;
    for (guint i = 0; i < n; i++)
      unread += json_object_get_int_member_with_default (json_array_get_object_element (conversations, i), "unread",
                                                         1);
    g_string_append_printf (out, r->messages, (int) MAX (unread, n));
  }
  for (guint i = 0; i < n && i < 1 && !private_speaker; i++)
    {
      JsonObject *c = json_array_get_object_element (conversations, i);
      const char *with = member (c, "with");
      g_autoptr (JsonBuilder) b = json_builder_new ();
      g_autofree char *args = NULL, *got = NULL;
      g_autoptr (JsonNode) keep2 = NULL;
      JsonObject *m;
      JsonArray *messages;
      const char *text = NULL;

      if (!with)
        continue;
      json_builder_begin_object (b);
      json_builder_set_member_name (b, "contact");
      json_builder_add_string_value (b, with);
      json_builder_set_member_name (b, "count");
      json_builder_add_int_value (b, 1);
      json_builder_set_member_name (b, "unread_only");
      json_builder_add_boolean_value (b, TRUE);
      json_builder_set_member_name (b, "include_text");
      json_builder_add_boolean_value (b, TRUE);
      json_builder_end_object (b);
      args = args_of (b);
      got = run ("get_messages", args, data);
      m = parse_result (got, &keep2);
      messages = m && json_object_has_member (m, "messages") ? json_object_get_array_member (m, "messages") : NULL;
      if (messages && json_array_get_length (messages))
        text = member (json_array_get_object_element (messages, json_array_get_length (messages) - 1), "text");
      if (text)
        {
          g_string_append_c (out, ' ');
          g_string_append_printf (out, r->from, with, text);
          if (!g_str_has_suffix (out->str, ".") && !g_str_has_suffix (out->str, "!")
              && !g_str_has_suffix (out->str, "?"))
            g_string_append_c (out, '.');
        }
    }
  return g_string_free (out, FALSE);
}

char *
dictate_offline_reply (const char *language, const char *said, gboolean private_speaker, DictateOfflineRun run,
                       gpointer data)
{
  const Replies *r = &REPLIES[lang_of (language)];
  g_autofree char *arguments = NULL;
  g_autofree char *tool = dictate_offline_parse (language, said, &arguments);
  g_autofree char *result = NULL;
  g_autoptr (JsonNode) keep = NULL;
  JsonObject *o;
  const char *s;

  if (!tool)
    return g_strdup (r->unknown);
  if (!strcmp (tool, "read_messages"))
    return read_messages (r, private_speaker, run, data);
  if (!strcmp (tool, "propose_message") && !strstr (arguments, "\"text\""))
    return g_strdup (r->message_text);
  result = run (tool, arguments, data);
  o = parse_result (result, &keep);
  if (!o || member (o, "error"))
    {
      if (!strcmp (tool, "undo_last_action"))
        return g_strdup (r->no_undo);
      return g_strdup (r->failed);
    }
  if (!strcmp (tool, "get_time"))
    return g_strdup_printf (r->time, member (o, "time") ? member (o, "time") : "?");
  if (!strcmp (tool, "get_battery"))
    return g_strdup_printf (r->battery, (int) json_object_get_int_member_with_default (o, "percent", 0),
                            json_object_get_boolean_member_with_default (o, "charging", FALSE) ? r->charging : "");
  if (!strcmp (tool, "set_alarm"))
    return g_strdup_printf (r->alarm_set, (s = member (o, "alarm_set")) ? s : "?");
  if (!strcmp (tool, "cancel_alarm"))
    return g_strdup_printf (r->alarm_gone, (s = member (o, "alarm_removed")) ? s : "?");
  if (!strcmp (tool, "set_timer"))
    {
      g_autoptr (JsonNode) args = json_from_string (arguments, NULL);
      double minutes = json_object_get_double_member_with_default (json_node_get_object (args), "minutes", 0);
      g_autofree char *length = g_strdup_printf (r->minutes, MAX (1, (int) minutes));
      return g_strdup_printf (r->timer_set, length);
    }
  if (!strcmp (tool, "cancel_timer"))
    return g_strdup (r->timer_gone);
  if (!strcmp (tool, "get_alarms"))
    {
      JsonArray *alarms = json_object_has_member (o, "alarms") ? json_object_get_array_member (o, "alarms") : NULL;
      JsonArray *running = json_object_has_member (o, "running_timers")
                           ? json_object_get_array_member (o, "running_timers") : NULL;
      g_autoptr (Said) sd = said_new (lang_of (language), said);
      GString *list = g_string_new (NULL);
      char *reply;

      if (has (sd, WORDS[sd->lang].timer) || (slavic (sd) && find_stem (sd, "таймер") >= 0))
        {
          for (guint i = 0; running && i < json_array_get_length (running); i++)
            g_string_append_printf (list, "%s%s", list->len ? ", " : "",
                                    member (json_array_get_object_element (running, i), "left"));
          reply = list->len ? g_strdup_printf (r->timers, list->str) : g_strdup (r->no_timers);
        }
      else
        {
          for (guint i = 0; alarms && i < json_array_get_length (alarms); i++)
            {
              JsonObject *a = json_array_get_object_element (alarms, i);
              g_string_append_printf (list, "%s%s%s%s%s", list->len ? ", " : "", member (a, "time"),
                                      json_object_get_boolean_member_with_default (a, "on", TRUE) ? "" : " (",
                                      json_object_get_boolean_member_with_default (a, "on", TRUE) ? "" : r->off,
                                      json_object_get_boolean_member_with_default (a, "on", TRUE) ? "" : ")");
            }
          reply = list->len ? g_strdup_printf (r->alarms, list->str) : g_strdup (r->no_alarms);
        }
      g_string_free (list, TRUE);
      return reply;
    }
  if (!strcmp (tool, "set_wifi_bluetooth"))
    {
      g_autoptr (JsonNode) args = json_from_string (arguments, NULL);
      JsonObject *a = json_node_get_object (args);
      const char *radio = json_object_get_string_member (a, "radio");
      const char *name = !strcmp (radio, "wifi") ? r->wifi : "Bluetooth";
      return g_strdup_printf (json_object_get_boolean_member (a, "on") ? r->radio_on : r->radio_off, name);
    }
  if (!strcmp (tool, "open_app"))
    return g_strdup_printf (r->app, (s = member (o, "opened")) ? s : "");
  if (!strcmp (tool, "propose_call") || !strcmp (tool, "propose_message"))
    {
      g_autoptr (JsonNode) args = json_from_string (arguments, NULL);
      const char *to = json_object_get_string_member (json_node_get_object (args), "to");
      return g_strdup_printf (!strcmp (tool, "propose_call") ? r->call_card : r->message_card,
                              private_speaker ? "…" : to);
    }
  if (!strcmp (tool, "undo_last_action"))
    return g_strdup (r->undone);
  if (!strcmp (tool, "get_action_log"))
    {
      JsonArray *actions = json_object_has_member (o, "actions") ? json_object_get_array_member (o, "actions") : NULL;
      JsonObject *last = actions && json_array_get_length (actions) ? json_array_get_object_element (actions, 0)
                                                                    : NULL;
      const char *did = last ? did_of (r, member (last, "tool")) : NULL;

      if (!last)
        return g_strdup (r->did_nothing);
      return g_strdup_printf (r->did, did ? did : member (last, "what"));
    }
  if (!strcmp (tool, "answer_call"))
    return g_strdup (r->answered);
  if (!strcmp (tool, "decline_call"))
    {
      if (member (o, "message_to"))
        return g_strdup_printf (r->declined_text, private_speaker ? "…" : member (o, "message_to"));
      return g_strdup (r->declined);
    }
  if (!strcmp (tool, "call_control"))
    return g_strdup (r->hung_up);
  return g_strdup (r->failed);
}

/* ---------------- "send" and "cancel" for a card on the screen ---------------- */

/* phrases as they are said, with their accents or without and an apostrophe as a space or not ("d'accord",
 * "d accord", "daccord"): both they and the turn are folded as dictate_offline_normalize () folds (lower case, no
 * accents but in Russian and Ukrainian); `fill`: the words that may come with them ("please", "now") */
static const struct {
  const char *code;
  const char *confirm, *cancel, *fill;
} CONFIRM_WORDS[] = {
  { "en",
    "send|send it|send that|send the message|send now|yes|yeah|yep|yup|sure|ok|okay|go|go ahead|do it|call|call her|"
    "call him|call them|place the call|dial|confirm|correct|right|that's right",
    "cancel|cancel it|cancel that|no|nope|stop|don't|don't send|don't send it|do not send|don't call|do not call|"
    "never mind|nevermind|forget it|abort|hang up|no thanks|no thank you|scrap it",
    "please|now|vibe|hey|it|that|then|just|thanks|oh" },
  { "de",
    "senden|sende|send|schick|schicke|schicken|abschicken|schick ab|schick es|schick sie|ja|jawohl|genau|ok|okay|los|"
    "mach|mach das|mach es|anrufen|ruf an|ruf sie an|ruf ihn an|wählen|passt|richtig|bestätigen|klar|gerne",
    "abbrechen|brich ab|abbruch|nein|nee|stopp|stop|halt|nicht|nicht senden|nicht schicken|nicht anrufen|lass|lass es|"
    "lass das|vergiss es|vergiss das|doch nicht|auflegen|verwerfen",
    "bitte|jetzt|danke|vibe|hey|es|das|dann|einfach|ab" },
  { "es",
    "envía|envíalo|envíala|enviar|manda|mándalo|mándala|mandar|sí|vale|ok|okey|claro|adelante|hazlo|dale|llama|llámala|"
    "llámalo|llamar|de acuerdo|correcto|confirma|confirmar",
    "cancela|cancelar|cancélalo|no|para|parar|detente|alto|no lo envíes|no envíes|no lo mandes|no mandes|no llames|"
    "olvídalo|déjalo|no gracias|cuelga",
    "por favor|ya|ahora|vibe|oye|gracias|eso" },
  { "fr",
    "envoie|envoie-le|envoie-la|envoyer|oui|ouais|ok|d'accord|vas-y|allez-y|go|appelle|appelle-la|appelle-le|appeler|"
    "confirme|confirmer|c'est bon|parfait|exactement",
    "annule|annuler|annule-le|annule-la|annule ça|non|stop|arrête|arrêter|n'envoie pas|ne l'envoie pas|n'appelle pas|"
    "laisse tomber|oublie|oublie ça|non merci|raccroche",
    "s'il te plaît|s'il vous plaît|merci|maintenant|vibe|eh|alors" },
  { "it",
    "invia|invialo|inviala|inviare|manda|mandalo|mandala|sì|ok|okay|va bene|vai|procedi|fallo|chiama|chiamala|chiamalo|"
    "chiamare|conferma|confermo|certo|esatto|d'accordo",
    "annulla|annullare|annullalo|no|stop|ferma|fermati|basta|non inviare|non inviarlo|non mandare|non mandarlo|"
    "non chiamare|lascia stare|lascia perdere|dimentica|no grazie|riaggancia|cancella",
    "per favore|grazie|adesso|ora|subito|vibe|ehi" },
  { "ru",
    "отправь|отправить|отправляй|отправь его|отправь её|отправь сообщение|шли|посылай|да|ага|угу|давай|ок|окей|хорошо|"
    "конечно|звони|позвони|позвони ей|позвони ему|набери|подтверждаю|верно|всё верно",
    "отмена|отмени|отменить|нет|стоп|стой|не надо|не нужно|не отправляй|не звони|забудь|неважно|положи трубку|сбрось",
    "пожалуйста|сейчас|теперь|спасибо|вайб|эй|ну|уже" },
  { "uk",
    "надішли|надіслати|надсилай|надішли його|надішли повідомлення|відправ|відправити|відправляй|так|ага|угу|давай|ок|"
    "окей|гаразд|добре|звісно|звичайно|телефонуй|зателефонуй|подзвони|подзвони їй|подзвони йому|дзвони|набери|"
    "підтверджую|правильно|все правильно|вірно",
    "скасувати|скасуй|скасуй його|відміна|відміни|ні|стоп|стій|не треба|не потрібно|не надсилай|не відправляй|"
    "не телефонуй|не дзвони|забудь|неважливо|поклади слухавку|скинь",
    "будь ласка|зараз|тепер|дякую|вайб|гей|ну|вже" },
  { "nl",
    "verstuur|versturen|verstuur het|stuur|stuur maar|stuur het|stuur op|verzend|verzenden|ja|jawel|ok|oké|okee|prima|"
    "goed|doe maar|doe het|ga je gang|bel|bel maar|bellen|bel haar|bel hem|bevestig|klopt|zeker",
    "annuleer|annuleren|nee|stop|stoppen|niet|niet versturen|niet sturen|niet bellen|laat maar|laat het|vergeet het|"
    "nee dank je|nee bedankt|ophangen|hang op",
    "alsjeblieft|alstublieft|graag|nu|dan|vibe|hé|maar" },
};

/* `text` folded as a turn is (dictate_offline_normalize ()), an apostrophe a space ("d accord") or, `joined`, nothing
 * ("daccord"): a phrase written either way, with its accents or without, matches what was said either way */
static char **
confirm_words_of (const char *language, const char *text, gboolean joined)
{
  g_autoptr (GString) plain = g_string_new (NULL);
  g_autofree char *normal = NULL;

  for (const char *p = text; *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (c == '\'' || c == 0x2019 || c == 0x02bc || c == 0x00b4 || c == '`')
        {
          if (!joined)
            g_string_append_c (plain, ' ');
        }
      else
        g_string_append_unichar (plain, c);
    }
  normal = dictate_offline_normalize (language, plain->str);
  return g_strsplit (normal, " ", -1);
}

/* the number of words of the longest phrase of `phrases` that `words` starts with at `at`, 0 for none */
static guint
phrase_at (const char *language, char **words, guint at, const char *phrases, gboolean joined)
{
  g_auto (GStrv) each = g_strsplit (phrases, "|", -1);
  guint best = 0;

  for (guint p = 0; each[p]; p++)
    {
      g_auto (GStrv) parts = confirm_words_of (language, each[p], joined);
      guint n = g_strv_length (parts), i;

      for (i = 0; i < n && words[at + i] && !strcmp (words[at + i], parts[i]); i++)
        ;
      if (n && i == n && n > best)
        best = n;
    }
  return best;
}

static DictateConfirmWord
confirm_word (const char *language, const char *text, guint table, gboolean joined)
{
  g_auto (GStrv) words = confirm_words_of (language, text, joined);
  guint at = 0;
  gboolean confirm = FALSE, cancel = FALSE;

  /* the whole turn is made of them; anything else in it ("send it to Anna", "change 10 to 10:30") is for the model */
  while (words[at])
    {
      guint yes = phrase_at (language, words, at, CONFIRM_WORDS[table].confirm, joined);
      guint no = phrase_at (language, words, at, CONFIRM_WORDS[table].cancel, joined);
      guint fill = phrase_at (language, words, at, CONFIRM_WORDS[table].fill, joined);

      if (!*words[at])
        at++;
      else if (no && no >= yes && no >= fill)
        cancel = TRUE, at += no;
      else if (yes && yes >= fill)
        confirm = TRUE, at += yes;
      else if (fill)
        at += fill;
      else
        return DICTATE_CONFIRM_WORD_NONE;
    }
  /* "no, send it": not clear, so not done */
  if (confirm == cancel)
    return DICTATE_CONFIRM_WORD_NONE;
  return confirm ? DICTATE_CONFIRM_WORD_CONFIRM : DICTATE_CONFIRM_WORD_CANCEL;
}

DictateConfirmWord
dictate_offline_confirm_word (const char *language, const char *text)
{
  DictateConfirmWord word;
  guint table = 0;

  if (!text || !*text)
    return DICTATE_CONFIRM_WORD_NONE;
  for (guint i = 0; i < G_N_ELEMENTS (CONFIRM_WORDS); i++)
    if (language && g_str_has_prefix (language, CONFIRM_WORDS[i].code))
      table = i;
  word = confirm_word (language, text, table, FALSE);
  return word != DICTATE_CONFIRM_WORD_NONE ? word : confirm_word (language, text, table, TRUE);
}

/* ---------------- Vision help by voice (dictate-vision.h) ---------------- */

/* whole turns, as said; matched as dictate_offline_normalize () folds them, with "vibe" before and "please" around
 * them dropped. The statements ("I can't see the screen") only ever turn it on */
static const char *const VISION_ON[N_LANG] = {
  [EN] = "turn on vision help|switch on vision help|vision help on|enable vision help|start vision help|"
         "visually impaired mode|switch to visually impaired mode|turn on visually impaired mode|blind mode|"
         "turn on blind mode|switch to blind mode|help for blind users|i cant see the screen|i can't see the screen|"
         "i cannot see the screen|im blind|i'm blind|i am blind",
  [DE] = "sehhilfe an|sehhilfe einschalten|schalte die sehhilfe ein|sehhilfe ein|blindenmodus|blindenmodus an|"
         "blindenmodus einschalten|ich bin blind|ich kann den bildschirm nicht sehen",
  [ES] = "activa la ayuda visual|activar la ayuda visual|activar ayuda visual|ayuda visual activada|modo ciego|"
         "activa el modo ciego|modo para ciegos|soy ciego|soy ciega|no veo la pantalla|no puedo ver la pantalla",
  [FR] = "active l'aide visuelle|activer l'aide visuelle|aide visuelle activée|mode aveugle|active le mode aveugle|"
         "mode pour aveugles|je suis aveugle|je ne vois pas l'écran",
  [IT] = "attiva aiuto visivo|attiva l'aiuto visivo|aiuto visivo attivo|modalità cieco|modalità per ciechi|"
         "sono cieco|sono cieca|non vedo lo schermo",
  [RU] = "включи помощь зрению|включить помощь зрению|помощь зрению включить|режим для незрячих|"
         "включи режим для незрячих|режим для слепых|я незрячий|я незрячая|я слепой|я слепая|я не вижу экран",
  [UK] = "увімкни допомогу зору|ввімкни допомогу зору|увімкнути допомогу зору|допомога зору увімкнена|"
         "режим для незрячих|увімкни режим для незрячих|режим для сліпих|я незрячий|я незряча|я сліпий|я сліпа|"
         "я не бачу екран|я не бачу екрана",
};
static const char *const VISION_OFF[N_LANG] = {
  [EN] = "turn off vision help|switch off vision help|vision help off|disable vision help|stop vision help|"
         "turn off blind mode|blind mode off|turn off visually impaired mode",
  [DE] = "sehhilfe aus|sehhilfe ausschalten|schalte die sehhilfe aus|blindenmodus aus|blindenmodus ausschalten",
  [ES] = "desactiva la ayuda visual|desactivar la ayuda visual|desactivar ayuda visual|ayuda visual desactivada|"
         "desactiva el modo ciego",
  [FR] = "désactive l'aide visuelle|désactiver l'aide visuelle|aide visuelle désactivée|désactive le mode aveugle",
  [IT] = "disattiva aiuto visivo|disattiva l'aiuto visivo|aiuto visivo disattivato|disattiva la modalità cieco",
  [RU] = "выключи помощь зрению|выключить помощь зрению|помощь зрению выключить|выключи режим для незрячих",
  [UK] = "вимкни допомогу зору|вимкнути допомогу зору|допомога зору вимкнена|вимкни режим для незрячих",
};
static const char *const VISION_FILL[N_LANG] = {
  [EN] = "vibe|please|hey vibe|ok vibe", [DE] = "vibe|bitte", [ES] = "vibe|por favor", [FR] = "vibe|s'il te plaît|stp",
  [IT] = "vibe|per favore", [RU] = "вайб|пожалуйста", [UK] = "вайб|будь ласка",
};

/* `said` folded, without the fill words at its start and end */
static char *
vision_core (const char *language, const char *said)
{
  Lang lang = lang_of (language);
  g_autofree char *folded = dictate_offline_normalize (language, said);
  g_auto (GStrv) fill = g_strsplit (VISION_FILL[lang], "|", -1);
  gboolean cut = TRUE;
  char *core = g_strdup (folded);

  while (cut)
    {
      cut = FALSE;
      for (guint i = 0; fill[i]; i++)
        {
          g_autofree char *f = dictate_offline_normalize (language, fill[i]);
          gsize n = strlen (f);

          if (n && g_str_has_prefix (core, f) && (core[n] == ' ' || !core[n]))
            {
              memmove (core, core + n, strlen (core + n) + 1);
              g_strstrip (core);
              cut = TRUE;
            }
          else if (n && g_str_has_suffix (core, f) && strlen (core) > n && core[strlen (core) - n - 1] == ' ')
            {
              core[strlen (core) - n] = '\0';
              g_strstrip (core);
              cut = TRUE;
            }
        }
    }
  return core;
}

static gboolean
vision_matches (const char *language, const char *core, const char *phrases)
{
  g_auto (GStrv) each = g_strsplit (phrases, "|", -1);

  for (guint i = 0; each[i]; i++)
    {
      g_autofree char *p = dictate_offline_normalize (language, each[i]);

      if (*p && g_str_equal (core, p))
        return TRUE;
    }
  return FALSE;
}

int
dictate_offline_vision_word (const char *language, const char *said)
{
  Lang lang = lang_of (language);
  g_autofree char *core = said ? vision_core (language, said) : NULL;

  if (!core || !*core)
    return -1;
  if (vision_matches (language, core, VISION_OFF[lang]))
    return 0;
  if (vision_matches (language, core, VISION_ON[lang]))
    return 1;
  return -1;
}

static const char *const VISION_LINES[N_LANG][DICTATE_VISION_N_LINES] = {
  [EN] = {
    "Vision help is on. When I ask you something, press volume up for yes and volume down for no. To talk to me, "
    "press the power button twice, or hold it. Press it once to stop me. Ask what you can say at any time.",
    "Vision help is already on.",
    "Turn off Vision help? I'd stop reading everything out. Say yes to turn it off, or no to keep it.",
    "Vision help is already off.",
    "Vision help needs a newer VibeOS on this phone.",
    "Vision help is off. To turn it back on, press the power button twice and say: turn on vision help.",
    "Vision help is off. To turn it back on, hold the power button and say: turn on vision help.",
    "Vision help is off. To turn it back on, ask someone to switch on Vision help in Vibe's settings.",
  },
  [DE] = {
    "Sehhilfe ist an. Wenn ich dich etwas frage, drück die Lauter-Taste für ja und die Leiser-Taste für nein. Um mit "
    "mir zu sprechen, drück die Ein-/Aus-Taste zweimal oder halte sie. Drück sie einmal, um mich zu stoppen. Frag "
    "jederzeit, was du sagen kannst.",
    "Sehhilfe ist schon an.",
    "Sehhilfe ausschalten? Ich würde dann nicht mehr alles vorlesen. Sag ja zum Ausschalten oder nein, um sie zu "
    "behalten.",
    "Sehhilfe ist schon aus.",
    "Für die Sehhilfe braucht dieses Telefon ein neueres VibeOS.",
    "Sehhilfe ist aus. Um sie wieder einzuschalten, drück zweimal die Ein-/Aus-Taste und sag: Sehhilfe einschalten.",
    "Sehhilfe ist aus. Um sie wieder einzuschalten, halte die Ein-/Aus-Taste und sag: Sehhilfe einschalten.",
    "Sehhilfe ist aus. Um sie wieder einzuschalten, bitte jemanden, die Sehhilfe in den Einstellungen von Vibe "
    "einzuschalten.",
  },
  [ES] = {
    "La ayuda visual está activada. Cuando te pregunte algo, pulsa subir volumen para sí y bajar volumen para no. "
    "Para hablar conmigo, pulsa dos veces el botón de encendido o mantenlo pulsado. Púlsalo una vez para pararme. "
    "Pregunta qué puedes decir cuando quieras.",
    "La ayuda visual ya está activada.",
    "¿Desactivar la ayuda visual? Dejaría de leerlo todo en voz alta. Di sí para desactivarla o no para mantenerla.",
    "La ayuda visual ya está desactivada.",
    "La ayuda visual necesita un VibeOS más reciente en este teléfono.",
    "La ayuda visual está desactivada. Para volver a activarla, pulsa dos veces el botón de encendido y di: activa "
    "la ayuda visual.",
    "La ayuda visual está desactivada. Para volver a activarla, mantén pulsado el botón de encendido y di: activa la "
    "ayuda visual.",
    "La ayuda visual está desactivada. Para volver a activarla, pide a alguien que active la Ayuda visual en los "
    "ajustes de Vibe.",
  },
  [FR] = {
    "L'aide visuelle est activée. Quand je vous demande quelque chose, appuyez sur volume plus pour oui et volume "
    "moins pour non. Pour me parler, appuyez deux fois sur le bouton marche/arrêt, ou maintenez-le. Appuyez une fois "
    "pour m'arrêter. Demandez à tout moment ce que vous pouvez dire.",
    "L'aide visuelle est déjà activée.",
    "Désactiver l'aide visuelle ? Je ne lirais plus tout à voix haute. Dites oui pour la désactiver, ou non pour la "
    "garder.",
    "L'aide visuelle est déjà désactivée.",
    "L'aide visuelle demande un VibeOS plus récent sur ce téléphone.",
    "L'aide visuelle est désactivée. Pour la réactiver, appuyez deux fois sur le bouton marche/arrêt et dites : "
    "active l'aide visuelle.",
    "L'aide visuelle est désactivée. Pour la réactiver, maintenez le bouton marche/arrêt et dites : active l'aide "
    "visuelle.",
    "L'aide visuelle est désactivée. Pour la réactiver, demandez à quelqu'un d'activer l'Aide visuelle dans les "
    "réglages de Vibe.",
  },
  [IT] = {
    "Aiuto visivo attivo. Quando ti chiedo qualcosa, premi volume su per sì e volume giù per no. Per parlarmi, premi "
    "due volte il tasto di accensione, o tienilo premuto. Premilo una volta per fermarmi. Chiedi in qualsiasi "
    "momento cosa puoi dire.",
    "Aiuto visivo è già attivo.",
    "Disattivare Aiuto visivo? Smetterei di leggere tutto ad alta voce. Di' sì per disattivarlo o no per tenerlo.",
    "Aiuto visivo è già disattivato.",
    "Aiuto visivo richiede un VibeOS più recente su questo telefono.",
    "Aiuto visivo disattivato. Per riattivarlo, premi due volte il tasto di accensione e di': attiva aiuto visivo.",
    "Aiuto visivo disattivato. Per riattivarlo, tieni premuto il tasto di accensione e di': attiva aiuto visivo.",
    "Aiuto visivo disattivato. Per riattivarlo, chiedi a qualcuno di attivare Aiuto visivo nelle impostazioni di "
    "Vibe.",
  },
  [RU] = {
    "Помощь зрению включена. Когда я вас о чём-то спрашиваю, нажмите кнопку громкости вверх, чтобы ответить «да», и "
    "вниз, чтобы ответить «нет». Чтобы поговорить со мной, дважды нажмите кнопку питания или удерживайте её. Нажмите "
    "один раз, чтобы остановить меня. Спросите в любой момент, что можно сказать.",
    "Помощь зрению уже включена.",
    "Выключить помощь зрению? Я перестану всё зачитывать. Скажите «да», чтобы выключить, или «нет», чтобы оставить.",
    "Помощь зрению уже выключена.",
    "Для помощи зрению на этом телефоне нужна более новая VibeOS.",
    "Помощь зрению выключена. Чтобы снова включить её, дважды нажмите кнопку питания и скажите: включи помощь "
    "зрению.",
    "Помощь зрению выключена. Чтобы снова включить её, удерживайте кнопку питания и скажите: включи помощь зрению.",
    "Помощь зрению выключена. Чтобы снова включить её, попросите кого-нибудь включить «Помощь зрению» в настройках "
    "Vibe.",
  },
  [UK] = {
    "Допомогу зору ввімкнено. Коли я вас про щось питаю, натисніть кнопку гучності вгору, щоб відповісти «так», і "
    "вниз, щоб відповісти «ні». Щоб поговорити зі мною, двічі натисніть кнопку живлення або утримуйте її. Натисніть "
    "один раз, щоб зупинити мене. Будь-коли спитайте, що можна сказати.",
    "Допомога зору вже ввімкнена.",
    "Вимкнути допомогу зору? Я перестану все зачитувати. Скажіть «так», щоб вимкнути, або «ні», щоб залишити.",
    "Допомога зору вже вимкнена.",
    "Для допомоги зору на цьому телефоні потрібна новіша VibeOS.",
    "Допомогу зору вимкнено. Щоб знову її ввімкнути, двічі натисніть кнопку живлення і скажіть: увімкни допомогу "
    "зору.",
    "Допомогу зору вимкнено. Щоб знову її ввімкнути, утримуйте кнопку живлення і скажіть: увімкни допомогу зору.",
    "Допомогу зору вимкнено. Щоб знову її ввімкнути, попросіть когось увімкнути «Допомогу зору» в налаштуваннях "
    "Vibe.",
  },
};

const char *
dictate_offline_vision_line (const char *language, DictateVisionLine line)
{
  g_return_val_if_fail (line < DICTATE_VISION_N_LINES, "");
  return VISION_LINES[lang_of (language)][line];
}

/* ---------------- a call's own words, while it rings or goes on (plan 2.4) ---------------- */

/* the first words of a question about a call ("should I decline?", "who is it?"), folded: such a turn is the
 * model's, never the call's command (arch-a11y-b2 P1-4) */
static const char *const QUESTION[N_LANG] = {
  [EN] = "should|shall|do|does|who|what|whos|whats|is|why|how",
  [DE] = "soll|sollte|sollen|wer|was|kann|ist|warum|wie",
  [ES] = "debo|deberia|quien|que|puedo|es|como",
  [FR] = "dois|devrais|qui|quoi|est|puis|pourquoi|comment",
  [IT] = "devo|dovrei|chi|cosa|posso|perche|come",
  [RU] = "мне|стоит|кто|что|может|надо|почему|как",
  [UK] = "мені|чи|варто|хто|що|може|треба|чому|навіщо|як",
};

/* and words that ask only before these ("can I answer?", "¿por qué contesto?"); "can you answer", "por favor,
 * contesta" are asked for (arch-a11y-b4 P2-d) */
static const struct {
  const char *words, *before;
} QUESTION_IF[N_LANG] = {
  [EN] = { "can|could|would", "i|we" },
  [ES] = { "por", "que" },
};

static gboolean
asks (Said *s, guint i)
{
  if (in_list (QUESTION[s->lang], word (s, i)->fold))
    return TRUE;
  return QUESTION_IF[s->lang].words && in_list (QUESTION_IF[s->lang].words, word (s, i)->fold)
         && i + 1 < s->words->len && in_list (QUESTION_IF[s->lang].before, word (s, i + 1)->fold);
}

char *
dictate_offline_call_command (const char *language, const char *said)
{
  g_autoptr (Said) s = said_new (lang_of (language), said);
  const Words *ws = &WORDS[s->lang];
  g_autofree char *arguments = NULL;
  g_autofree char *tool = NULL;
  guint words;

  if (!s->words->len)
    return NULL;
  tool = dictate_offline_parse (language, said, &arguments);
  if (!tool || (strcmp (tool, "answer_call") && strcmp (tool, "decline_call") && strcmp (tool, "call_control")))
    return NULL;
  /* a question word anywhere before the call's own word ("Vibe, should I decline?", "hey, who is it, answer?"): a
   * question, the model's (arch-a11y-b3 P1-b) */
  {
    const char *verbs = !strcmp (tool, "answer_call") ? ws->answer : !strcmp (tool, "decline_call") ? ws->decline
                                                                                                     : ws->hangup;
    int at = find_any (s, verbs, NULL);
    guint before = at >= 0 ? (guint) at : s->words->len;

    for (guint i = 0; i < before; i++)
      if (asks (s, i))
        return NULL;
  }
  words = s->words->len;
  /* decline's text after it ("decline and text them I'm busy"): only the words before it count */
  if (!strcmp (tool, "decline_call"))
    {
      int at = find_any (s, ws->decline, NULL);
      int t = find_any (s, ws->send, NULL);

      if (at >= 0 && t > at)
        {
          words = t;
          if (words && *JOINS[s->lang] && in_list (JOINS[s->lang], word (s, words - 1)->fold))
            words--;
        }
    }
  return words <= 4 ? g_steal_pointer (&tool) : NULL;
}

/* ---------------- "read me the code" (dictate-codes.h) ---------------- */

static const char *const CODE_ASKED[N_LANG] = {
  [EN] = "read me the code|read the code|read me my code|read my code|what is the code|what's the code|"
         "what is my code|what's my code|read the code again|read me the code again",
  [DE] = "lies mir den code vor|lies den code vor|lies mir den code|wie lautet der code|was ist der code|"
         "welcher code",
  [ES] = "léeme el código|lee el código|cuál es el código|cual es el codigo|dime el código",
  [FR] = "lis-moi le code|lis moi le code|lis le code|quel est le code|dis-moi le code",
  [IT] = "leggimi il codice|leggi il codice|qual è il codice|dimmi il codice",
  [RU] = "прочитай код|прочти код|прочитай мне код|какой код|скажи код",
  [UK] = "прочитай код|прочитай мені код|прочитай код ще раз|який код|скажи код|назви код",
};

gboolean
dictate_offline_code_asked (const char *language, const char *said)
{
  Lang lang = lang_of (language);
  g_autofree char *core = said ? vision_core (language, said) : NULL;

  return core && *core && vision_matches (language, core, CODE_ASKED[lang]);
}

static const char *const CODE_LINES[N_LANG][DICTATE_CODE_N_LINES] = {
  [EN] = {
    "A code from %s, received at %s. Never tell it to anyone who asks for it, even if they say they are from the "
    "company. The code is: %s. Again: %s.",
    "There's no code in your messages from the last three days.",
    "Unlock your phone first. I only read codes when it's unlocked.",
    "Not during a call. If someone on this call is asking for a code, it's a scam: hang up.",
    "I read codes only aloud. Turn on Speak the replies in Vibe's settings to hear it.",
    "A code, received at %s. Never tell it to anyone who asks for it, even if they say they are from the company. "
    "The code is: %s. Again: %s.",
    "I'm not allowed to read your messages. You can allow it in Vibe's settings, under What Vibe can use.",
  },
  [DE] = {
    "Ein Code von %s, empfangen um %s. Sag ihn niemandem, der danach fragt, auch wenn er sagt, er sei von der Firma. "
    "Der Code lautet: %s. Noch einmal: %s.",
    "In deinen Nachrichten der letzten drei Tage ist kein Code.",
    "Entsperre zuerst dein Telefon. Codes lese ich nur vor, wenn es entsperrt ist.",
    "Nicht während eines Anrufs. Wenn jemand in diesem Anruf nach einem Code fragt, ist es Betrug: leg auf.",
    "Codes lese ich nur laut vor. Schalte in Vibes Einstellungen „Antworten vorlesen“ ein, um ihn zu hören.",
    "Ein Code, empfangen um %s. Sag ihn niemandem, der danach fragt, auch wenn er sagt, er sei von der Firma. Der "
    "Code lautet: %s. Noch einmal: %s.",
    "Ich darf deine Nachrichten nicht lesen. Du kannst es in Vibes Einstellungen erlauben, unter Was Vibe nutzen "
    "darf.",
  },
  [ES] = {
    "Un código de %s, recibido a las %s. No se lo digas nunca a nadie que te lo pida, aunque diga que es de la "
    "empresa. El código es: %s. Otra vez: %s.",
    "No hay ningún código en tus mensajes de los últimos tres días.",
    "Desbloquea primero el teléfono. Solo leo los códigos cuando está desbloqueado.",
    "Durante una llamada no. Si alguien en esta llamada te pide un código, es una estafa: cuelga.",
    "Los códigos solo los leo en voz alta. Activa «Decir las respuestas» en los ajustes de Vibe para oírlo.",
    "Un código, recibido a las %s. No se lo digas nunca a nadie que te lo pida, aunque diga que es de la empresa. El "
    "código es: %s. Otra vez: %s.",
    "No tengo permiso para leer tus mensajes. Puedes permitirlo en los ajustes de Vibe, en Lo que Vibe puede usar.",
  },
  [FR] = {
    "Un code, expéditeur : %s, reçu à %s. Ne le donnez jamais à quelqu'un qui le demande, même s'il dit venir de "
    "l'entreprise. Le code est : %s. Encore une fois : %s.",
    "Il n'y a aucun code dans vos messages des trois derniers jours.",
    "Déverrouillez d'abord le téléphone. Je ne lis les codes que s'il est déverrouillé.",
    "Pas pendant un appel. Si quelqu'un dans cet appel vous demande un code, c'est une arnaque : raccrochez.",
    "Je lis les codes seulement à voix haute. Activez « Dire les réponses » dans les réglages de Vibe pour "
    "l'entendre.",
    "Un code, reçu à %s. Ne le donnez jamais à quelqu'un qui le demande, même s'il dit venir de l'entreprise. Le "
    "code est : %s. Encore une fois : %s.",
    "Je n'ai pas le droit de lire vos messages. Vous pouvez l'autoriser dans les réglages de Vibe, sous Ce que Vibe "
    "peut utiliser.",
  },
  [IT] = {
    "Un codice da %s, ricevuto alle %s. Non dirlo mai a chi te lo chiede, anche se dice di essere dell'azienda. Il "
    "codice è: %s. Di nuovo: %s.",
    "Non c'è nessun codice nei tuoi messaggi degli ultimi tre giorni.",
    "Prima sblocca il telefono. Leggo i codici solo quando è sbloccato.",
    "Non durante una chiamata. Se qualcuno in questa chiamata ti chiede un codice, è una truffa: riattacca.",
    "Leggo i codici solo ad alta voce. Attiva «Pronuncia le risposte» nelle impostazioni di Vibe per sentirlo.",
    "Un codice, ricevuto alle %s. Non dirlo mai a chi te lo chiede, anche se dice di essere dell'azienda. Il codice "
    "è: %s. Di nuovo: %s.",
    "Non posso leggere i tuoi messaggi. Puoi permetterlo nelle impostazioni di Vibe, in Cosa può usare Vibe.",
  },
  [RU] = {
    "Код, отправитель: %s, получен в %s. Никогда не называйте его тому, кто его просит, даже если он говорит, что он "
    "из компании. Код: %s. Ещё раз: %s.",
    "В ваших сообщениях за последние три дня нет кода.",
    "Сначала разблокируйте телефон. Коды я читаю, только когда он разблокирован.",
    "Не во время звонка. Если кто-то в этом звонке просит у вас код, это мошенничество: положите трубку.",
    "Коды я читаю только вслух. Включите «Озвучивать ответы» в настройках Vibe, чтобы его услышать.",
    "Код, получен в %s. Никогда не называйте его тому, кто его просит, даже если он говорит, что он из компании. "
    "Код: %s. Ещё раз: %s.",
    "Мне нельзя читать ваши сообщения. Это можно разрешить в настройках Vibe, в разделе «Что может использовать "
    "Vibe».",
  },
  [UK] = {
    "Код, відправник: %s, отримано о %s. Ніколи не називайте його тому, хто його просить, навіть якщо він каже, що "
    "він із компанії. Код: %s. Ще раз: %s.",
    "У ваших повідомленнях за останні три дні немає коду.",
    "Спершу розблокуйте телефон. Коди я читаю, лише коли його розблоковано.",
    "Не під час дзвінка. Якщо хтось у цьому дзвінку просить у вас код, це шахрайство: покладіть слухавку.",
    "Коди я читаю лише вголос. Увімкніть «Озвучувати відповіді» в налаштуваннях Vibe, щоб його почути.",
    "Код, отримано о %s. Ніколи не називайте його тому, хто його просить, навіть якщо він каже, що він із компанії. "
    "Код: %s. Ще раз: %s.",
    "Мені не можна читати ваші повідомлення. Це можна дозволити в налаштуваннях Vibe, у розділі «Що може "
    "використовувати Vibe».",
  },
};

const char *
dictate_offline_code_line (const char *language, DictateCodeLine line)
{
  g_return_val_if_fail (line < DICTATE_CODE_N_LINES, "");
  return CODE_LINES[lang_of (language)][line];
}

/* ---------------- Vibe's own speech: repeat, faster, slower, louder, quieter, help, what's waiting ---------------- */

/* each a whole turn (the fill words aside): "repeat that", never "repeat the alarm every day". "What's happening" is
 * STATUS's, which says the card when one waits, as WAITING does, and the rest of the moment when none does
 * (a11y-redesign-r7 2.8); no phrase is in two commands */
static const char *const SPEECH[N_LANG][DICTATE_SPEECH_N] = {
  [EN] = {
    [DICTATE_SPEECH_REPEAT] = "repeat|repeat that|repeat it|say that again|say it again|again|once more|pardon|"
                              "what did you say|come again|sorry what|what was that|what|sorry",
    [DICTATE_SPEECH_FASTER] = "faster|speak faster|talk faster|speed up|quicker|go faster|a bit faster|too slow",
    [DICTATE_SPEECH_SLOWER] = "slower|speak slower|talk slower|slow down|more slowly|a bit slower|too fast",
    [DICTATE_SPEECH_LOUDER] = "louder|speak louder|talk louder|volume up|turn it up|turn the volume up|"
                              "turn up the volume|a bit louder|too quiet|speak up",
    [DICTATE_SPEECH_QUIETER] = "quieter|speak quieter|talk quieter|softer|speak softer|volume down|turn it down|"
                               "turn the volume down|turn down the volume|a bit quieter|too loud",
    [DICTATE_SPEECH_HELP] = "what can i say|what can you do|what can i ask|what can i ask you|help|help me|"
                            "what do i say|how does this work",
    [DICTATE_SPEECH_WAITING] = "what's waiting|what is waiting|is anything waiting|is something waiting",
    [DICTATE_SPEECH_NORMAL] = "normal speed|normal pace|speak normally|talk normally",
    [DICTATE_SPEECH_COLOURS] = "what do the colours mean|what do the colors mean|what does the colour mean|what does "
                               "the color mean|colours|colors|what are the colours|what are the colors",
    [DICTATE_SPEECH_STATUS] = "what's happening|what is happening|whats happening|what's going on|what is going on|"
                              "whats going on|status|what's my status|what can i do now|what do i do now|"
                              "what should i do now|what now",
    [DICTATE_SPEECH_HOME] = "go home|home|home screen|the home screen|go back home|go to the home screen|"
                            "go to home screen|back to the home screen|back to home screen",
    [DICTATE_SPEECH_LESSON] = "lesson|the lesson|teach me|teach me again|start the lesson|start lesson|"
                              "start the lesson again|lesson again|repeat the lesson|do the lesson|how do i use this|"
                              "how do i use it|how do i use this phone",
  },
  [DE] = {
    [DICTATE_SPEECH_REPEAT] = "wiederhole|wiederholen|wiederhol das|wiederhole das|sag das nochmal|sag es nochmal|"
                              "nochmal|noch einmal|wie bitte|was hast du gesagt|was|wie|entschuldigung",
    [DICTATE_SPEECH_FASTER] = "schneller|sprich schneller|rede schneller|etwas schneller|zu langsam",
    [DICTATE_SPEECH_SLOWER] = "langsamer|sprich langsamer|rede langsamer|etwas langsamer|zu schnell",
    [DICTATE_SPEECH_LOUDER] = "lauter|sprich lauter|mach lauter|lautstärke hoch|etwas lauter|zu leise",
    [DICTATE_SPEECH_QUIETER] = "leiser|sprich leiser|mach leiser|lautstärke runter|etwas leiser|zu laut",
    [DICTATE_SPEECH_HELP] = "was kann ich sagen|was kannst du|was kannst du tun|was kann ich fragen|hilfe|hilf mir",
    [DICTATE_SPEECH_WAITING] = "was wartet|wartet etwas",
    [DICTATE_SPEECH_NORMAL] = "normales tempo|normal sprechen|normale geschwindigkeit",
    [DICTATE_SPEECH_COLOURS] = "was bedeuten die farben|was bedeutet die farbe|farben|welche farben gibt es",
    [DICTATE_SPEECH_STATUS] = "was ist los|was ist gerade los|was passiert|was passiert gerade|was geht vor|status|"
                              "was kann ich jetzt tun|was kann ich jetzt machen|was mache ich jetzt|"
                              "was soll ich jetzt tun|was soll ich jetzt machen|und jetzt",
    [DICTATE_SPEECH_HOME] = "startbildschirm|zum startbildschirm|geh zum startbildschirm|zurück zum startbildschirm|"
                            "startseite|zur startseite|home|homescreen|home bildschirm|zum homescreen",
    [DICTATE_SPEECH_LESSON] = "lektion|die lektion|lektion starten|starte die lektion|lektion nochmal|"
                              "die lektion nochmal|lektion wiederholen|wiederhole die lektion|bring es mir bei|"
                              "bring es mir nochmal bei|bring mir das bei|zeig es mir nochmal|einführung|anleitung|"
                              "wie benutze ich das|wie benutze ich das telefon|wie bediene ich das",
  },
  [ES] = {
    [DICTATE_SPEECH_REPEAT] = "repite|repítelo|repite eso|dilo otra vez|otra vez|qué dijiste|perdón|qué|cómo",
    [DICTATE_SPEECH_FASTER] = "más rápido|habla más rápido|un poco más rápido|muy lento|demasiado lento",
    [DICTATE_SPEECH_SLOWER] = "más despacio|más lento|habla más despacio|habla más lento|un poco más despacio|"
                              "muy rápido|demasiado rápido",
    [DICTATE_SPEECH_LOUDER] = "más alto|habla más alto|sube el volumen|un poco más alto|muy bajo|no te oigo",
    [DICTATE_SPEECH_QUIETER] = "más bajo|habla más bajo|baja el volumen|un poco más bajo|muy alto|demasiado alto",
    [DICTATE_SPEECH_HELP] = "qué puedo decir|qué puedes hacer|qué te puedo pedir|ayuda|ayúdame",
    [DICTATE_SPEECH_WAITING] = "qué está esperando|qué hay pendiente|hay algo pendiente",
    [DICTATE_SPEECH_NORMAL] = "velocidad normal|habla normal",
    [DICTATE_SPEECH_COLOURS] = "qué significan los colores|qué significa el color|colores",
    [DICTATE_SPEECH_STATUS] = "qué pasa|qué está pasando|qué ocurre|qué está ocurriendo|estado|qué puedo hacer ahora|"
                              "qué hago ahora|qué tengo que hacer ahora|y ahora qué",
    [DICTATE_SPEECH_HOME] = "inicio|pantalla de inicio|al inicio|ve a inicio|ir a inicio|ve al inicio|vuelve al inicio|"
                            "volver al inicio|ve a la pantalla de inicio|vuelve a la pantalla de inicio",
    [DICTATE_SPEECH_LESSON] = "lección|la lección|empieza la lección|empezar la lección|la lección otra vez|"
                              "repite la lección|enséñame|enséñame otra vez|enséñame de nuevo|cómo uso esto|"
                              "cómo se usa esto|cómo uso el teléfono|cómo se usa el teléfono",
  },
  [FR] = {
    [DICTATE_SPEECH_REPEAT] = "répète|répète ça|répète-le|redis-le|redis ça|encore une fois|pardon|"
                              "qu'est-ce que tu as dit|quoi|comment",
    [DICTATE_SPEECH_FASTER] = "plus vite|parle plus vite|un peu plus vite|trop lent",
    [DICTATE_SPEECH_SLOWER] = "plus lentement|parle plus lentement|moins vite|un peu plus lentement|trop vite",
    [DICTATE_SPEECH_LOUDER] = "plus fort|parle plus fort|monte le son|augmente le volume|un peu plus fort|trop bas|"
                              "je ne t'entends pas",
    [DICTATE_SPEECH_QUIETER] = "moins fort|parle moins fort|baisse le son|baisse le volume|un peu moins fort|trop fort",
    [DICTATE_SPEECH_HELP] = "qu'est-ce que je peux dire|que puis-je dire|que peux-tu faire|qu'est-ce que tu sais faire|"
                            "aide|aide-moi",
    [DICTATE_SPEECH_WAITING] = "qu'est-ce qui attend|quelque chose attend|qu'est-ce qui est en attente",
    [DICTATE_SPEECH_NORMAL] = "vitesse normale|parle normalement",
    [DICTATE_SPEECH_COLOURS] = "que veulent dire les couleurs|que signifient les couleurs|que veut dire la "
                               "couleur|couleurs",
    [DICTATE_SPEECH_STATUS] = "qu'est-ce qui se passe|que se passe-t-il|il se passe quoi|état|statut|"
                              "qu'est-ce que je peux faire maintenant|que puis-je faire maintenant|"
                              "qu'est-ce que je fais maintenant|je fais quoi maintenant|et maintenant",
    [DICTATE_SPEECH_HOME] = "accueil|écran d'accueil|l'écran d'accueil|à l'accueil|retour à l'accueil|"
                            "retourne à l'accueil|reviens à l'accueil|va à l'accueil|aller à l'accueil|"
                            "retour à l'écran d'accueil",
    [DICTATE_SPEECH_LESSON] = "leçon|la leçon|commence la leçon|lance la leçon|refais la leçon|recommence la leçon|"
                              "la leçon encore|apprends-moi|apprends-moi encore|réapprends-moi|comment j'utilise ça|"
                              "comment on utilise ça|comment utiliser ce téléphone|comment je m'en sers",
  },
  [IT] = {
    [DICTATE_SPEECH_REPEAT] = "ripeti|ripetilo|ripeti per favore|dillo di nuovo|di nuovo|cosa hai detto|scusa|cosa|"
                              "come",
    [DICTATE_SPEECH_FASTER] = "più veloce|parla più veloce|più in fretta|un po' più veloce|troppo lento",
    [DICTATE_SPEECH_SLOWER] = "più lento|più lentamente|parla più lentamente|un po' più lento|troppo veloce",
    [DICTATE_SPEECH_LOUDER] = "più forte|parla più forte|alza il volume|un po' più forte|troppo basso|non ti sento",
    [DICTATE_SPEECH_QUIETER] = "più basso|parla più piano|abbassa il volume|un po' più basso|troppo forte",
    [DICTATE_SPEECH_HELP] = "cosa posso dire|cosa sai fare|cosa posso chiederti|aiuto|aiutami",
    [DICTATE_SPEECH_WAITING] = "cosa c'è in attesa|c'è qualcosa in attesa",
    [DICTATE_SPEECH_NORMAL] = "velocità normale|parla normalmente",
    [DICTATE_SPEECH_COLOURS] = "cosa significano i colori|cosa significa il colore|colori",
    [DICTATE_SPEECH_STATUS] = "cosa sta succedendo|che sta succedendo|cosa succede|che succede|stato|"
                              "cosa posso fare adesso|cosa posso fare ora|cosa faccio adesso|cosa faccio ora|e adesso|"
                              "e ora",
    [DICTATE_SPEECH_HOME] = "home|schermata home|alla home|vai alla home|torna alla home|torna alla schermata home|"
                            "schermata iniziale|vai alla schermata iniziale|torna alla schermata iniziale",
    [DICTATE_SPEECH_LESSON] = "lezione|la lezione|inizia la lezione|avvia la lezione|ripeti la lezione|"
                              "rifai la lezione|di nuovo la lezione|insegnami|insegnami di nuovo|come si usa|"
                              "come lo uso|come si usa questo telefono|come uso il telefono",
  },
  [RU] = {
    [DICTATE_SPEECH_REPEAT] = "повтори|повтори пожалуйста|повтори ещё раз|повтори это|ещё раз|что ты сказал|"
                              "что ты сказала|что-что|не расслышал|не расслышала|что|чего|извини",
    [DICTATE_SPEECH_FASTER] = "быстрее|говори быстрее|побыстрее|чуть быстрее|слишком медленно",
    [DICTATE_SPEECH_SLOWER] = "медленнее|говори медленнее|помедленнее|чуть медленнее|слишком быстро",
    [DICTATE_SPEECH_LOUDER] = "громче|говори громче|сделай громче|прибавь громкость|погромче|слишком тихо|не слышу",
    [DICTATE_SPEECH_QUIETER] = "тише|говори тише|сделай тише|убавь громкость|потише|слишком громко",
    [DICTATE_SPEECH_HELP] = "что я могу сказать|что ты умеешь|что можно спросить|помощь|помоги",
    [DICTATE_SPEECH_WAITING] = "что ждёт|что ожидает|что-нибудь ждёт",
    [DICTATE_SPEECH_NORMAL] = "обычная скорость|нормальная скорость|говори нормально",
    [DICTATE_SPEECH_COLOURS] = "что значат цвета|что означают цвета|что значит цвет|цвета",
    [DICTATE_SPEECH_STATUS] = "что происходит|что сейчас происходит|статус|состояние|что мне делать|"
                              "что мне сейчас делать|что делать сейчас|что я могу сделать сейчас|"
                              "что можно сделать сейчас|что теперь|и что теперь",
    [DICTATE_SPEECH_HOME] = "домой|иди домой|вернись домой|главный экран|на главный экран|вернись на главный экран|"
                            "главная|на главную|домашний экран|на домашний экран",
    [DICTATE_SPEECH_LESSON] = "урок|начни урок|начать урок|запусти урок|урок ещё раз|ещё раз урок|повтори урок|"
                              "научи меня|научи меня ещё раз|обучение|как этим пользоваться|"
                              "как пользоваться телефоном|как пользоваться этим телефоном",
  },
  [UK] = {
    [DICTATE_SPEECH_REPEAT] = "повтори|повтори будь ласка|повтори ще раз|повтори це|ще раз|що ти сказав|"
                              "що ти сказала|що-що|не почув|не почула|не розчув|не розчула|що|га|вибач|перепрошую",
    [DICTATE_SPEECH_FASTER] = "швидше|говори швидше|трохи швидше|надто повільно|занадто повільно",
    [DICTATE_SPEECH_SLOWER] = "повільніше|говори повільніше|трохи повільніше|надто швидко|занадто швидко",
    [DICTATE_SPEECH_LOUDER] = "голосніше|говори голосніше|зроби голосніше|додай гучність|збільш гучність|"
                              "трохи голосніше|надто тихо|занадто тихо|не чую",
    [DICTATE_SPEECH_QUIETER] = "тихіше|говори тихіше|зроби тихіше|зменш гучність|трохи тихіше|надто голосно|"
                               "занадто голосно",
    [DICTATE_SPEECH_HELP] = "що я можу сказати|що ти вмієш|що можна спитати|що можна запитати|допомога|допоможи|"
                            "допоможи мені",
    [DICTATE_SPEECH_WAITING] = "що чекає|що очікує|щось чекає",
    [DICTATE_SPEECH_NORMAL] = "звичайна швидкість|нормальна швидкість|говори нормально|звичайний темп",
    [DICTATE_SPEECH_COLOURS] = "що означають кольори|що означає колір|що значать кольори|кольори",
    [DICTATE_SPEECH_STATUS] = "що відбувається|що зараз відбувається|що діється|статус|стан|що мені робити|"
                              "що мені зараз робити|що робити зараз|що я можу зробити зараз|"
                              "що можна зробити зараз|що тепер|і що тепер",
    [DICTATE_SPEECH_HOME] = "додому|йди додому|повернися додому|головний екран|на головний екран|"
                            "повернися на головний екран|головна|на головну|домашній екран|на домашній екран",
    [DICTATE_SPEECH_LESSON] = "урок|почни урок|почати урок|запусти урок|урок ще раз|ще раз урок|повтори урок|"
                              "навчи мене|навчи мене ще раз|навчання|як цим користуватися|"
                              "як користуватися телефоном|як користуватися цим телефоном",
  },
};

DictateSpeechCommand
dictate_offline_speech_command (const char *language, const char *said)
{
  Lang lang = lang_of (language);
  g_autofree char *core = said ? vision_core (language, said) : NULL;

  if (!core || !*core)
    return DICTATE_SPEECH_NONE;
  for (guint c = DICTATE_SPEECH_NONE + 1; c < DICTATE_SPEECH_N; c++)
    if (SPEECH[lang][c] && vision_matches (language, core, SPEECH[lang][c]))
      return c;
  return DICTATE_SPEECH_NONE;
}

/* a11y-redesign-r7 7.2: the lesson ended, as a whole turn; not a bare "stop", which a practice card's "cancel" or a
 * wish to stop Vibe's speech may be */
static const char *const LESSON_SKIP[N_LANG] = {
  [EN] = "skip|skip it|skip this|skip the lesson|skip lesson|stop the lesson|stop lesson|end the lesson|later|"
         "maybe later|not now|another time",
  [DE] = "überspringen|überspring|überspring das|überspring es|lektion überspringen|überspring die lektion|"
         "überspringe die lektion|lektion beenden|beende die lektion|stopp die lektion|lektion stoppen|später|"
         "vielleicht später|nicht jetzt|ein andermal",
  [ES] = "saltar|salta|sáltala|saltar la lección|salta la lección|sáltate la lección|omitir|omite|omitir la lección|"
         "para la lección|parar la lección|detén la lección|termina la lección|luego|más tarde|después|ahora no|"
         "en otro momento",
  [FR] = "passer|passe|passe la leçon|passer la leçon|saute|sauter|saute la leçon|sauter la leçon|arrête la leçon|"
         "arrêter la leçon|stop la leçon|plus tard|pas maintenant|une autre fois",
  [IT] = "salta|saltala|saltare|salta la lezione|saltare la lezione|ferma la lezione|interrompi la lezione|"
         "basta con la lezione|dopo|più tardi|non ora|non adesso|un'altra volta",
  [RU] = "пропустить|пропусти|пропусти урок|пропустить урок|останови урок|закончи урок|хватит урока|стоп урок|"
         "потом|позже|не сейчас|давай потом|в другой раз",
  [UK] = "пропустити|пропусти|пропусти урок|пропустити урок|зупини урок|заверши урок|досить уроку|стоп урок|потім|"
         "пізніше|не зараз|давай потім|іншим разом",
};

gboolean
dictate_offline_lesson_skip_word (const char *language, const char *said)
{
  g_autofree char *core = said ? vision_core (language, said) : NULL;

  return core && *core && vision_matches (language, core, LESSON_SKIP[lang_of (language)]);
}

static const char *const SPEECH_LINES[N_LANG][DICTATE_SPEECH_N_LINES] = {
  [EN] = {
    [DICTATE_SPEECH_NOTHING_YET] = "I haven't said anything yet.",
    [DICTATE_SPEECH_FASTER_LINE] = "Faster.",
    [DICTATE_SPEECH_FASTEST] = "This is as fast as I speak.",
    [DICTATE_SPEECH_SLOWER_LINE] = "Slower.",
    [DICTATE_SPEECH_SLOWEST] = "This is as slow as I speak.",
    [DICTATE_SPEECH_LOUDER_LINE] = "Louder.",
    [DICTATE_SPEECH_QUIETER_LINE] = "Quieter.",
    [DICTATE_SPEECH_NO_VOLUME] = "I'm not allowed to change the phone's settings. You can allow it in Vibe's "
                                 "settings, under What Vibe can use.",
    [DICTATE_SPEECH_HELP_LINE] = "You can ask me to call or text someone. I can read your messages and tell you what "
                                 "you missed. I can set alarms and timers, and answer questions. Say repeat to hear "
                                 "me again. Say faster, slower, louder or quieter to change how I speak. In an "
                                 "emergency, say: call 112.",
    [DICTATE_SPEECH_HELP_KEYS] = "To talk to me, press the power button twice. To stop me, press it once. When I "
                                 "offer something, press volume up to do it, or volume down to cancel. Hold the "
                                 "screen, or say what's happening, to hear where things are. Say lesson to learn the "
                                 "keys again.",
    [DICTATE_SPEECH_NOTHING_WAITING] = "Nothing is waiting.",
    [DICTATE_SPEECH_CARD_WAITING] = "Something is waiting for you on the screen: tap its button, or say cancel.",
    [DICTATE_SPEECH_CARD_KEYS] = "Something is waiting for you. Press volume up to do it, or volume down to cancel.",
    [DICTATE_SPEECH_UNLOCK_FIRST] = "Unlock your phone first, then say repeat.",
    [DICTATE_SPEECH_QUIETEST] = "This is as quiet as I go.",
    [DICTATE_SPEECH_NORMAL_LINE] = "Normal speed.",
    [DICTATE_SPEECH_COLOURS_LINE] = "Light blue means I'm listening. Grey, I'm working on it. Violet, I'm speaking. "
                                    "Green, it's done. Red, it wasn't done. White with a dashed frame means I'm "
                                    "waiting for your yes or no. Yellow is for calls, orange for messages, and pink "
                                    "for alarms, timers and the calendar.",
    [DICTATE_SPEECH_HELP_RINGS] = "When a call rings, volume up answers and volume down declines. When an alarm "
                                  "rings, volume up snoozes it and volume down stops it. One buzz means snoozed, two "
                                  "mean stopped.",
    [DICTATE_SPEECH_CODE_SAY_IT] = "To hear the code again, say repeat.",
  },
  [DE] = {
    [DICTATE_SPEECH_NOTHING_YET] = "Ich habe noch nichts gesagt.",
    [DICTATE_SPEECH_FASTER_LINE] = "Schneller.",
    [DICTATE_SPEECH_FASTEST] = "Schneller spreche ich nicht.",
    [DICTATE_SPEECH_SLOWER_LINE] = "Langsamer.",
    [DICTATE_SPEECH_SLOWEST] = "Langsamer spreche ich nicht.",
    [DICTATE_SPEECH_LOUDER_LINE] = "Lauter.",
    [DICTATE_SPEECH_QUIETER_LINE] = "Leiser.",
    [DICTATE_SPEECH_NO_VOLUME] = "Ich darf die Einstellungen des Telefons nicht ändern. Du kannst es in Vibes "
                                 "Einstellungen erlauben, unter Was Vibe nutzen darf.",
    [DICTATE_SPEECH_HELP_LINE] = "Du kannst mich bitten, jemanden anzurufen oder ihm zu schreiben. Ich kann deine "
                                 "Nachrichten vorlesen und sagen, was du verpasst hast. Ich kann Wecker und Timer "
                                 "stellen und Fragen beantworten. Sag nochmal, um mich noch einmal zu hören. Sag "
                                 "schneller, langsamer, lauter oder leiser, um zu ändern, wie ich spreche. Im "
                                 "Notfall sag: ruf 112 an.",
    [DICTATE_SPEECH_HELP_KEYS] = "Um mit mir zu sprechen, drück zweimal die Ein-/Aus-Taste. Um mich zu stoppen, "
                                 "drück sie einmal. Wenn ich etwas anbiete, drück die Lauter-Taste, um es "
                                 "auszuführen, oder die Leiser-Taste, um abzubrechen. Um zu hören, wie es gerade "
                                 "steht, halte einen Finger auf den Bildschirm oder sag: was ist los. Sag Lektion, um "
                                 "die Tasten noch einmal zu lernen.",
    [DICTATE_SPEECH_NOTHING_WAITING] = "Es wartet nichts.",
    [DICTATE_SPEECH_CARD_WAITING] = "Auf dem Bildschirm wartet etwas auf dich: Tippe auf die Schaltfläche oder sag "
                                    "abbrechen.",
    [DICTATE_SPEECH_CARD_KEYS] = "Etwas wartet auf dich. Drück die Lauter-Taste, um es auszuführen, oder die "
                                 "Leiser-Taste, um abzubrechen.",
    [DICTATE_SPEECH_UNLOCK_FIRST] = "Entsperre zuerst dein Telefon, dann sag nochmal.",
    [DICTATE_SPEECH_QUIETEST] = "Leiser werde ich nicht.",
    [DICTATE_SPEECH_NORMAL_LINE] = "Normales Tempo.",
    [DICTATE_SPEECH_COLOURS_LINE] = "Hellblau heißt, ich höre zu. Grau, ich arbeite daran. Violett, ich spreche. "
                                    "Grün, es ist erledigt. Rot, es wurde nicht erledigt. Weiß mit gestricheltem "
                                    "Rahmen heißt, ich warte auf dein Ja oder Nein. Gelb steht für Anrufe, Orange "
                                    "für Nachrichten und Rosa für Wecker, Timer und den Kalender.",
    [DICTATE_SPEECH_HELP_RINGS] = "Wenn ein Anruf klingelt, nimmt die Lauter-Taste ihn an und die Leiser-Taste lehnt "
                                  "ihn ab. Wenn ein Wecker klingelt: die Lauter-Taste heißt Schlummern, die "
                                  "Leiser-Taste stellt ihn aus. Einmal Vibrieren heißt Schlummern, zweimal heißt "
                                  "aus.",
    [DICTATE_SPEECH_CODE_SAY_IT] = "Um den Code noch einmal zu hören, sag nochmal.",
  },
  [ES] = {
    [DICTATE_SPEECH_NOTHING_YET] = "Todavía no he dicho nada.",
    [DICTATE_SPEECH_FASTER_LINE] = "Más rápido.",
    [DICTATE_SPEECH_FASTEST] = "No hablo más rápido que esto.",
    [DICTATE_SPEECH_SLOWER_LINE] = "Más despacio.",
    [DICTATE_SPEECH_SLOWEST] = "No hablo más despacio que esto.",
    [DICTATE_SPEECH_LOUDER_LINE] = "Más alto.",
    [DICTATE_SPEECH_QUIETER_LINE] = "Más bajo.",
    [DICTATE_SPEECH_NO_VOLUME] = "No tengo permiso para cambiar los ajustes del teléfono. Puedes permitirlo en los "
                                 "ajustes de Vibe, en Lo que Vibe puede usar.",
    [DICTATE_SPEECH_HELP_LINE] = "Puedes pedirme que llame o escriba a alguien. Puedo leer tus mensajes y decirte lo "
                                 "que te has perdido. Puedo poner alarmas y temporizadores, y responder preguntas. "
                                 "Di otra vez para oírme de nuevo. Di más rápido, más despacio, más alto o más bajo "
                                 "para cambiar cómo hablo. En una emergencia, di: llama al 112.",
    [DICTATE_SPEECH_HELP_KEYS] = "Para hablarme, pulsa dos veces el botón de encendido. Para pararme, púlsalo una "
                                 "vez. Cuando te ofrezca algo, pulsa subir volumen para hacerlo, o bajar volumen "
                                 "para cancelar. Para saber cómo van las cosas, mantén un dedo en la pantalla o di: "
                                 "qué pasa. Di lección para volver a aprender los botones.",
    [DICTATE_SPEECH_NOTHING_WAITING] = "No hay nada pendiente.",
    [DICTATE_SPEECH_CARD_WAITING] = "Algo te espera en la pantalla: toca su botón o di cancelar.",
    [DICTATE_SPEECH_CARD_KEYS] = "Algo te espera. Pulsa subir volumen para hacerlo, o bajar volumen para cancelar.",
    [DICTATE_SPEECH_UNLOCK_FIRST] = "Primero desbloquea el teléfono y luego di otra vez.",
    [DICTATE_SPEECH_QUIETEST] = "No bajo más que esto.",
    [DICTATE_SPEECH_NORMAL_LINE] = "Velocidad normal.",
    [DICTATE_SPEECH_COLOURS_LINE] = "Azul claro significa que te escucho. Gris, que estoy trabajando. Violeta, que "
                                    "estoy hablando. Verde, que está hecho. Rojo, que no se hizo. Blanco con un "
                                    "marco discontinuo significa que espero tu sí o tu no. Amarillo es para "
                                    "llamadas, naranja para mensajes y rosa para alarmas, temporizadores y el "
                                    "calendario.",
    [DICTATE_SPEECH_HELP_RINGS] = "Cuando suena una llamada, subir volumen contesta y bajar volumen la rechaza. "
                                  "Cuando suena una alarma, subir volumen la pospone y bajar volumen la apaga. Una "
                                  "vibración significa pospuesta, dos, apagada.",
    [DICTATE_SPEECH_CODE_SAY_IT] = "Para volver a oír el código, di otra vez.",
  },
  [FR] = {
    [DICTATE_SPEECH_NOTHING_YET] = "Je n'ai encore rien dit.",
    [DICTATE_SPEECH_FASTER_LINE] = "Plus vite.",
    [DICTATE_SPEECH_FASTEST] = "Je ne parle pas plus vite.",
    [DICTATE_SPEECH_SLOWER_LINE] = "Plus lentement.",
    [DICTATE_SPEECH_SLOWEST] = "Je ne parle pas plus lentement.",
    [DICTATE_SPEECH_LOUDER_LINE] = "Plus fort.",
    [DICTATE_SPEECH_QUIETER_LINE] = "Moins fort.",
    [DICTATE_SPEECH_NO_VOLUME] = "Je n'ai pas le droit de changer les réglages du téléphone. Vous pouvez l'autoriser "
                                 "dans les réglages de Vibe, sous Ce que Vibe peut utiliser.",
    [DICTATE_SPEECH_HELP_LINE] = "Vous pouvez me demander d'appeler quelqu'un ou de lui écrire. Je peux lire vos "
                                 "messages et dire ce que vous avez manqué. Je peux mettre des alarmes et des "
                                 "minuteurs, et répondre aux questions. Dites répète pour m'entendre de nouveau. "
                                 "Dites plus vite, plus lentement, plus fort ou moins fort pour changer ma façon de "
                                 "parler. En cas d'urgence, dites : appelle le 112.",
    [DICTATE_SPEECH_HELP_KEYS] = "Pour me parler, appuyez deux fois sur le bouton marche/arrêt. Pour m'arrêter, "
                                 "appuyez une fois. Quand je propose quelque chose, appuyez sur volume plus pour le "
                                 "faire, ou volume moins pour annuler. Pour savoir où on en est, gardez un doigt sur "
                                 "l'écran ou dites : qu'est-ce qui se passe. Dites leçon pour réapprendre les "
                                 "touches.",
    [DICTATE_SPEECH_NOTHING_WAITING] = "Rien n'attend.",
    [DICTATE_SPEECH_CARD_WAITING] = "Quelque chose vous attend à l'écran : touchez son bouton, ou dites annuler.",
    [DICTATE_SPEECH_CARD_KEYS] = "Quelque chose vous attend. Appuyez sur volume plus pour le faire, ou volume moins "
                                 "pour annuler.",
    [DICTATE_SPEECH_UNLOCK_FIRST] = "Déverrouillez d'abord le téléphone, puis dites répète.",
    [DICTATE_SPEECH_QUIETEST] = "Je ne parle pas moins fort.",
    [DICTATE_SPEECH_NORMAL_LINE] = "Vitesse normale.",
    [DICTATE_SPEECH_COLOURS_LINE] = "Bleu clair veut dire que j'écoute. Gris, que je travaille. Violet, que je "
                                    "parle. Vert, que c'est fait. Rouge, que ce n'est pas fait. Blanc avec un cadre "
                                    "en pointillés veut dire que j'attends votre oui ou votre non. Jaune, c'est pour "
                                    "les appels, orange pour les messages et rose pour les alarmes, minuteurs et le "
                                    "calendrier.",
    [DICTATE_SPEECH_HELP_RINGS] = "Quand un appel sonne, volume plus répond et volume moins refuse. Quand une alarme "
                                  "sonne, volume plus la reporte et volume moins l'arrête. Une vibration veut dire "
                                  "reportée, deux, arrêtée.",
    [DICTATE_SPEECH_CODE_SAY_IT] = "Pour réentendre le code, dites répète.",
  },
  [IT] = {
    [DICTATE_SPEECH_NOTHING_YET] = "Non ho ancora detto niente.",
    [DICTATE_SPEECH_FASTER_LINE] = "Più veloce.",
    [DICTATE_SPEECH_FASTEST] = "Non parlo più veloce di così.",
    [DICTATE_SPEECH_SLOWER_LINE] = "Più lento.",
    [DICTATE_SPEECH_SLOWEST] = "Non parlo più lento di così.",
    [DICTATE_SPEECH_LOUDER_LINE] = "Più forte.",
    [DICTATE_SPEECH_QUIETER_LINE] = "Più basso.",
    [DICTATE_SPEECH_NO_VOLUME] = "Non posso cambiare le impostazioni del telefono. Puoi permetterlo nelle "
                                 "impostazioni di Vibe, in Cosa può usare Vibe.",
    [DICTATE_SPEECH_HELP_LINE] = "Puoi chiedermi di chiamare o scrivere a qualcuno. Posso leggere i tuoi messaggi e "
                                 "dirti cosa ti è sfuggito. Posso mettere sveglie e timer, e rispondere alle "
                                 "domande. Di' ripeti per sentirmi di nuovo. Di' più veloce, più lento, più forte o "
                                 "più basso per cambiare come parlo. In un'emergenza, di': chiama il 112.",
    [DICTATE_SPEECH_HELP_KEYS] = "Per parlarmi, premi due volte il tasto di accensione. Per fermarmi, premilo una "
                                 "volta. Quando ti propongo qualcosa, premi volume su per farlo, o volume giù per "
                                 "annullare. Per sapere a che punto sei, tieni un dito sullo schermo o di': cosa sta "
                                 "succedendo. Di' lezione per imparare di nuovo i tasti.",
    [DICTATE_SPEECH_NOTHING_WAITING] = "Non c'è niente in attesa.",
    [DICTATE_SPEECH_CARD_WAITING] = "Qualcosa ti aspetta sullo schermo: tocca il suo pulsante, o di' annulla.",
    [DICTATE_SPEECH_CARD_KEYS] = "Qualcosa ti aspetta. Premi volume su per farlo, o volume giù per annullare.",
    [DICTATE_SPEECH_UNLOCK_FIRST] = "Prima sblocca il telefono, poi di' ripeti.",
    [DICTATE_SPEECH_QUIETEST] = "Più basso di così non vado.",
    [DICTATE_SPEECH_NORMAL_LINE] = "Velocità normale.",
    [DICTATE_SPEECH_COLOURS_LINE] = "Azzurro significa che ti ascolto. Grigio, che ci sto lavorando. Viola, che sto "
                                    "parlando. Verde, che è fatto. Rosso, che non è stato fatto. Bianco con una "
                                    "cornice tratteggiata significa che aspetto il tuo sì o il tuo no. Giallo è per "
                                    "le chiamate, arancione per i messaggi e rosa per sveglie, timer e calendario.",
    [DICTATE_SPEECH_HELP_RINGS] = "Quando squilla una chiamata, volume su risponde e volume giù rifiuta. Quando "
                                  "suona una sveglia, volume su la posticipa e volume giù la ferma. Una vibrazione "
                                  "vuol dire posticipata, due, fermata.",
    [DICTATE_SPEECH_CODE_SAY_IT] = "Per sentire di nuovo il codice, di' ripeti.",
  },
  [RU] = {
    [DICTATE_SPEECH_NOTHING_YET] = "Мне пока нечего повторить.",
    [DICTATE_SPEECH_FASTER_LINE] = "Быстрее.",
    [DICTATE_SPEECH_FASTEST] = "Быстрее я не говорю.",
    [DICTATE_SPEECH_SLOWER_LINE] = "Медленнее.",
    [DICTATE_SPEECH_SLOWEST] = "Медленнее я не говорю.",
    [DICTATE_SPEECH_LOUDER_LINE] = "Громче.",
    [DICTATE_SPEECH_QUIETER_LINE] = "Тише.",
    [DICTATE_SPEECH_NO_VOLUME] = "Мне нельзя менять настройки телефона. Это можно разрешить в настройках Vibe, в "
                                 "разделе «Что может использовать Vibe».",
    [DICTATE_SPEECH_HELP_LINE] = "Вы можете попросить меня позвонить или написать кому-то. Я могу прочитать ваши "
                                 "сообщения и рассказать, что вы пропустили. Я могу ставить будильники и таймеры и "
                                 "отвечать на вопросы. Скажите «повтори», чтобы услышать меня ещё раз. Скажите "
                                 "«быстрее», «медленнее», «громче» или «тише», чтобы изменить, как я говорю. В "
                                 "экстренном случае скажите: позвони 112.",
    [DICTATE_SPEECH_HELP_KEYS] = "Чтобы поговорить со мной, нажмите кнопку питания дважды. Чтобы остановить меня, "
                                 "нажмите её один раз. Когда я что-то предлагаю, нажмите кнопку громкости вверх, "
                                 "чтобы сделать это, или вниз, чтобы отменить. Чтобы узнать, как обстоят дела, "
                                 "подержите палец на экране или скажите «что происходит». Скажите «урок», чтобы "
                                 "ещё раз пройти кнопки.",
    [DICTATE_SPEECH_NOTHING_WAITING] = "Ничего не ждёт.",
    [DICTATE_SPEECH_CARD_WAITING] = "На экране вас что-то ждёт: нажмите его кнопку или скажите «отмена».",
    [DICTATE_SPEECH_CARD_KEYS] = "Вас что-то ждёт. Нажмите кнопку громкости вверх, чтобы сделать это, или вниз, чтобы "
                                 "отменить.",
    [DICTATE_SPEECH_UNLOCK_FIRST] = "Сначала разблокируйте телефон, потом скажите «повтори».",
    [DICTATE_SPEECH_QUIETEST] = "Тише я не говорю.",
    [DICTATE_SPEECH_NORMAL_LINE] = "Обычная скорость.",
    [DICTATE_SPEECH_COLOURS_LINE] = "Голубой значит, что я слушаю. Серый — я работаю. Фиолетовый — я говорю. Зелёный "
                                    "— сделано. Красный — не сделано. Белый с пунктирной рамкой значит, что я жду "
                                    "вашего «да» или «нет». Жёлтый — для звонков, оранжевый — для сообщений, розовый "
                                    "— для будильников, таймеров и календаря.",
    [DICTATE_SPEECH_HELP_RINGS] = "Когда звонят, громкость вверх отвечает, а вниз отклоняет. Когда звенит будильник, "
                                  "громкость вверх откладывает его, а вниз выключает. Одна вибрация значит "
                                  "«отложен», две — «выключен».",
    [DICTATE_SPEECH_CODE_SAY_IT] = "Чтобы услышать код ещё раз, скажите «повтори».",
  },
  [UK] = {
    [DICTATE_SPEECH_NOTHING_YET] = "Мені поки що нічого повторювати.",
    [DICTATE_SPEECH_FASTER_LINE] = "Швидше.",
    [DICTATE_SPEECH_FASTEST] = "Швидше я не говорю.",
    [DICTATE_SPEECH_SLOWER_LINE] = "Повільніше.",
    [DICTATE_SPEECH_SLOWEST] = "Повільніше я не говорю.",
    [DICTATE_SPEECH_LOUDER_LINE] = "Голосніше.",
    [DICTATE_SPEECH_QUIETER_LINE] = "Тихіше.",
    [DICTATE_SPEECH_NO_VOLUME] = "Мені не можна змінювати налаштування телефона. Це можна дозволити в налаштуваннях "
                                 "Vibe, у розділі «Що може використовувати Vibe».",
    [DICTATE_SPEECH_HELP_LINE] = "Ви можете попросити мене комусь зателефонувати або написати. Я можу прочитати ваші "
                                 "повідомлення й розповісти, що ви пропустили. Я можу ставити будильники й таймери "
                                 "та відповідати на запитання. Скажіть «повтори», щоб почути мене ще раз. Скажіть "
                                 "«швидше», «повільніше», «голосніше» або «тихіше», щоб змінити, як я говорю. У разі "
                                 "небезпеки скажіть: подзвони 112.",
    [DICTATE_SPEECH_HELP_KEYS] = "Щоб поговорити зі мною, двічі натисніть кнопку живлення. Щоб зупинити мене, "
                                 "натисніть її один раз. Коли я щось пропоную, натисніть кнопку гучності вгору, щоб "
                                 "зробити це, або вниз, щоб скасувати. Щоб почути, як ідуть справи, потримайте палець "
                                 "на екрані або скажіть «що відбувається». Скажіть «урок», щоб ще раз пройти кнопки.",
    [DICTATE_SPEECH_NOTHING_WAITING] = "Нічого не чекає.",
    [DICTATE_SPEECH_CARD_WAITING] = "На екрані на вас щось чекає: натисніть його кнопку або скажіть «скасувати».",
    [DICTATE_SPEECH_CARD_KEYS] = "На вас щось чекає. Натисніть кнопку гучності вгору, щоб зробити це, або вниз, щоб "
                                 "скасувати.",
    [DICTATE_SPEECH_UNLOCK_FIRST] = "Спершу розблокуйте телефон, потім скажіть «повтори».",
    [DICTATE_SPEECH_QUIETEST] = "Тихіше я не говорю.",
    [DICTATE_SPEECH_NORMAL_LINE] = "Звичайна швидкість.",
    [DICTATE_SPEECH_COLOURS_LINE] = "Блакитний означає, що я слухаю. Сірий — я працюю. Фіолетовий — я говорю. "
                                    "Зелений — зроблено. Червоний — не зроблено. Білий із пунктирною рамкою означає, "
                                    "що я чекаю вашого «так» чи «ні». Жовтий — для дзвінків, помаранчевий — для "
                                    "повідомлень, рожевий — для будильників, таймерів і календаря.",
    [DICTATE_SPEECH_HELP_RINGS] = "Коли дзвонять, гучність вгору відповідає, а вниз відхиляє. Коли дзвонить "
                                  "будильник, гучність вгору відкладає його, а вниз вимикає. Одна вібрація означає "
                                  "«відкладено», дві — «вимкнено».",
    [DICTATE_SPEECH_CODE_SAY_IT] = "Щоб почути код ще раз, скажіть «повтори».",
  },
};

const char *
dictate_offline_speech_line (const char *language, DictateSpeechLine line)
{
  g_return_val_if_fail (line < DICTATE_SPEECH_N_LINES, "");
  return SPEECH_LINES[lang_of (language)][line];
}

/* ---------------- a new text announced in Vision help (a11y-r3 item 10) ---------------- */

/* the whole turn, after the announcement */
static const char *const MESSAGE_READ[N_LANG] = {
  [EN] = "read it|read|read it to me|read it out|read the message|read me the message|what does it say|"
         "what did they say|play it",
  [DE] = "lies vor|lies es vor|lies sie vor|vorlesen|lies die nachricht vor|was steht drin|was schreibt sie|"
         "was schreibt er",
  [ES] = "léelo|léemelo|lee|leer|lee el mensaje|léeme el mensaje|qué dice",
  [FR] = "lis-le|lis le|lis|lis-moi le message|lis le message|qu'est-ce qu'il dit|que dit-il",
  [IT] = "leggilo|leggi|leggimelo|leggi il messaggio|cosa dice",
  [RU] = "прочитай|прочти|прочитай его|прочитай сообщение|что там|что пишет",
  [UK] = "прочитай|прочитай його|прочитай мені|прочитай повідомлення|що там|що пише",
};

/* and right after the announcement only (a11y-r5 #5): a "yes" later is an answer to something else */
static const char *const MESSAGE_YES[N_LANG] = {
  [EN] = "yes|yeah|ok|okay|sure|go ahead",
  [DE] = "ja|okay|klar|gerne",
  [ES] = "sí|vale|claro",
  [FR] = "oui|d'accord|vas-y",
  [IT] = "sì|va bene|certo",
  [RU] = "да|давай|ага|хорошо",
  [UK] = "так|давай|ага|добре|гаразд",
};

gboolean
dictate_offline_message_read_word (const char *language, const char *said, gboolean right_after)
{
  g_autofree char *core = said ? vision_core (language, said) : NULL;
  Lang lang = lang_of (language);

  return core && *core && (vision_matches (language, core, MESSAGE_READ[lang])
                           || (right_after && vision_matches (language, core, MESSAGE_YES[lang])));
}

static const char *const MESSAGE_LINES[N_LANG][DICTATE_MESSAGE_N_LINES] = {
  [EN] = {
    [DICTATE_MESSAGE_NEW_KEYS] = "New message from %s. Press volume up to hear it.",
    [DICTATE_MESSAGE_NEW_VOICE] = "New message from %s. Say read it to hear it.",
    [DICTATE_MESSAGE_CODE] = "You got a code from %s. If you didn't ask for one, someone may be trying to get into "
                             "your account. Never tell it to anyone, even if they say they are from the company. Say "
                             "read me the code to hear it.",
    [DICTATE_MESSAGE_SAYS] = "%s says: %s",
    [DICTATE_MESSAGE_LOCKED] = "Unlock your phone first, then say read it.",
    [DICTATE_MESSAGE_GONE] = "That message isn't there any more.",
    [DICTATE_MESSAGE_NUMBER] = "a number ending in %s",
    [DICTATE_MESSAGE_BUSY] = "While you were busy, a new message came, from %s. Say read it to hear it.",
  },
  [DE] = {
    [DICTATE_MESSAGE_NEW_KEYS] = "Neue Nachricht von %s. Drück die Lauter-Taste, um sie zu hören.",
    [DICTATE_MESSAGE_NEW_VOICE] = "Neue Nachricht von %s. Sag lies vor, um sie zu hören.",
    [DICTATE_MESSAGE_CODE] = "Du hast einen Code von %s bekommen. Wenn du keinen angefordert hast, versucht "
                             "vielleicht jemand, in dein Konto zu kommen. Sag ihn niemandem, auch wenn er sagt, er "
                             "sei von der Firma. Sag lies mir den Code vor, um ihn zu hören.",
    [DICTATE_MESSAGE_SAYS] = "%s schreibt: %s",
    [DICTATE_MESSAGE_LOCKED] = "Entsperre zuerst dein Telefon, dann sag lies vor.",
    [DICTATE_MESSAGE_GONE] = "Diese Nachricht ist nicht mehr da.",
    [DICTATE_MESSAGE_NUMBER] = "einer Nummer, die auf %s endet",
    [DICTATE_MESSAGE_BUSY] = "Während du beschäftigt warst, kam eine neue Nachricht von %s. Sag lies vor, um sie zu "
                             "hören.",
  },
  [ES] = {
    [DICTATE_MESSAGE_NEW_KEYS] = "Mensaje nuevo de %s. Pulsa subir volumen para oírlo.",
    [DICTATE_MESSAGE_NEW_VOICE] = "Mensaje nuevo de %s. Di léelo para oírlo.",
    [DICTATE_MESSAGE_CODE] = "Te ha llegado un código de %s. Si no lo has pedido, puede que alguien intente entrar "
                             "en tu cuenta. No se lo digas nunca a nadie, aunque diga que es de la empresa. Di léeme "
                             "el código para oírlo.",
    [DICTATE_MESSAGE_SAYS] = "%s dice: %s",
    [DICTATE_MESSAGE_LOCKED] = "Primero desbloquea el teléfono y luego di léelo.",
    [DICTATE_MESSAGE_GONE] = "Ese mensaje ya no está.",
    [DICTATE_MESSAGE_NUMBER] = "un número que termina en %s",
    [DICTATE_MESSAGE_BUSY] = "Mientras estabas ocupado, llegó un mensaje nuevo de %s. Di léelo para oírlo.",
  },
  [FR] = {
    [DICTATE_MESSAGE_NEW_KEYS] = "Nouveau message. Expéditeur : %s. Appuyez sur volume plus pour l'entendre.",
    [DICTATE_MESSAGE_NEW_VOICE] = "Nouveau message. Expéditeur : %s. Dites lis-le pour l'entendre.",
    [DICTATE_MESSAGE_CODE] = "Vous avez reçu un code. Expéditeur : %s. Si vous n'en avez pas demandé, quelqu'un "
                             "essaie peut-être d'entrer dans votre compte. Ne le donnez jamais à personne, même à "
                             "quelqu'un qui dit venir de l'entreprise. Dites lis-moi le code pour l'entendre.",
    [DICTATE_MESSAGE_SAYS] = "%s écrit : %s",
    [DICTATE_MESSAGE_LOCKED] = "Déverrouillez d'abord le téléphone, puis dites lis-le.",
    [DICTATE_MESSAGE_GONE] = "Ce message n'est plus là.",
    [DICTATE_MESSAGE_NUMBER] = "un numéro se terminant par %s",
    [DICTATE_MESSAGE_BUSY] = "Pendant ce temps, un nouveau message est arrivé. Expéditeur : %s. Dites lis-le pour "
                                "l'entendre.",
  },
  [IT] = {
    [DICTATE_MESSAGE_NEW_KEYS] = "Nuovo messaggio da %s. Premi volume su per sentirlo.",
    [DICTATE_MESSAGE_NEW_VOICE] = "Nuovo messaggio da %s. Di' leggilo per sentirlo.",
    [DICTATE_MESSAGE_CODE] = "Ti è arrivato un codice da %s. Se non l'hai chiesto, forse qualcuno sta cercando di "
                             "entrare nel tuo account. Non dirlo mai a nessuno, anche se dice di essere "
                             "dell'azienda. Di' leggimi il codice per sentirlo.",
    [DICTATE_MESSAGE_SAYS] = "%s scrive: %s",
    [DICTATE_MESSAGE_LOCKED] = "Prima sblocca il telefono, poi di' leggilo.",
    [DICTATE_MESSAGE_GONE] = "Quel messaggio non c'è più.",
    [DICTATE_MESSAGE_NUMBER] = "un numero che finisce con %s",
    [DICTATE_MESSAGE_BUSY] = "Mentre eri occupato, è arrivato un nuovo messaggio da %s. Di' leggilo per sentirlo.",
  },
  [RU] = {
    [DICTATE_MESSAGE_NEW_KEYS] = "Новое сообщение. Отправитель: %s. Нажмите кнопку громкости вверх, чтобы его "
                                 "услышать.",
    [DICTATE_MESSAGE_NEW_VOICE] = "Новое сообщение. Отправитель: %s. Скажите «прочитай», чтобы его услышать.",
    [DICTATE_MESSAGE_CODE] = "Вам пришёл код. Отправитель: %s. Если вы его не запрашивали, возможно, кто-то пытается "
                             "войти в ваш аккаунт. Никогда никому его не называйте, даже если говорят, что они из "
                             "компании. Скажите «прочитай код», чтобы его услышать.",
    [DICTATE_MESSAGE_SAYS] = "%s пишет: %s",
    [DICTATE_MESSAGE_LOCKED] = "Сначала разблокируйте телефон, потом скажите «прочитай».",
    [DICTATE_MESSAGE_GONE] = "Этого сообщения больше нет.",
    [DICTATE_MESSAGE_NUMBER] = "номер, который заканчивается на %s",
    [DICTATE_MESSAGE_BUSY] = "Пока вы были заняты, пришло новое сообщение. Отправитель: %s. Скажите «прочитай», "
                             "чтобы его услышать.",
  },
  [UK] = {
    [DICTATE_MESSAGE_NEW_KEYS] = "Нове повідомлення. Відправник: %s. Натисніть кнопку гучності вгору, щоб його "
                                 "почути.",
    [DICTATE_MESSAGE_NEW_VOICE] = "Нове повідомлення. Відправник: %s. Скажіть «прочитай», щоб його почути.",
    [DICTATE_MESSAGE_CODE] = "Вам прийшов код. Відправник: %s. Якщо ви його не запитували, можливо, хтось намагається "
                             "увійти у ваш обліковий запис. Ніколи нікому його не називайте, навіть якщо кажуть, що "
                             "вони з компанії. Скажіть «прочитай код», щоб його почути.",
    [DICTATE_MESSAGE_SAYS] = "%s пише: %s",
    [DICTATE_MESSAGE_LOCKED] = "Спершу розблокуйте телефон, потім скажіть «прочитай».",
    [DICTATE_MESSAGE_GONE] = "Цього повідомлення вже немає.",
    [DICTATE_MESSAGE_NUMBER] = "номер, що закінчується на %s",
    [DICTATE_MESSAGE_BUSY] = "Поки ви були зайняті, прийшло нове повідомлення. Відправник: %s. Скажіть «прочитай», "
                             "щоб його почути.",
  },
};

const char *
dictate_offline_message_line (const char *language, DictateMessageLine line)
{
  g_return_val_if_fail (line < DICTATE_MESSAGE_N_LINES, "");
  return MESSAGE_LINES[lang_of (language)][line];
}

/* a11y-r3 item 13: each colour of Vision help's band named once, the first time it shows (ui-r3-settings.md §3.5) */
static const char *const COLOUR_LINES[N_LANG][DICTATE_COLOUR_N_LINES] = {
  [EN] = {
    [DICTATE_COLOUR_LISTENING] = "Light blue on the screen means I'm listening.",
    [DICTATE_COLOUR_WORKING] = "Grey means I'm working on it.",
    [DICTATE_COLOUR_SPEAKING] = "Violet means I'm speaking.",
    [DICTATE_COLOUR_NOT_DONE] = "Red means it wasn't done.",
    [DICTATE_COLOUR_WAITING] = "White with a dashed frame means I'm waiting for your yes or no.",
    [DICTATE_COLOUR_CALLS] = "Yellow is for calls.",
    [DICTATE_COLOUR_MESSAGES] = "Orange is for messages.",
    [DICTATE_COLOUR_TIME] = "Pink is for alarms, timers and the calendar.",
    [DICTATE_COLOUR_DONE] = "Green means it's done.",
  },
  [DE] = {
    [DICTATE_COLOUR_LISTENING] = "Hellblau auf dem Bildschirm heißt, ich höre zu.",
    [DICTATE_COLOUR_WORKING] = "Grau heißt, ich arbeite daran.",
    [DICTATE_COLOUR_SPEAKING] = "Violett heißt, ich spreche.",
    [DICTATE_COLOUR_NOT_DONE] = "Rot heißt, es wurde nicht erledigt.",
    [DICTATE_COLOUR_WAITING] = "Weiß mit gestricheltem Rahmen heißt, ich warte auf dein Ja oder Nein.",
    [DICTATE_COLOUR_CALLS] = "Gelb steht für Anrufe.",
    [DICTATE_COLOUR_MESSAGES] = "Orange steht für Nachrichten.",
    [DICTATE_COLOUR_TIME] = "Rosa steht für Wecker, Timer und den Kalender.",
    [DICTATE_COLOUR_DONE] = "Grün heißt, es ist erledigt.",
  },
  [ES] = {
    [DICTATE_COLOUR_LISTENING] = "El azul claro en la pantalla significa que te escucho.",
    [DICTATE_COLOUR_WORKING] = "El gris significa que estoy trabajando.",
    [DICTATE_COLOUR_SPEAKING] = "El violeta significa que estoy hablando.",
    [DICTATE_COLOUR_NOT_DONE] = "El rojo significa que no se hizo.",
    [DICTATE_COLOUR_WAITING] = "El blanco con un marco discontinuo significa que espero tu sí o tu no.",
    [DICTATE_COLOUR_CALLS] = "El amarillo es para las llamadas.",
    [DICTATE_COLOUR_MESSAGES] = "El naranja es para los mensajes.",
    [DICTATE_COLOUR_TIME] = "El rosa es para alarmas, temporizadores y el calendario.",
    [DICTATE_COLOUR_DONE] = "El verde significa que está hecho.",
  },
  [FR] = {
    [DICTATE_COLOUR_LISTENING] = "Le bleu clair à l'écran veut dire que j'écoute.",
    [DICTATE_COLOUR_WORKING] = "Le gris veut dire que je travaille.",
    [DICTATE_COLOUR_SPEAKING] = "Le violet veut dire que je parle.",
    [DICTATE_COLOUR_NOT_DONE] = "Le rouge veut dire que ce n'est pas fait.",
    [DICTATE_COLOUR_WAITING] = "Le blanc avec un cadre en pointillés veut dire que j'attends votre oui ou votre non.",
    [DICTATE_COLOUR_CALLS] = "Le jaune, c'est pour les appels.",
    [DICTATE_COLOUR_MESSAGES] = "L'orange, c'est pour les messages.",
    [DICTATE_COLOUR_TIME] = "Le rose, c'est pour les alarmes, les minuteurs et le calendrier.",
    [DICTATE_COLOUR_DONE] = "Le vert veut dire que c'est fait.",
  },
  [IT] = {
    [DICTATE_COLOUR_LISTENING] = "L'azzurro sullo schermo significa che ti ascolto.",
    [DICTATE_COLOUR_WORKING] = "Il grigio significa che ci sto lavorando.",
    [DICTATE_COLOUR_SPEAKING] = "Il viola significa che sto parlando.",
    [DICTATE_COLOUR_NOT_DONE] = "Il rosso significa che non è stato fatto.",
    [DICTATE_COLOUR_WAITING] = "Il bianco con una cornice tratteggiata significa che aspetto il tuo sì o il tuo no.",
    [DICTATE_COLOUR_CALLS] = "Il giallo è per le chiamate.",
    [DICTATE_COLOUR_MESSAGES] = "L'arancione è per i messaggi.",
    [DICTATE_COLOUR_TIME] = "Il rosa è per sveglie, timer e calendario.",
    [DICTATE_COLOUR_DONE] = "Il verde significa che è fatto.",
  },
  [RU] = {
    [DICTATE_COLOUR_LISTENING] = "Голубой на экране значит, что я слушаю.",
    [DICTATE_COLOUR_WORKING] = "Серый значит, что я работаю.",
    [DICTATE_COLOUR_SPEAKING] = "Фиолетовый значит, что я говорю.",
    [DICTATE_COLOUR_NOT_DONE] = "Красный значит, что не сделано.",
    [DICTATE_COLOUR_WAITING] = "Белый с пунктирной рамкой значит, что я жду вашего «да» или «нет».",
    [DICTATE_COLOUR_CALLS] = "Жёлтый — для звонков.",
    [DICTATE_COLOUR_MESSAGES] = "Оранжевый — для сообщений.",
    [DICTATE_COLOUR_TIME] = "Розовый — для будильников, таймеров и календаря.",
    [DICTATE_COLOUR_DONE] = "Зелёный значит, что сделано.",
  },
  [UK] = {
    [DICTATE_COLOUR_LISTENING] = "Блакитний на екрані означає, що я слухаю.",
    [DICTATE_COLOUR_WORKING] = "Сірий означає, що я працюю.",
    [DICTATE_COLOUR_SPEAKING] = "Фіолетовий означає, що я говорю.",
    [DICTATE_COLOUR_NOT_DONE] = "Червоний означає, що не зроблено.",
    [DICTATE_COLOUR_WAITING] = "Білий із пунктирною рамкою означає, що я чекаю вашого «так» чи «ні».",
    [DICTATE_COLOUR_CALLS] = "Жовтий — для дзвінків.",
    [DICTATE_COLOUR_MESSAGES] = "Помаранчевий — для повідомлень.",
    [DICTATE_COLOUR_TIME] = "Рожевий — для будильників, таймерів і календаря.",
    [DICTATE_COLOUR_DONE] = "Зелений означає, що зроблено.",
  },
};

const char *
dictate_offline_colour_line (const char *language, DictateColourLine line)
{
  g_return_val_if_fail (line < DICTATE_COLOUR_N_LINES, NULL);
  return COLOUR_LINES[lang_of (language)][line];
}

/* ---------------- what's happening, and the first-run lesson (a11y-redesign-r7) ---------------- */

/* 2.8, 4.3, 7.3: the moment's state, short and calm. The time as each language's time reply says it (REPLIES); in
 * Russian the battery is "%d%%", which its voice reads agreeing with the number ("52 процента"), where a word after
 * %d would not agree; Ukrainian's voice reads "%" with no agreement, so there the number comes after a colon */
static const char *const STATUS_LINES[N_LANG][DICTATE_STATUS_N_LINES] = {
  [EN] = {
    [DICTATE_STATUS_READY] = "Ready.",
    [DICTATE_STATUS_TIME_BATTERY] = "It's %s. Battery %d percent.",
    [DICTATE_STATUS_TIME_BATTERY_CHARGING] = "It's %s. Battery %d percent, charging.",
    [DICTATE_STATUS_TIME_ONLY] = "It's %s.",
    [DICTATE_STATUS_MESSAGES] = "New messages: %d.",
    [DICTATE_STATUS_MISSED] = "Missed calls: %d.",
    [DICTATE_STATUS_TALK_HINT] = "Press the power button twice to talk.",
    [DICTATE_STATUS_CARD] = "Waiting for you: %s. Volume up does it, volume down cancels it.",
    [DICTATE_STATUS_LISTENING] = "I'm listening.",
    [DICTATE_STATUS_WORKING] = "I'm working on it.",
    [DICTATE_STATUS_SPEAKING] = "Press the power button once to stop me.",
    [DICTATE_STATUS_IN_CALL] = "You're in a call. Press the power button once to hang up.",
    [DICTATE_STATUS_HOME] = "Home.",
    [DICTATE_STATUS_OFFLINE] = "I'm offline. The time, alarms, calls and texts still work.",
    [DICTATE_STATUS_QUIET_HOURS] = "Quiet hours: I won't speak on my own.",
    [DICTATE_STATUS_TIMER] = "Timer: %s left.",
    [DICTATE_STATUS_QUIET_CALLS] = "Calls are still announced.",
  },
  [DE] = {
    [DICTATE_STATUS_READY] = "Bereit.",
    [DICTATE_STATUS_TIME_BATTERY] = "Es ist %s Uhr. Akku %d Prozent.",
    [DICTATE_STATUS_TIME_BATTERY_CHARGING] = "Es ist %s Uhr. Akku %d Prozent, wird geladen.",
    [DICTATE_STATUS_TIME_ONLY] = "Es ist %s Uhr.",
    [DICTATE_STATUS_MESSAGES] = "Neue Nachrichten: %d.",
    [DICTATE_STATUS_MISSED] = "Verpasste Anrufe: %d.",
    [DICTATE_STATUS_TALK_HINT] = "Drück zweimal die Ein-/Aus-Taste, um mit mir zu sprechen.",
    [DICTATE_STATUS_CARD] = "Wartet auf dich: %s. Die Lauter-Taste führt es aus, die Leiser-Taste bricht es ab.",
    [DICTATE_STATUS_LISTENING] = "Ich höre zu.",
    [DICTATE_STATUS_WORKING] = "Ich arbeite daran.",
    [DICTATE_STATUS_SPEAKING] = "Drück einmal die Ein-/Aus-Taste, um mich zu stoppen.",
    [DICTATE_STATUS_IN_CALL] = "Du telefonierst gerade. Drück einmal die Ein-/Aus-Taste, um aufzulegen.",
    [DICTATE_STATUS_HOME] = "Startbildschirm.",
    [DICTATE_STATUS_OFFLINE] = "Ich bin offline. Uhrzeit, Wecker, Anrufe und Nachrichten funktionieren weiter.",
    [DICTATE_STATUS_QUIET_HOURS] = "Ruhezeit: Von mir aus sage ich nichts.",
    [DICTATE_STATUS_TIMER] = "Timer: noch %s.",
    [DICTATE_STATUS_QUIET_CALLS] = "Anrufe sage ich weiterhin an.",
  },
  [ES] = {
    [DICTATE_STATUS_READY] = "Listo.",
    [DICTATE_STATUS_TIME_BATTERY] = "Son las %s. Batería al %d por ciento.",
    [DICTATE_STATUS_TIME_BATTERY_CHARGING] = "Son las %s. Batería al %d por ciento, cargando.",
    [DICTATE_STATUS_TIME_ONLY] = "Son las %s.",
    [DICTATE_STATUS_MESSAGES] = "Mensajes nuevos: %d.",
    [DICTATE_STATUS_MISSED] = "Llamadas perdidas: %d.",
    [DICTATE_STATUS_TALK_HINT] = "Pulsa dos veces el botón de encendido para hablar.",
    [DICTATE_STATUS_CARD] = "Te espera: %s. Subir volumen lo hace, bajar volumen lo cancela.",
    [DICTATE_STATUS_LISTENING] = "Te escucho.",
    [DICTATE_STATUS_WORKING] = "Estoy en ello.",
    [DICTATE_STATUS_SPEAKING] = "Pulsa una vez el botón de encendido para pararme.",
    [DICTATE_STATUS_IN_CALL] = "Estás en una llamada. Pulsa una vez el botón de encendido para colgar.",
    [DICTATE_STATUS_HOME] = "Inicio.",
    [DICTATE_STATUS_OFFLINE] = "Estoy sin conexión. La hora, las alarmas, las llamadas y los mensajes siguen "
                               "funcionando.",
    [DICTATE_STATUS_QUIET_HOURS] = "Horas de silencio: no hablaré por mi cuenta.",
    [DICTATE_STATUS_TIMER] = "Temporizador: %s para terminar.",
    [DICTATE_STATUS_QUIET_CALLS] = "Las llamadas se siguen anunciando.",
  },
  [FR] = {
    [DICTATE_STATUS_READY] = "Prêt.",
    [DICTATE_STATUS_TIME_BATTERY] = "Il est %s. Batterie à %d pour cent.",
    [DICTATE_STATUS_TIME_BATTERY_CHARGING] = "Il est %s. Batterie à %d pour cent, en charge.",
    [DICTATE_STATUS_TIME_ONLY] = "Il est %s.",
    [DICTATE_STATUS_MESSAGES] = "Nouveaux messages : %d.",
    [DICTATE_STATUS_MISSED] = "Appels manqués : %d.",
    [DICTATE_STATUS_TALK_HINT] = "Appuyez deux fois sur le bouton marche/arrêt pour parler.",
    [DICTATE_STATUS_CARD] = "En attente : %s. Volume plus le fait, volume moins l'annule.",
    [DICTATE_STATUS_LISTENING] = "Je vous écoute.",
    [DICTATE_STATUS_WORKING] = "Je m'en occupe.",
    [DICTATE_STATUS_SPEAKING] = "Appuyez une fois sur le bouton marche/arrêt pour m'arrêter.",
    [DICTATE_STATUS_IN_CALL] = "Vous êtes en communication. Appuyez une fois sur le bouton marche/arrêt pour "
                               "raccrocher.",
    [DICTATE_STATUS_HOME] = "Accueil.",
    [DICTATE_STATUS_OFFLINE] = "Je suis hors ligne. L'heure, les réveils, les appels et les messages marchent "
                               "toujours.",
    [DICTATE_STATUS_QUIET_HOURS] = "Heures calmes : je ne prends pas la parole de moi-même.",
    [DICTATE_STATUS_TIMER] = "Minuteur : il reste %s.",
    [DICTATE_STATUS_QUIET_CALLS] = "Les appels sont toujours annoncés.",
  },
  [IT] = {
    [DICTATE_STATUS_READY] = "Pronto.",
    [DICTATE_STATUS_TIME_BATTERY] = "Sono le %s. Batteria al %d per cento.",
    [DICTATE_STATUS_TIME_BATTERY_CHARGING] = "Sono le %s. Batteria al %d per cento, in carica.",
    [DICTATE_STATUS_TIME_ONLY] = "Sono le %s.",
    [DICTATE_STATUS_MESSAGES] = "Nuovi messaggi: %d.",
    [DICTATE_STATUS_MISSED] = "Chiamate perse: %d.",
    [DICTATE_STATUS_TALK_HINT] = "Premi due volte il tasto di accensione per parlare.",
    [DICTATE_STATUS_CARD] = "Ti aspetta: %s. Volume su lo fa, volume giù lo annulla.",
    [DICTATE_STATUS_LISTENING] = "Ti ascolto.",
    [DICTATE_STATUS_WORKING] = "Ci sto lavorando.",
    [DICTATE_STATUS_SPEAKING] = "Premi una volta il tasto di accensione per fermarmi.",
    [DICTATE_STATUS_IN_CALL] = "Sei in chiamata. Premi una volta il tasto di accensione per riagganciare.",
    [DICTATE_STATUS_HOME] = "Home.",
    [DICTATE_STATUS_OFFLINE] = "Sono offline. L'ora, le sveglie, le chiamate e i messaggi funzionano ancora.",
    [DICTATE_STATUS_QUIET_HOURS] = "Ore di silenzio: non parlo di mia iniziativa.",
    [DICTATE_STATUS_TIMER] = "Timer: %s alla fine.",
    [DICTATE_STATUS_QUIET_CALLS] = "Le chiamate vengono comunque annunciate.",
  },
  [RU] = {
    [DICTATE_STATUS_READY] = "Готов.",
    [DICTATE_STATUS_TIME_BATTERY] = "Сейчас %s. Заряд батареи %d%%.",
    [DICTATE_STATUS_TIME_BATTERY_CHARGING] = "Сейчас %s. Заряд батареи %d%%, идёт зарядка.",
    [DICTATE_STATUS_TIME_ONLY] = "Сейчас %s.",
    [DICTATE_STATUS_MESSAGES] = "Новых сообщений: %d.",
    [DICTATE_STATUS_MISSED] = "Пропущенных звонков: %d.",
    [DICTATE_STATUS_TALK_HINT] = "Чтобы поговорить со мной, нажмите кнопку питания два раза.",
    [DICTATE_STATUS_CARD] = "Ждёт вашего ответа: %s. Громкость вверх — сделать, вниз — отменить.",
    [DICTATE_STATUS_LISTENING] = "Слушаю.",
    [DICTATE_STATUS_WORKING] = "Минуту, работаю.",
    [DICTATE_STATUS_SPEAKING] = "Чтобы остановить меня, нажмите кнопку питания один раз.",
    [DICTATE_STATUS_IN_CALL] = "Идёт звонок. Чтобы положить трубку, нажмите кнопку питания один раз.",
    [DICTATE_STATUS_HOME] = "Главный экран.",
    [DICTATE_STATUS_OFFLINE] = "Я не в сети. Время, будильники, звонки и сообщения по-прежнему работают.",
    [DICTATE_STATUS_QUIET_HOURS] = "Тихие часы: сам я ничего не говорю.",
    [DICTATE_STATUS_TIMER] = "Таймер: %s до конца.",
    [DICTATE_STATUS_QUIET_CALLS] = "О звонках я по-прежнему сообщаю.",
  },
  [UK] = {
    [DICTATE_STATUS_READY] = "Готовий.",
    [DICTATE_STATUS_TIME_BATTERY] = "Зараз %s. Заряд батареї у відсотках: %d.",
    [DICTATE_STATUS_TIME_BATTERY_CHARGING] = "Зараз %s. Заряд батареї у відсотках: %d, заряджається.",
    [DICTATE_STATUS_TIME_ONLY] = "Зараз %s.",
    [DICTATE_STATUS_MESSAGES] = "Нових повідомлень: %d.",
    [DICTATE_STATUS_MISSED] = "Пропущених дзвінків: %d.",
    [DICTATE_STATUS_TALK_HINT] = "Щоб поговорити зі мною, натисніть кнопку живлення двічі.",
    [DICTATE_STATUS_CARD] = "Чекає на вашу відповідь: %s. Гучність вгору — зробити, вниз — скасувати.",
    [DICTATE_STATUS_LISTENING] = "Слухаю.",
    [DICTATE_STATUS_WORKING] = "Хвилинку, працюю.",
    [DICTATE_STATUS_SPEAKING] = "Щоб зупинити мене, натисніть кнопку живлення один раз.",
    [DICTATE_STATUS_IN_CALL] = "Триває дзвінок. Щоб покласти слухавку, натисніть кнопку живлення один раз.",
    [DICTATE_STATUS_HOME] = "Головний екран.",
    [DICTATE_STATUS_OFFLINE] = "Я не в мережі. Час, будильники, дзвінки й повідомлення працюють, як і раніше.",
    [DICTATE_STATUS_QUIET_HOURS] = "Тихі години: сам я нічого не кажу.",
    [DICTATE_STATUS_TIMER] = "Таймер: %s до кінця.",
    [DICTATE_STATUS_QUIET_CALLS] = "Про дзвінки я й далі повідомляю.",
  },
};

const char *
dictate_offline_status_line (const char *language, DictateStatusLine line)
{
  g_return_val_if_fail (line < DICTATE_STATUS_N_LINES, "");
  return STATUS_LINES[lang_of (language)][line];
}

/* 7.2 and a11y-r8: the lesson, written for each language, not translated word for word, in the order the header gives
 * (power once last, with the screen going dark). The word to skip it (INTRO) is in LESSON_SKIP, the word to have it
 * again (END, SKIPPED) in SPEECH's LESSON, the status words END names in SPEECH's STATUS, and the practice card's
 * read-back is PRACTICE_NAME and PRACTICE_TEXT as a message card says them */
static const char *const LESSON_LINES[N_LANG][DICTATE_LESSON_N_LINES] = {
  [EN] = {
    [DICTATE_LESSON_INTRO] = "I'll teach you five things. It takes two minutes. To skip it, press the power button "
                             "twice and say: skip.",
    [DICTATE_LESSON_VOLUME_UP] = "On the side of the phone there's one long key: the volume key. Press its top end "
                                 "now.",
    [DICTATE_LESSON_VOLUME_UP_AGAIN] = "Once more: on the side of the phone there's one long key, the volume key. "
                                       "Press its top end.",
    [DICTATE_LESSON_VOLUME_UP_DONE] = "That's yes. You'll use it to send, call, answer and hear things.",
    [DICTATE_LESSON_VOLUME_DOWN] = "Now press its bottom end. Not the small key under it.",
    [DICTATE_LESSON_VOLUME_DOWN_AGAIN] = "Once more: press the bottom end of the long volume key. Not the small key "
                                         "under it.",
    [DICTATE_LESSON_VOLUME_DOWN_DONE] = "That's no. It cancels, declines, and stops an alarm.",
    [DICTATE_LESSON_POWER_ONCE] = "Last one. I'll talk for a while: press the power button once to stop me. The "
                                  "screen goes dark too; that's fine.",
    [DICTATE_LESSON_POWER_ONCE_TEXT] = "Here is a quiet picture to listen to. It's early morning by the sea. The "
                                       "water is calm and grey-blue, and small waves roll slowly up the sand and "
                                       "slide back. A few gulls call far away. The air smells of salt, and the sun is "
                                       "just rising behind a thin line of cloud. A small fishing boat moves along the "
                                       "shore, and somewhere a dog runs along the beach.",
    [DICTATE_LESSON_POWER_ONCE_AGAIN] = "Once more. While I talk, press the power button once to stop me. It's fine "
                                        "if the screen goes dark.",
    [DICTATE_LESSON_POWER_ONCE_DONE] = "Good. That's stop. It also hangs up a call, and it turns the screen off.",
    [DICTATE_LESSON_POWER_TWICE] = "Now the power button. Press it twice, quickly, and ask me the time.",
    [DICTATE_LESSON_POWER_TWICE_AGAIN] = "Once more: press the power button twice, quickly. When you hear the "
                                         "sound, ask: what time is it?",
    [DICTATE_LESSON_POWER_TWICE_DONE] = "That's how you talk to me, from anywhere, even when the phone is locked.",
    [DICTATE_LESSON_PRACTICE] = "Let's practise. Here's a message that won't really be sent.",
    [DICTATE_LESSON_PRACTICE_NAME] = "Practice",
    [DICTATE_LESSON_PRACTICE_TEXT] = "hello",
    [DICTATE_LESSON_PRACTICE_CARD] = "To Practice: hello. Send?",
    [DICTATE_LESSON_PRACTICE_CANCEL] = "Press the bottom end of the volume key to cancel it.",
    [DICTATE_LESSON_PRACTICE_CANCEL_AGAIN] = "Once more: press the bottom end of the volume key to cancel the "
                                             "message.",
    [DICTATE_LESSON_PRACTICE_CANCEL_DONE] = "Cancelled. Nothing was sent.",
    [DICTATE_LESSON_PRACTICE_SEND] = "Again, and this time press the top end of the volume key.",
    [DICTATE_LESSON_PRACTICE_SEND_AGAIN] = "Once more: press the top end of the volume key to send it. It goes "
                                           "nowhere.",
    [DICTATE_LESSON_PRACTICE_SEND_DONE] = "That's how sending works. This one went nowhere.",
    [DICTATE_LESSON_HOLD] = "Now hold a finger anywhere on the screen for a second.",
    [DICTATE_LESSON_HOLD_AGAIN] = "Once more: put a finger anywhere on the screen, and keep it there for a second.",
    [DICTATE_LESSON_HOLD_DONE] = "That's how you ask what's happening.",
    [DICTATE_LESSON_COLOURS] = "Can you see colours on the screen? Press the top end of the volume key for yes, the "
                               "bottom end for no.",
    [DICTATE_LESSON_COLOURS_AGAIN] = "Once more: can you see colours on the screen? Top end for yes, bottom end for "
                                     "no.",
    [DICTATE_LESSON_COLOURS_YES] = "Good. I'll name each colour the first time it shows.",
    [DICTATE_LESSON_COLOURS_NO] = "All right. I won't talk about colours.",
    [DICTATE_LESSON_END] = "That's all. Power twice to talk, once to stop. The volume key's top end for yes, its "
                           "bottom end for no. Hold the screen, or press power twice and ask what's happening. Say "
                           "lesson to do this again.",
    [DICTATE_LESSON_SKIPPED] = "Lesson skipped. Say lesson to start it again.",
    [DICTATE_LESSON_RESUME] = "Let's go on.",
  },
  [DE] = {
    [DICTATE_LESSON_INTRO] = "Ich zeige dir fünf Dinge, das dauert zwei Minuten. Zum Überspringen drück zweimal die "
                             "Ein-/Aus-Taste und sag: überspringen.",
    [DICTATE_LESSON_VOLUME_UP] = "An der Seite des Telefons ist eine lange Taste: die Lautstärketaste. Drück jetzt "
                                 "auf ihr oberes Ende.",
    [DICTATE_LESSON_VOLUME_UP_AGAIN] = "Noch einmal: An der Seite des Telefons ist eine lange Taste, die "
                                       "Lautstärketaste. Drück auf ihr oberes Ende.",
    [DICTATE_LESSON_VOLUME_UP_DONE] = "Das heißt Ja. Damit sendest du, rufst an, nimmst Anrufe an und hörst dir "
                                      "Nachrichten an.",
    [DICTATE_LESSON_VOLUME_DOWN] = "Jetzt drück auf ihr unteres Ende. Nicht auf die kleine Taste darunter.",
    [DICTATE_LESSON_VOLUME_DOWN_AGAIN] = "Noch einmal: Drück auf das untere Ende der langen Lautstärketaste. Nicht "
                                         "auf die kleine Taste darunter.",
    [DICTATE_LESSON_VOLUME_DOWN_DONE] = "Das heißt Nein. Damit brichst du ab, lehnst Anrufe ab und stellst einen "
                                        "Wecker aus.",
    [DICTATE_LESSON_POWER_ONCE] = "Zum Schluss rede ich eine Weile. Drück einmal die Ein-/Aus-Taste, um mich zu "
                                  "stoppen. Der Bildschirm wird dabei dunkel, das ist in Ordnung.",
    [DICTATE_LESSON_POWER_ONCE_TEXT] = "Hier ist ein ruhiges Bild zum Zuhören. Es ist früh am Morgen am Meer. Das "
                                       "Wasser ist still und graublau, und kleine Wellen rollen langsam den Sand "
                                       "hinauf und gleiten zurück. In der Ferne rufen ein paar Möwen. Die Luft riecht "
                                       "nach Salz, und hinter einem schmalen Wolkenstreifen geht gerade die Sonne "
                                       "auf. Ein kleines Fischerboot fährt an der Küste entlang, und irgendwo läuft "
                                       "ein Hund über den Strand.",
    [DICTATE_LESSON_POWER_ONCE_AGAIN] = "Noch einmal. Während ich rede, drück einmal die Ein-/Aus-Taste, um mich zu "
                                        "stoppen. Wenn der Bildschirm dunkel wird, ist das in Ordnung.",
    [DICTATE_LESSON_POWER_ONCE_DONE] = "Gut. Das heißt Stopp. Damit legst du auch bei einem Anruf auf, und der "
                                       "Bildschirm geht aus.",
    [DICTATE_LESSON_POWER_TWICE] = "Jetzt die Ein-/Aus-Taste. Drück sie zweimal schnell und frag mich nach der "
                                   "Uhrzeit.",
    [DICTATE_LESSON_POWER_TWICE_AGAIN] = "Noch einmal: Drück zweimal schnell die Ein-/Aus-Taste. Wenn du den Ton "
                                         "hörst, frag: Wie spät ist es?",
    [DICTATE_LESSON_POWER_TWICE_DONE] = "So sprichst du mit mir, von überall, auch wenn das Telefon gesperrt ist.",
    [DICTATE_LESSON_PRACTICE] = "Jetzt üben wir. Hier ist eine Nachricht, die nicht wirklich verschickt wird.",
    [DICTATE_LESSON_PRACTICE_NAME] = "Übung",
    [DICTATE_LESSON_PRACTICE_TEXT] = "hallo",
    [DICTATE_LESSON_PRACTICE_CARD] = "An Übung: hallo. Senden?",
    [DICTATE_LESSON_PRACTICE_CANCEL] = "Drück auf das untere Ende der Lautstärketaste, um sie abzubrechen.",
    [DICTATE_LESSON_PRACTICE_CANCEL_AGAIN] = "Noch einmal: Drück auf das untere Ende der Lautstärketaste, um die "
                                             "Nachricht abzubrechen.",
    [DICTATE_LESSON_PRACTICE_CANCEL_DONE] = "Abgebrochen. Es wurde nichts verschickt.",
    [DICTATE_LESSON_PRACTICE_SEND] = "Und jetzt noch mal, diesmal mit dem oberen Ende der Lautstärketaste.",
    [DICTATE_LESSON_PRACTICE_SEND_AGAIN] = "Noch einmal: Drück auf das obere Ende der Lautstärketaste, um sie zu "
                                           "senden. Sie geht nirgendwohin.",
    [DICTATE_LESSON_PRACTICE_SEND_DONE] = "So funktioniert das Senden. Diese Nachricht ging nirgendwohin.",
    [DICTATE_LESSON_HOLD] = "Jetzt leg einen Finger irgendwo auf den Bildschirm und halte ihn eine Sekunde dort.",
    [DICTATE_LESSON_HOLD_AGAIN] = "Noch einmal: Leg einen Finger irgendwo auf den Bildschirm und lass ihn eine "
                                  "Sekunde liegen.",
    [DICTATE_LESSON_HOLD_DONE] = "So fragst du, was gerade los ist.",
    [DICTATE_LESSON_COLOURS] = "Kannst du Farben auf dem Bildschirm sehen? Drück auf das obere Ende der "
                               "Lautstärketaste für ja, auf das untere für nein.",
    [DICTATE_LESSON_COLOURS_AGAIN] = "Noch einmal: Siehst du Farben auf dem Bildschirm? Oberes Ende für ja, unteres "
                                     "Ende für nein.",
    [DICTATE_LESSON_COLOURS_YES] = "Gut. Dann nenne ich jede Farbe, wenn sie zum ersten Mal erscheint.",
    [DICTATE_LESSON_COLOURS_NO] = "In Ordnung. Dann spreche ich nicht über Farben.",
    [DICTATE_LESSON_END] = "Das war's. Zweimal die Ein-/Aus-Taste zum Sprechen, einmal zum Stoppen. Das obere Ende "
                           "der Lautstärketaste für ja, das untere für nein. Halte einen Finger auf den Bildschirm, "
                           "oder drück zweimal die Ein-/Aus-Taste und frag: Was ist los? Sag Lektion, um das noch "
                           "einmal zu machen.",
    [DICTATE_LESSON_SKIPPED] = "Lektion übersprungen. Sag Lektion, um sie wieder zu starten.",
    [DICTATE_LESSON_RESUME] = "Machen wir weiter.",
  },
  [ES] = {
    [DICTATE_LESSON_INTRO] = "Te voy a enseñar cinco cosas. Son solo dos minutos. Para saltar la lección, pulsa dos "
                             "veces el botón de encendido y di: saltar.",
    [DICTATE_LESSON_VOLUME_UP] = "En el lateral del teléfono hay un botón largo: el del volumen. Pulsa ahora su "
                                 "extremo de arriba.",
    [DICTATE_LESSON_VOLUME_UP_AGAIN] = "Otra vez: en el lateral del teléfono hay un botón largo, el del volumen. "
                                       "Pulsa su extremo de arriba.",
    [DICTATE_LESSON_VOLUME_UP_DONE] = "Eso es sí. Lo usarás para enviar, llamar, contestar y escuchar mensajes.",
    [DICTATE_LESSON_VOLUME_DOWN] = "Ahora pulsa su extremo de abajo. No el botón pequeño que hay debajo.",
    [DICTATE_LESSON_VOLUME_DOWN_AGAIN] = "Otra vez: pulsa el extremo de abajo del botón largo del volumen. No el "
                                         "botón pequeño que hay debajo.",
    [DICTATE_LESSON_VOLUME_DOWN_DONE] = "Eso es no. Cancela, rechaza llamadas y apaga una alarma.",
    [DICTATE_LESSON_POWER_ONCE] = "La última. Voy a hablar un rato: pulsa una vez el botón de encendido para "
                                  "pararme. La pantalla también se apagará; no pasa nada.",
    [DICTATE_LESSON_POWER_ONCE_TEXT] = "Aquí tienes una imagen tranquila para escuchar. Es temprano por la mañana, "
                                       "junto al mar. El agua está en calma, de un azul grisáceo, y unas olas "
                                       "pequeñas suben despacio por la arena y vuelven a bajar. A lo lejos se oyen "
                                       "unas gaviotas. El aire huele a sal, y el sol empieza a salir detrás de una "
                                       "fina línea de nubes. Una pequeña barca de pesca avanza junto a la costa, y en "
                                       "algún lugar un perro corre por la playa.",
    [DICTATE_LESSON_POWER_ONCE_AGAIN] = "Otra vez. Mientras hablo, pulsa una vez el botón de encendido para pararme. "
                                        "No pasa nada si la pantalla se apaga.",
    [DICTATE_LESSON_POWER_ONCE_DONE] = "Bien. Eso es parar. También sirve para colgar una llamada, y apaga la "
                                       "pantalla.",
    [DICTATE_LESSON_POWER_TWICE] = "Ahora el botón de encendido. Púlsalo dos veces seguidas y pregúntame la hora.",
    [DICTATE_LESSON_POWER_TWICE_AGAIN] = "Otra vez: pulsa dos veces seguidas el botón de encendido. Cuando oigas el "
                                         "sonido, pregunta: ¿qué hora es?",
    [DICTATE_LESSON_POWER_TWICE_DONE] = "Así hablas conmigo, desde cualquier sitio, aunque el teléfono esté "
                                        "bloqueado.",
    [DICTATE_LESSON_PRACTICE] = "Vamos a practicar. Aquí tienes un mensaje que no se enviará de verdad.",
    [DICTATE_LESSON_PRACTICE_NAME] = "Práctica",
    [DICTATE_LESSON_PRACTICE_TEXT] = "hola",
    [DICTATE_LESSON_PRACTICE_CARD] = "Para Práctica: hola. ¿Enviar?",
    [DICTATE_LESSON_PRACTICE_CANCEL] = "Pulsa el extremo de abajo del botón de volumen para cancelarlo.",
    [DICTATE_LESSON_PRACTICE_CANCEL_AGAIN] = "Otra vez: pulsa el extremo de abajo del botón de volumen para cancelar "
                                             "el mensaje.",
    [DICTATE_LESSON_PRACTICE_CANCEL_DONE] = "Cancelado. No se ha enviado nada.",
    [DICTATE_LESSON_PRACTICE_SEND] = "Una vez más, y ahora pulsa el extremo de arriba del botón de volumen.",
    [DICTATE_LESSON_PRACTICE_SEND_AGAIN] = "Otra vez: pulsa el extremo de arriba del botón de volumen para enviarlo. "
                                           "No va a ninguna parte.",
    [DICTATE_LESSON_PRACTICE_SEND_DONE] = "Así se envía un mensaje. Este no ha ido a ninguna parte.",
    [DICTATE_LESSON_HOLD] = "Ahora mantén un dedo en cualquier parte de la pantalla durante un segundo.",
    [DICTATE_LESSON_HOLD_AGAIN] = "Otra vez: pon un dedo en cualquier parte de la pantalla y déjalo ahí un segundo.",
    [DICTATE_LESSON_HOLD_DONE] = "Así preguntas qué está pasando.",
    [DICTATE_LESSON_COLOURS] = "¿Ves los colores de la pantalla? Pulsa el extremo de arriba del botón de volumen para "
                               "sí, y el de abajo para no.",
    [DICTATE_LESSON_COLOURS_AGAIN] = "Otra vez: ¿ves colores en la pantalla? Arriba para sí, abajo para no.",
    [DICTATE_LESSON_COLOURS_YES] = "Bien. Diré el nombre de cada color la primera vez que aparezca.",
    [DICTATE_LESSON_COLOURS_NO] = "De acuerdo. No hablaré de colores.",
    [DICTATE_LESSON_END] = "Eso es todo. Dos veces el botón de encendido para hablar, una vez para pararme. El "
                           "extremo de arriba del volumen para sí, el de abajo para no. Mantén un dedo en la pantalla, "
                           "o pulsa dos veces el botón de encendido y pregunta: ¿qué pasa? Di lección para repetir "
                           "esto.",
    [DICTATE_LESSON_SKIPPED] = "Lección saltada. Di lección para empezarla otra vez.",
    [DICTATE_LESSON_RESUME] = "Sigamos.",
  },
  [FR] = {
    [DICTATE_LESSON_INTRO] = "Je vais vous montrer cinq choses. Cela prend deux minutes. Pour passer la leçon, "
                             "appuyez deux fois sur le bouton marche/arrêt et dites : passer.",
    [DICTATE_LESSON_VOLUME_UP] = "Sur le côté du téléphone, il y a une longue touche : la touche de volume. Appuyez "
                                 "maintenant sur le haut de cette touche.",
    [DICTATE_LESSON_VOLUME_UP_AGAIN] = "Encore une fois : sur le côté du téléphone, il y a une longue touche, la "
                                       "touche de volume. Appuyez sur le haut de cette touche.",
    [DICTATE_LESSON_VOLUME_UP_DONE] = "Ça veut dire oui. Ça sert à envoyer, appeler, répondre et écouter vos "
                                      "messages.",
    [DICTATE_LESSON_VOLUME_DOWN] = "Maintenant, appuyez sur le bas de la touche. Pas sur la petite touche en "
                                   "dessous.",
    [DICTATE_LESSON_VOLUME_DOWN_AGAIN] = "Encore une fois : appuyez sur le bas de la longue touche de volume. Pas sur "
                                         "la petite touche en dessous.",
    [DICTATE_LESSON_VOLUME_DOWN_DONE] = "Ça veut dire non. Ça annule, refuse un appel et arrête un réveil.",
    [DICTATE_LESSON_POWER_ONCE] = "Dernière chose. Je vais parler un moment : appuyez une fois sur le bouton "
                                  "marche/arrêt pour m'arrêter. L'écran s'éteindra aussi, c'est normal.",
    [DICTATE_LESSON_POWER_ONCE_TEXT] = "Voici une image tranquille à écouter. C'est tôt le matin, au bord de la mer. "
                                       "L'eau est calme, d'un bleu gris, et de petites vagues montent doucement sur "
                                       "le sable, puis redescendent. Au loin, quelques mouettes crient. L'air sent le "
                                       "sel, et le soleil se lève à peine derrière une fine bande de nuages. Un petit "
                                       "bateau de pêche longe la côte, et quelque part, un chien court sur la plage.",
    [DICTATE_LESSON_POWER_ONCE_AGAIN] = "Encore une fois. Pendant que je parle, appuyez une fois sur le bouton "
                                        "marche/arrêt pour m'arrêter. Si l'écran s'éteint, c'est normal.",
    [DICTATE_LESSON_POWER_ONCE_DONE] = "Bien. Ça veut dire stop. Il sert aussi à raccrocher pendant un appel, et il "
                                       "éteint l'écran.",
    [DICTATE_LESSON_POWER_TWICE] = "Maintenant, le bouton marche/arrêt. Appuyez deux fois rapidement dessus, et "
                                   "demandez-moi l'heure.",
    [DICTATE_LESSON_POWER_TWICE_AGAIN] = "Encore une fois : appuyez deux fois rapidement sur le bouton marche/arrêt. "
                                         "Quand vous entendez le son, demandez : quelle heure est-il ?",
    [DICTATE_LESSON_POWER_TWICE_DONE] = "C'est comme ça qu'on me parle, de n'importe où, même quand le téléphone est "
                                        "verrouillé.",
    [DICTATE_LESSON_PRACTICE] = "Entraînons-nous. Voici un message qui ne sera pas vraiment envoyé.",
    [DICTATE_LESSON_PRACTICE_NAME] = "Exercice",
    [DICTATE_LESSON_PRACTICE_TEXT] = "bonjour",
    [DICTATE_LESSON_PRACTICE_CARD] = "À Exercice : bonjour. Envoyer ?",
    [DICTATE_LESSON_PRACTICE_CANCEL] = "Appuyez sur le bas de la touche de volume pour l'annuler.",
    [DICTATE_LESSON_PRACTICE_CANCEL_AGAIN] = "Encore une fois : appuyez sur le bas de la touche de volume pour "
                                             "annuler le message.",
    [DICTATE_LESSON_PRACTICE_CANCEL_DONE] = "Annulé. Rien n'a été envoyé.",
    [DICTATE_LESSON_PRACTICE_SEND] = "On recommence, et cette fois, appuyez sur le haut de la touche de volume.",
    [DICTATE_LESSON_PRACTICE_SEND_AGAIN] = "Encore une fois : appuyez sur le haut de la touche de volume pour "
                                           "l'envoyer. Il ne part nulle part.",
    [DICTATE_LESSON_PRACTICE_SEND_DONE] = "C'est comme ça qu'on envoie. Celui-ci n'est parti nulle part.",
    [DICTATE_LESSON_HOLD] = "Maintenant, gardez un doigt n'importe où sur l'écran pendant une seconde.",
    [DICTATE_LESSON_HOLD_AGAIN] = "Encore une fois : posez un doigt n'importe où sur l'écran, et laissez-le une "
                                  "seconde.",
    [DICTATE_LESSON_HOLD_DONE] = "C'est comme ça qu'on demande ce qui se passe.",
    [DICTATE_LESSON_COLOURS] = "Voyez-vous les couleurs à l'écran ? Appuyez sur le haut de la touche de volume pour "
                               "oui, sur le bas pour non.",
    [DICTATE_LESSON_COLOURS_AGAIN] = "Encore une fois : voyez-vous des couleurs à l'écran ? Le haut pour oui, le bas "
                                     "pour non.",
    [DICTATE_LESSON_COLOURS_YES] = "Bien. Je nommerai chaque couleur la première fois qu'elle apparaît.",
    [DICTATE_LESSON_COLOURS_NO] = "D'accord. Je ne parlerai pas des couleurs.",
    [DICTATE_LESSON_END] = "C'est tout. Deux fois le bouton marche/arrêt pour parler, une fois pour m'arrêter. Le "
                           "haut de la touche de volume pour oui, le bas pour non. Gardez un doigt sur l'écran, ou "
                           "appuyez deux fois sur le bouton marche/arrêt et demandez : qu'est-ce qui se passe ? Dites "
                           "leçon pour recommencer.",
    [DICTATE_LESSON_SKIPPED] = "Leçon sautée. Dites leçon pour la recommencer.",
    [DICTATE_LESSON_RESUME] = "Reprenons.",
  },
  [IT] = {
    [DICTATE_LESSON_INTRO] = "Ti insegno cinque cose. Ci vogliono due minuti. Per saltare la lezione, premi due "
                             "volte il tasto di accensione e di': salta.",
    [DICTATE_LESSON_VOLUME_UP] = "Sul lato del telefono c'è un tasto lungo: il tasto del volume. Premi adesso la "
                                 "parte in alto.",
    [DICTATE_LESSON_VOLUME_UP_AGAIN] = "Di nuovo: sul lato del telefono c'è un tasto lungo, il tasto del volume. "
                                       "Premi la parte in alto.",
    [DICTATE_LESSON_VOLUME_UP_DONE] = "Questo vuol dire sì. Ti servirà per inviare, chiamare, rispondere e "
                                      "ascoltare i messaggi.",
    [DICTATE_LESSON_VOLUME_DOWN] = "Ora premi la parte in basso. Non il tasto piccolo lì sotto.",
    [DICTATE_LESSON_VOLUME_DOWN_AGAIN] = "Di nuovo: premi la parte in basso del tasto lungo del volume. Non il tasto "
                                         "piccolo lì sotto.",
    [DICTATE_LESSON_VOLUME_DOWN_DONE] = "Questo vuol dire no. Annulla, rifiuta una chiamata e ferma una sveglia.",
    [DICTATE_LESSON_POWER_ONCE] = "L'ultima. Ora parlo per un po': premi una volta il tasto di accensione per "
                                  "fermarmi. Si spegnerà anche lo schermo, va bene così.",
    [DICTATE_LESSON_POWER_ONCE_TEXT] = "Ecco un'immagine tranquilla da ascoltare. È mattina presto, al mare. L'acqua "
                                       "è calma, di un azzurro grigio, e piccole onde salgono piano sulla sabbia e "
                                       "poi tornano indietro. In lontananza si sentono alcuni gabbiani. L'aria sa di "
                                       "sale, e il sole sta sorgendo dietro una sottile striscia di nuvole. Una "
                                       "piccola barca da pesca scivola lungo la costa, e da qualche parte un cane "
                                       "corre sulla spiaggia.",
    [DICTATE_LESSON_POWER_ONCE_AGAIN] = "Di nuovo. Mentre parlo, premi una volta il tasto di accensione per "
                                        "fermarmi. Se lo schermo si spegne, va bene.",
    [DICTATE_LESSON_POWER_ONCE_DONE] = "Bene. Questo vuol dire stop. Serve anche a chiudere una chiamata, e spegne lo "
                                       "schermo.",
    [DICTATE_LESSON_POWER_TWICE] = "Ora il tasto di accensione. Premilo due volte, velocemente, e chiedimi l'ora.",
    [DICTATE_LESSON_POWER_TWICE_AGAIN] = "Di nuovo: premi due volte, velocemente, il tasto di accensione. Quando "
                                         "senti il suono, chiedi: che ore sono?",
    [DICTATE_LESSON_POWER_TWICE_DONE] = "Così parli con me, ovunque tu sia, anche con il telefono bloccato.",
    [DICTATE_LESSON_PRACTICE] = "Facciamo una prova. Ecco un messaggio che non verrà inviato davvero.",
    [DICTATE_LESSON_PRACTICE_NAME] = "Prova",
    [DICTATE_LESSON_PRACTICE_TEXT] = "ciao",
    [DICTATE_LESSON_PRACTICE_CARD] = "A Prova: ciao. Inviare?",
    [DICTATE_LESSON_PRACTICE_CANCEL] = "Premi la parte in basso del tasto del volume per annullarlo.",
    [DICTATE_LESSON_PRACTICE_CANCEL_AGAIN] = "Di nuovo: premi la parte in basso del tasto del volume per annullare il "
                                             "messaggio.",
    [DICTATE_LESSON_PRACTICE_CANCEL_DONE] = "Annullato. Non è stato inviato niente.",
    [DICTATE_LESSON_PRACTICE_SEND] = "Ancora una volta, e adesso premi la parte in alto del tasto del volume.",
    [DICTATE_LESSON_PRACTICE_SEND_AGAIN] = "Di nuovo: premi la parte in alto del tasto del volume per inviarlo. Non va "
                                           "da nessuna parte.",
    [DICTATE_LESSON_PRACTICE_SEND_DONE] = "Ecco come si invia. Questo non è andato da nessuna parte.",
    [DICTATE_LESSON_HOLD] = "Ora tieni un dito in un punto qualsiasi dello schermo per un secondo.",
    [DICTATE_LESSON_HOLD_AGAIN] = "Di nuovo: appoggia un dito in un punto qualsiasi dello schermo, e lascialo lì per "
                                  "un secondo.",
    [DICTATE_LESSON_HOLD_DONE] = "Così chiedi cosa sta succedendo.",
    [DICTATE_LESSON_COLOURS] = "Riesci a vedere i colori sullo schermo? Premi la parte in alto del tasto del volume "
                               "per sì, quella in basso per no.",
    [DICTATE_LESSON_COLOURS_AGAIN] = "Di nuovo: vedi i colori sullo schermo? In alto per sì, in basso per no.",
    [DICTATE_LESSON_COLOURS_YES] = "Bene. Dirò il nome di ogni colore la prima volta che compare.",
    [DICTATE_LESSON_COLOURS_NO] = "D'accordo. Non parlerò dei colori.",
    [DICTATE_LESSON_END] = "È tutto. Due volte il tasto di accensione per parlare, una volta per fermarmi. La parte "
                           "in alto del volume per sì, quella in basso per no. Tieni un dito sullo schermo, oppure "
                           "premi due volte il tasto di accensione e chiedi: cosa sta succedendo? Di' lezione per "
                           "rifarla.",
    [DICTATE_LESSON_SKIPPED] = "Lezione saltata. Di' lezione per cominciarla di nuovo.",
    [DICTATE_LESSON_RESUME] = "Andiamo avanti.",
  },
  [RU] = {
    [DICTATE_LESSON_INTRO] = "Я покажу вам пять простых вещей. Это займёт две минуты. Чтобы пропустить урок, дважды "
                             "нажмите кнопку питания и скажите «пропустить».",
    [DICTATE_LESSON_VOLUME_UP] = "Сбоку на телефоне есть одна длинная кнопка — это громкость. Нажмите сейчас на её "
                                 "верхний край.",
    [DICTATE_LESSON_VOLUME_UP_AGAIN] = "Ещё раз: сбоку на телефоне есть длинная кнопка громкости. Нажмите на её "
                                       "верхний край.",
    [DICTATE_LESSON_VOLUME_UP_DONE] = "Это «да». Так вы отправляете, звоните, отвечаете на звонки и слушаете "
                                      "сообщения.",
    [DICTATE_LESSON_VOLUME_DOWN] = "Теперь нажмите на её нижний край. Не на маленькую кнопку под ней.",
    [DICTATE_LESSON_VOLUME_DOWN_AGAIN] = "Ещё раз: нажмите на нижний край длинной кнопки громкости. Не на маленькую "
                                         "кнопку под ней.",
    [DICTATE_LESSON_VOLUME_DOWN_DONE] = "Это «нет». Так вы отменяете, отклоняете звонки и выключаете будильник.",
    [DICTATE_LESSON_POWER_ONCE] = "И последнее. Сейчас я немного поговорю: чтобы остановить меня, нажмите кнопку "
                                  "питания один раз. Экран при этом тоже погаснет, так и надо.",
    [DICTATE_LESSON_POWER_ONCE_TEXT] = "Вот спокойная картинка, просто послушайте. Раннее утро на море. Вода тихая, "
                                       "серо-голубая, и маленькие волны медленно набегают на песок и откатываются "
                                       "обратно. Вдалеке кричат чайки. Воздух пахнет солью, а из-за тонкой полоски "
                                       "облаков только-только встаёт солнце. Вдоль берега неспешно идёт рыбацкая "
                                       "лодка, а где-то по пляжу бежит собака.",
    [DICTATE_LESSON_POWER_ONCE_AGAIN] = "Ещё раз. Пока я говорю, нажмите кнопку питания один раз. Если экран "
                                        "погаснет, так и надо.",
    [DICTATE_LESSON_POWER_ONCE_DONE] = "Хорошо. Это «стоп». Во время звонка эта же кнопка кладёт трубку, а ещё она "
                                       "гасит экран.",
    [DICTATE_LESSON_POWER_TWICE] = "Теперь кнопка питания. Быстро нажмите её два раза и спросите меня, который час.",
    [DICTATE_LESSON_POWER_TWICE_AGAIN] = "Ещё раз: быстро нажмите кнопку питания два раза. Когда услышите звук, "
                                         "спросите: который час?",
    [DICTATE_LESSON_POWER_TWICE_DONE] = "Так вы говорите со мной откуда угодно, даже когда телефон заблокирован.",
    [DICTATE_LESSON_PRACTICE] = "Давайте потренируемся. Вот сообщение, которое на самом деле никуда не уйдёт.",
    [DICTATE_LESSON_PRACTICE_NAME] = "Тренировка",
    [DICTATE_LESSON_PRACTICE_TEXT] = "привет",
    [DICTATE_LESSON_PRACTICE_CARD] = "Кому: Тренировка. Текст: привет. Отправить?",
    [DICTATE_LESSON_PRACTICE_CANCEL] = "Нажмите на нижний край кнопки громкости, чтобы отменить его.",
    [DICTATE_LESSON_PRACTICE_CANCEL_AGAIN] = "Ещё раз: нажмите на нижний край кнопки громкости, чтобы отменить "
                                             "сообщение.",
    [DICTATE_LESSON_PRACTICE_CANCEL_DONE] = "Отменено. Ничего не отправлено.",
    [DICTATE_LESSON_PRACTICE_SEND] = "А теперь снова, но нажмите на верхний край кнопки громкости.",
    [DICTATE_LESSON_PRACTICE_SEND_AGAIN] = "Ещё раз: нажмите на верхний край кнопки громкости, чтобы отправить его. "
                                           "Оно никуда не уйдёт.",
    [DICTATE_LESSON_PRACTICE_SEND_DONE] = "Вот так отправляют сообщения. Это никуда не ушло.",
    [DICTATE_LESSON_HOLD] = "Теперь подержите палец на экране, в любом месте, одну секунду.",
    [DICTATE_LESSON_HOLD_AGAIN] = "Ещё раз: положите палец на экран, в любое место, и не отпускайте секунду.",
    [DICTATE_LESSON_HOLD_DONE] = "Так вы спрашиваете, что происходит.",
    [DICTATE_LESSON_COLOURS] = "Вы видите цвета на экране? Нажмите на верхний край кнопки громкости, если да, или на "
                               "нижний, если нет.",
    [DICTATE_LESSON_COLOURS_AGAIN] = "Ещё раз: вы видите цвета на экране? Верхний край — да, нижний — нет.",
    [DICTATE_LESSON_COLOURS_YES] = "Хорошо. Я назову каждый цвет, когда он появится впервые.",
    [DICTATE_LESSON_COLOURS_NO] = "Понятно. Я не буду называть цвета.",
    [DICTATE_LESSON_END] = "Вот и всё. Кнопка питания два раза — поговорить, один раз — остановить меня. Верхний край "
                           "громкости — «да», нижний — «нет». Подержите палец на экране или дважды нажмите кнопку "
                           "питания и спросите: что происходит? Скажите «урок», чтобы пройти его ещё раз.",
    [DICTATE_LESSON_SKIPPED] = "Урок пропущен. Скажите «урок», чтобы начать его снова.",
    [DICTATE_LESSON_RESUME] = "Продолжим.",
  },
  [UK] = {
    [DICTATE_LESSON_INTRO] = "Я покажу вам п'ять простих речей. Це займе дві хвилини. Щоб пропустити урок, двічі "
                             "натисніть кнопку живлення і скажіть «пропустити».",
    [DICTATE_LESSON_VOLUME_UP] = "Збоку на телефоні є одна довга кнопка — це гучність. Натисніть зараз на її верхній "
                                 "край.",
    [DICTATE_LESSON_VOLUME_UP_AGAIN] = "Ще раз: збоку на телефоні є довга кнопка гучності. Натисніть на її верхній "
                                       "край.",
    [DICTATE_LESSON_VOLUME_UP_DONE] = "Це «так». Ним ви надсилаєте, телефонуєте, відповідаєте на дзвінки й слухаєте "
                                      "повідомлення.",
    [DICTATE_LESSON_VOLUME_DOWN] = "Тепер натисніть на її нижній край. Не на маленьку кнопку під нею.",
    [DICTATE_LESSON_VOLUME_DOWN_AGAIN] = "Ще раз: натисніть на нижній край довгої кнопки гучності. Не на маленьку "
                                         "кнопку під нею.",
    [DICTATE_LESSON_VOLUME_DOWN_DONE] = "Це «ні». Ним ви скасовуєте, відхиляєте дзвінки й вимикаєте будильник.",
    [DICTATE_LESSON_POWER_ONCE] = "І останнє. Зараз я трохи поговорю: щоб зупинити мене, натисніть кнопку живлення "
                                  "один раз. Екран при цьому теж згасне, так і має бути.",
    [DICTATE_LESSON_POWER_ONCE_TEXT] = "Ось спокійна картинка, просто послухайте. Ранній ранок біля моря. Вода тиха, "
                                       "сіро-блакитна, і маленькі хвилі повільно набігають на пісок і відкочуються "
                                       "назад. Удалині кричать чайки. Повітря пахне сіллю, а з-за тонкої смужки хмар "
                                       "саме сходить сонце. Уздовж берега неспішно пливе рибальський човен, а десь "
                                       "пляжем біжить собака.",
    [DICTATE_LESSON_POWER_ONCE_AGAIN] = "Ще раз. Поки я говорю, натисніть кнопку живлення один раз. Якщо екран "
                                        "згасне, так і має бути.",
    [DICTATE_LESSON_POWER_ONCE_DONE] = "Добре. Це «стоп». Під час дзвінка ця сама кнопка кладе слухавку, а ще вона "
                                       "вимикає екран.",
    [DICTATE_LESSON_POWER_TWICE] = "Тепер кнопка живлення. Швидко натисніть її двічі й спитайте мене, котра година.",
    [DICTATE_LESSON_POWER_TWICE_AGAIN] = "Ще раз: швидко натисніть кнопку живлення двічі. Коли почуєте звук, "
                                         "спитайте: котра година?",
    [DICTATE_LESSON_POWER_TWICE_DONE] = "Так ви говорите зі мною звідусіль, навіть коли телефон заблоковано.",
    [DICTATE_LESSON_PRACTICE] = "Давайте потренуємося. Ось повідомлення, яке насправді нікуди не піде.",
    [DICTATE_LESSON_PRACTICE_NAME] = "Тренування",
    [DICTATE_LESSON_PRACTICE_TEXT] = "привіт",
    [DICTATE_LESSON_PRACTICE_CARD] = "Кому: Тренування. Текст: привіт. Надіслати?",
    [DICTATE_LESSON_PRACTICE_CANCEL] = "Натисніть на нижній край кнопки гучності, щоб його скасувати.",
    [DICTATE_LESSON_PRACTICE_CANCEL_AGAIN] = "Ще раз: натисніть на нижній край кнопки гучності, щоб скасувати "
                                             "повідомлення.",
    [DICTATE_LESSON_PRACTICE_CANCEL_DONE] = "Скасовано. Нічого не надіслано.",
    [DICTATE_LESSON_PRACTICE_SEND] = "А тепер знову, але натисніть на верхній край кнопки гучності.",
    [DICTATE_LESSON_PRACTICE_SEND_AGAIN] = "Ще раз: натисніть на верхній край кнопки гучності, щоб його надіслати. "
                                           "Воно нікуди не піде.",
    [DICTATE_LESSON_PRACTICE_SEND_DONE] = "Ось так надсилають повідомлення. Це нікуди не пішло.",
    [DICTATE_LESSON_HOLD] = "Тепер потримайте палець на екрані, у будь-якому місці, одну секунду.",
    [DICTATE_LESSON_HOLD_AGAIN] = "Ще раз: покладіть палець на екран, у будь-яке місце, і не відпускайте секунду.",
    [DICTATE_LESSON_HOLD_DONE] = "Так ви питаєте, що відбувається.",
    [DICTATE_LESSON_COLOURS] = "Ви бачите кольори на екрані? Натисніть на верхній край кнопки гучності, якщо так, або "
                               "на нижній, якщо ні.",
    [DICTATE_LESSON_COLOURS_AGAIN] = "Ще раз: ви бачите кольори на екрані? Верхній край — так, нижній — ні.",
    [DICTATE_LESSON_COLOURS_YES] = "Добре. Я назву кожен колір, коли він уперше з'явиться.",
    [DICTATE_LESSON_COLOURS_NO] = "Зрозуміло. Я не називатиму кольорів.",
    [DICTATE_LESSON_END] = "От і все. Кнопка живлення двічі — поговорити, один раз — зупинити мене. Верхній край "
                           "гучності — «так», нижній — «ні». Потримайте палець на екрані або двічі натисніть кнопку "
                           "живлення і спитайте: що відбувається? Скажіть «урок», щоб пройти його ще раз.",
    [DICTATE_LESSON_SKIPPED] = "Урок пропущено. Скажіть «урок», щоб почати його знову.",
    [DICTATE_LESSON_RESUME] = "Продовжимо.",
  },
};

const char *
dictate_offline_lesson_line (const char *language, DictateLessonLine line)
{
  g_return_val_if_fail (line < DICTATE_LESSON_N_LINES, "");
  return LESSON_LINES[lang_of (language)][line];
}
