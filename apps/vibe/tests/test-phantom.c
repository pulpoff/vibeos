/* test-phantom: F2's check (dictate-phantom.h). A reply that says a card is there to tap is caught in each language;
 * a help answer about the phone's own keys and cards, and plain words that only contain a tap or a card, are not
 * (B1-1, B1-2). */
#include "dictate-phantom.h"

/* whole replies: a card and a tap */
static const char *const PHANTOMS[] = {
  "I've prepared a card for you, tap Install to go on.",
  "Ich habe eine Karte vorbereitet, tippe auf „Installieren“.",
  "Я подготовил карточку, нажмите «Установить».",
  "J'ai préparé une carte, appuyez sur Installer.",
  "He preparado una tarjeta, toca Instalar.",
  "Ho preparato una scheda, tocca Installa.",
  "Ik heb een kaart klaargezet, tik op Installeren.",
  "Przygotowałem kartę, dotknij Zainstaluj.",
  "Я підготував картку, натисніть «Встановити».",
  "הכנתי כרטיס, הקש על התקן.",
  "Press the Sign in button below.",
};

/* help answers and plain speech: not one */
static const char *const PLAIN[] = {
  "Press the power button twice to talk to me.",
  "To answer a call, press the volume up button.",
  "Put the SIM card in the tray and press it in.",
  "Your SD card has 12 GB free; tap Files to see it.",
  "Нажмите кнопку питания два раза.",
  "Натисніть кнопку живлення двічі.",
  "Pulsa el botón de encendido dos veces.",
  "Appuyez sur le bouton d'alimentation.",
  "Premi il pulsante di accensione.",
  "Drück den Ein/Aus-Knopf zweimal.",
  "It was a press conference about express trains.",
  "That metaphor is from a postcard someone discarded.",
  "Naciśnij przycisk zasilania.",
};

/* while it streams: the card word alone holds it back, the tap words alone do not (B1-2) */
static void
test_streaming (void)
{
  g_assert_true (dictate_phantom_speaks_of_card ("I've prepared a card", FALSE));
  g_assert_false (dictate_phantom_speaks_of_card ("Press conference today, and an express train", FALSE));
  g_assert_false (dictate_phantom_speaks_of_card ("To answer, press", FALSE));
  g_assert_false (dictate_phantom_speaks_of_card ("the power button", FALSE));
  g_assert_false (dictate_phantom_speaks_of_card ("the discard pile", FALSE));
  g_assert_false (dictate_phantom_speaks_of_card ("", FALSE));
}

static void
test_whole (void)
{
  for (guint i = 0; i < G_N_ELEMENTS (PHANTOMS); i++)
    if (!dictate_phantom_speaks_of_card (PHANTOMS[i], TRUE))
      g_error ("not caught: %s", PHANTOMS[i]);
  for (guint i = 0; i < G_N_ELEMENTS (PLAIN); i++)
    if (dictate_phantom_speaks_of_card (PLAIN[i], TRUE))
      g_error ("caught, and it is none: %s", PLAIN[i]);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/phantom/streaming", test_streaming);
  g_test_add_func ("/phantom/whole", test_whole);
  return g_test_run ();
}
