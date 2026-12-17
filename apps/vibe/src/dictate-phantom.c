/* dictate-phantom: see dictate-phantom.h. */
#include "dictate-phantom.h"

#include <string.h>

/* F2 (U2): a reply that tells the user to tap a card when no card is there. Seen in the owner's conversation: the
 * model, its context full of its own "I've prepared a card, tap Install", writes one more with no tool called. Words
 * in the languages Vibe answers in, case-folded, each a whole word; one ending in '*' also starts a longer one
 * (Russian's endings), one starting with '~' may also be inside one (Hebrew's prefixed "the", "in"): to tap; and a
 * card, or a button */
static const char *const TAP_WORDS[] = {
  "tap", "taps", "tapping", "press", "pressing", "click", "tippe", "tippen", "drück*", "drueck*", "toca", "toque",
  "pulsa", "pulse", "presiona", "appuie*", "appuyez", "touche*", "tocca", "premi", "tik", "druk", "нажм*", "коснит*",
  "натисн*", "торкн*", "dotknij", "naciśnij", "kliknij", "~הקש", "~לחץ", NULL,
};
static const char *const CARD_WORDS[] = {
  "card", "cards", "button", "buttons", "karte", "karten", "knopf", "schaltfläche", "tarjeta", "tarjetas", "botón",
  "boton", "carte", "cartes", "bouton", "boutons", "scheda", "schede", "pulsante", "pulsanti", "kaart", "kaartje",
  "knop", "knoppen", "карточк*", "кнопк*", "картк*", "karta", "kartę", "karcie", "kartą", "przycisk*", "~כרטיס",
  "~כפתור", NULL,
};
/* B1-1: the phone's own keys and cards, which a help answer names ("press the power button", "put the SIM card in",
 * "нажмите кнопку питания"): a card word with one of these two words before or after it is no card of Vibe's */
static const char *const THING_WORDS[] = {
  "power", "volume", "side", "home", "sim", "sd", "microsd", "memory", "credit", "debit", "bank", "gift", "id",
  "business", "ein", "aus", "lautstärke", "speicher", "kredit", "seite", "encendido", "volumen", "memoria",
  "crédito", "débito", "bancaria", "regalo", "lateral", "inicio", "alimentation", "mémoire", "bancaire", "cadeau",
  "latéral", "accueil", "accensione", "credito", "laterale", "geheugen", "krediet", "питани*", "громкост*", "боков*",
  "памят*", "кредит*", "банков*", "подарочн*", "включени*", "живленн*", "гучност*", "бічн*", "пам", "памʼят*",
  "банків*",
  "подарунк*", "увімкненн*", "zasilani*", "głośnoś*", "boczn*", "pamięci", "kredyt*", "bankow*", "podarunkow*",
  "włączani*", "~הפעלה", "~עוצמ", "~צד", "~זיכרון", "~אשראי", "~בנק", "~מתנה", NULL,
};

/* `word` (case-folded) is one of `words`, as their marks say */
static gboolean
is_word (const char *word, const char *const *words)
{
  for (guint i = 0; words[i]; i++)
    {
      const char *w = words[i];
      gsize n = strlen (w);

      if (w[0] == '~')
        {
          if (strstr (word, w + 1))
            return TRUE;
        }
      else if (w[n - 1] == '*')
        {
          if (!strncmp (word, w, n - 1))
            return TRUE;
        }
      else if (g_str_equal (word, w))
        return TRUE;
    }
  return FALSE;
}

/* the text's words, case-folded: letters and digits (an apostrophe or a hyphen ends one: "d'alimentation") */
static GPtrArray *
words_of (const char *text)
{
  g_autofree char *folded = g_utf8_casefold (text, -1);
  GPtrArray *words = g_ptr_array_new_with_free_func (g_free);
  const char *start = NULL;

  for (const char *c = folded;; c = g_utf8_next_char (c))
    {
      gboolean letter = *c && g_unichar_isalnum (g_utf8_get_char (c));

      if (letter && !start)
        start = c;
      else if (!letter && start)
        {
          g_ptr_array_add (words, g_strndup (start, c - start));
          start = NULL;
        }
      if (!*c)
        break;
    }
  return words;
}

/* a card word at `i` that is no thing of the phone's (B1-1) */
static gboolean
card_at (GPtrArray *words, guint i)
{
  if (!is_word (words->pdata[i], CARD_WORDS))
    return FALSE;
  for (guint j = i >= 2 ? i - 2 : 0; j <= i + 2 && j < words->len; j++)
    if (j != i && is_word (words->pdata[j], THING_WORDS))
      return FALSE;
  return TRUE;
}


gboolean
dictate_phantom_speaks_of_card (const char *text, gboolean all)
{
  g_autoptr (GPtrArray) words = words_of (text);
  gboolean card = FALSE, tap = FALSE;

  for (guint i = 0; i < words->len && !card; i++)
    card = card_at (words, i);
  if (!all || !card)
    return card;
  for (guint i = 0; i < words->len && !tap; i++)
    tap = is_word (words->pdata[i], TAP_WORDS);
  return tap;
}
