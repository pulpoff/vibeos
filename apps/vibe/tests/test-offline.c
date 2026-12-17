/* test-offline: Agent's offline grammar (dictate-offline.c) in its six languages: each command to its tool and
 * arguments, numbers in words, and the replies written from made-up tool results. */
#include "dictate-offline.h"

#include <string.h>

typedef struct {
  const char *lang, *said, *tool, *args;      /* args: a piece the arguments' JSON must have */
} Case;

static const Case CASES[] = {
  { "en", "What time is it?", "get_time", NULL },
  { "en", "How much battery do I have?", "get_battery", NULL },
  { "en", "Set an alarm for 6:30", "set_alarm", "\"time\":\"06:30\"" },
  { "en", "Wake me up at seven thirty pm", "set_alarm", "\"time\":\"19:30\"" },
  { "en", "Set an alarm for half past six.", "set_alarm", "\"time\":\"06:30\"" },
  { "en", "Cancel my 6:45 alarm.", "cancel_alarm", "\"time\":\"06:45\"" },
  { "en", "What alarms do I have?", "get_alarms", NULL },
  { "en", "Set a timer for 10 minutes.", "set_timer", "\"minutes\":10" },
  { "en", "Set a timer for twenty five minutes", "set_timer", "\"minutes\":25" },
  { "en", "Stop the timer.", "cancel_timer", NULL },
  { "en", "Turn off Wi-Fi.", "set_wifi_bluetooth", "\"on\":false" },
  { "en", "Turn on Bluetooth", "set_wifi_bluetooth", "\"radio\":\"bluetooth\",\"on\":true" },
  { "en", "Open the camera.", "open_app", "\"name\":\"camera\"" },
  { "en", "Call Anna.", "propose_call", "\"to\":\"Anna\"" },
  { "en", "Text Anna saying I'm on my way.", "propose_message", "\"to\":\"Anna\",\"text\":\"I'm on my way.\"" },
  { "en", "Send a message to Anna-Lena saying see you", "propose_message", "\"to\":\"Anna-Lena\"" },
  { "en", "Read my messages.", "read_messages", NULL },
  { "en", "Undo that.", "undo_last_action", NULL },
  { "en", "What did you just do?", "get_action_log", NULL },
  { "en", "Answer.", "answer_call", NULL },
  { "en", "Decline and text I'll call you back.", "decline_call", "\"text\":\"I'll call you back.\"" },
  { "en", "Hang up.", "call_control", "hang_up" },
  { "en", "Tell me a joke.", NULL, NULL },
  { "en", "Don't answer it.", NULL, NULL },
  { "de", "Nicht auflegen!", NULL, NULL },
  { "es", "No contestes.", NULL, NULL },
  { "de", "Wie spät ist es?", "get_time", NULL },
  { "de", "Wie viel Akku habe ich noch?", "get_battery", NULL },
  { "de", "Stell einen Wecker auf halb sieben.", "set_alarm", "\"time\":\"06:30\"" },
  { "de", "Weck mich um 7 Uhr 15", "set_alarm", "\"time\":\"07:15\"" },
  { "de", "Lösch den Wecker um 6:45.", "cancel_alarm", "\"time\":\"06:45\"" },
  { "de", "Timer für fünfundzwanzig Minuten", "set_timer", "\"minutes\":25" },
  { "de", "Schalte das WLAN aus.", "set_wifi_bluetooth", "\"radio\":\"wifi\",\"on\":false" },
  { "de", "Schalte Bluetooth ein.", "set_wifi_bluetooth", "\"radio\":\"bluetooth\",\"on\":true" },
  { "de", "Öffne die Kamera.", "open_app", "\"name\":\"Kamera\"" },
  { "de", "Ruf Anna an.", "propose_call", "\"to\":\"Anna\"" },
  { "de", "Schreib Anna, dass ich später komme.", "propose_message", "\"text\":\"ich später komme.\"" },
  { "de", "Lies meine Nachrichten vor.", "read_messages", NULL },
  { "de", "Mach das rückgängig.", "undo_last_action", NULL },
  { "de", "Was hast du gerade gemacht?", "get_action_log", NULL },
  { "de", "Ablehnen.", "decline_call", NULL },
  { "de", "Leg auf.", "call_control", "hang_up" },
  { "es", "¿Qué hora es?", "get_time", NULL },
  { "es", "Pon una alarma a las siete y media.", "set_alarm", "\"time\":\"07:30\"" },
  { "es", "Pon un temporizador de cinco minutos.", "set_timer", "\"minutes\":5" },
  { "es", "Temporizador de treinta y cinco minutos", "set_timer", "\"minutes\":35" },
  { "es", "Apaga el wifi.", "set_wifi_bluetooth", "\"on\":false" },
  { "es", "Llama a Carlos.", "propose_call", "\"to\":\"Carlos\"" },
  { "es", "Escribe a Anna que llego tarde.", "propose_message", "\"to\":\"Anna\",\"text\":\"llego tarde.\"" },
  { "es", "Deshaz eso.", "undo_last_action", NULL },
  { "es", "¿Qué acabas de hacer?", "get_action_log", NULL },
  { "es", "Abre la cámara.", "open_app", "\"name\":\"cámara\"" },
  { "es", "Lee mis mensajes.", "read_messages", NULL },
  { "es", "Contesta.", "answer_call", NULL },
  { "fr", "Quelle heure est-il ?", "get_time", NULL },
  { "fr", "Mets un réveil à sept heures trente", "set_alarm", "\"time\":\"07:30\"" },
  { "fr", "Réveille-moi à six heures et demie", "set_alarm", "\"time\":\"06:30\"" },
  { "fr", "Lance un minuteur de dix minutes", "set_timer", "\"minutes\":10" },
  { "fr", "Minuteur de vingt et une minutes", "set_timer", "\"minutes\":21" },
  { "fr", "Éteins le Wi-Fi.", "set_wifi_bluetooth", "\"on\":false" },
  { "fr", "Appelle Anna.", "propose_call", "\"to\":\"Anna\"" },
  { "fr", "Écris à Anna que j'arrive.", "propose_message", "\"text\":\"j'arrive.\"" },
  { "fr", "Annule.", "undo_last_action", NULL },
  { "fr", "Annule le réveil de 6 h 45", "cancel_alarm", "\"time\":\"06:45\"" },
  { "fr", "Qu'est-ce que tu as fait ?", "get_action_log", NULL },
  { "fr", "Lis mes messages.", "read_messages", NULL },
  { "fr", "Batterie ?", "get_battery", NULL },
  { "it", "Che ore sono?", "get_time", NULL },
  { "it", "Imposta una sveglia alle sette e mezza.", "set_alarm", "\"time\":\"07:30\"" },
  { "it", "Timer di venticinque minuti", "set_timer", "\"minutes\":25" },
  { "it", "Accendi il bluetooth.", "set_wifi_bluetooth", "\"radio\":\"bluetooth\",\"on\":true" },
  { "it", "Chiama Marco.", "propose_call", "\"to\":\"Marco\"" },
  { "it", "Scrivi a Anna che arrivo.", "propose_message", "\"text\":\"arrivo.\"" },
  { "it", "Annulla.", "undo_last_action", NULL },
  { "it", "Cosa hai fatto?", "get_action_log", NULL },
  { "it", "Apri la fotocamera.", "open_app", "\"name\":\"fotocamera\"" },
  { "it", "Leggi i messaggi.", "read_messages", NULL },
  { "ru", "Который час?", "get_time", NULL },
  { "ru", "Поставь будильник на семь тридцать", "set_alarm", "\"time\":\"07:30\"" },
  { "ru", "Таймер на пять минут", "set_timer", "\"minutes\":5" },
  { "ru", "Выключи вайфай", "set_wifi_bluetooth", "\"radio\":\"wifi\",\"on\":false" },
  { "ru", "Позвони Анне", "propose_call", "\"to\":\"Анне\"" },
  { "ru", "Напиши Анне, что я еду", "propose_message", "\"to\":\"Анне\",\"text\":\"я еду\"" },
  { "ru", "Отмени", "undo_last_action", NULL },
  { "ru", "Что ты сделал?", "get_action_log", NULL },
  { "ru", "Открой камеру", "open_app", "\"name\":\"камеру\"" },
  { "ru", "Прочитай сообщения", "read_messages", NULL },
  { "ru", "Сколько заряда?", "get_battery", NULL },
  { "uk", "Котра година?", "get_time", NULL },
  { "uk", "Постав будильник на сьому тридцять", "set_alarm", "\"time\":\"07:30\"" },
  { "uk", "Розбуди мене о сьомій ранку", "set_alarm", "\"time\":\"07:00\"" },
  { "uk", "Розбуди мене о другій дня", "set_alarm", "\"time\":\"14:00\"" },
  { "uk", "Будильник на пів на восьму", "set_alarm", "\"time\":\"07:30\"" },
  { "uk", "Постав будильник на 6:45", "set_alarm", "\"time\":\"06:45\"" },
  { "uk", "Видали будильник на сьому", "cancel_alarm", "\"time\":\"07:00\"" },
  /* the apostrophe as the recognisers write it, or not at all */
  { "uk", "Таймер на п'ять хвилин", "set_timer", "\"minutes\":5" },
  { "uk", "Таймер на пʼять хвилин", "set_timer", "\"minutes\":5" },
  { "uk", "таймер на п’ять хвилин", "set_timer", "\"minutes\":5" },
  { "uk", "таймер на пять хвилин", "set_timer", "\"minutes\":5" },
  { "uk", "Таймер на двадцять пʼять хвилин", "set_timer", "\"minutes\":25" },
  { "uk", "Таймер на дві хвилини", "set_timer", "\"minutes\":2" },
  { "uk", "Постав таймер на півгодини", "set_timer", "\"minutes\":30" },
  { "uk", "Зупини таймер", "cancel_timer", NULL },
  { "uk", "Вимкни вайфай", "set_wifi_bluetooth", "\"radio\":\"wifi\",\"on\":false" },
  { "uk", "Увімкни блютуз", "set_wifi_bluetooth", "\"radio\":\"bluetooth\",\"on\":true" },
  { "uk", "Подзвони Анні", "propose_call", "\"to\":\"Анні\"" },
  { "uk", "Подзвони мені", NULL, NULL },
  { "uk", "Напиши Анні, що я їду", "propose_message", "\"to\":\"Анні\",\"text\":\"я їду\"" },
  { "uk", "Напиши повідомлення Анні, що я запізнюся", "propose_message", "\"to\":\"Анні\"" },
  { "uk", "Скасуй", "undo_last_action", NULL },
  { "uk", "Що ти зробив?", "get_action_log", NULL },
  { "uk", "Відкрий камеру", "open_app", "\"name\":\"камеру\"" },
  { "uk", "Відкрий застосунок Годинник", "open_app", "\"name\":\"Годинник\"" },
  { "uk", "Прочитай мої повідомлення", "read_messages", NULL },
  { "uk", "Який заряд батареї?", "get_battery", NULL },
  { "uk", "Скільки заряду?", "get_battery", NULL },
  { "uk", "Відповідай", "answer_call", NULL },
  { "uk", "Не відповідай", NULL, NULL },
  { "uk", "Відхили", "decline_call", NULL },
  { "uk", "Поклади слухавку", "call_control", "hang_up" },
};

static void
test_parse (void)
{
  for (guint i = 0; i < G_N_ELEMENTS (CASES); i++)
    {
      const Case *c = &CASES[i];
      g_autofree char *args = NULL;
      g_autofree char *tool = dictate_offline_parse (c->lang, c->said, &args);

      if (g_strcmp0 (tool, c->tool) != 0 || (c->args && (!args || !strstr (args, c->args))))
        g_error ("[%s] \"%s\": %s %s, wanted %s %s", c->lang, c->said, tool ? tool : "(none)", args ? args : "",
                 c->tool ? c->tool : "(none)", c->args ? c->args : "");
    }
}

static void
test_numbers (void)
{
  static const char *const cases[][3] = {
    { "en", "twenty five past", "25 past" }, { "de", "dreiundvierzig", "43" }, { "es", "veintidós", "22" },
    { "fr", "dix sept heures", "17 heures" }, { "it", "ventotto", "28" }, { "ru", "двадцать пять", "25" },
    { "en", "6.30", "6:30" },
    { "uk", "двадцять п'ять", "25" }, { "uk", "пʼятнадцять", "15" }, { "uk", "дві", "2" },
    { "uk", "о сьомій", "о 7" }, { "uk", "на девʼяту", "на 9" },
    /* Ukrainian's apostrophe, any of them or none, is one word; its letters stay its own */
    { "uk", "з'єднання зʼєднання з’єднання зєднання", "зєднання зєднання зєднання зєднання" },
    { "uk", "Ґанок Їжак Єнот Іван", "ґанок їжак єнот іван" },
    { "uk", "'так' ʼні", "так ні" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *got = dictate_offline_normalize (cases[i][0], cases[i][1]);
      g_assert_cmpstr (got, ==, cases[i][2]);
    }
}

/* made-up tool results, as the tools write them */
static char *
fake_run (const char *name, const char *arguments, gpointer data)
{
  GPtrArray *ran = data;

  g_ptr_array_add (ran, g_strdup (name));
  if (!strcmp (name, "get_time"))
    return g_strdup ("{\"time\":\"14:05\",\"date\":\"2026-11-23\"}");
  if (!strcmp (name, "set_alarm"))
    return g_strdup ("{\"alarm_set\":\"06:30\",\"rings\":\"tomorrow at 06:30\",\"can_undo\":true}");
  if (!strcmp (name, "get_messages") && strstr (arguments, "contact"))
    return g_strdup ("{\"with\":\"Anna\",\"messages\":[{\"from\":\"Anna\",\"text\":\"Bin gleich da\"}]}");
  if (!strcmp (name, "get_messages"))
    return g_strdup ("{\"conversations\":[{\"with\":\"Anna\",\"unread\":1}]}");
  if (!strcmp (name, "undo_last_action"))
    return g_strdup ("{\"error\":\"Agent has done nothing in the last day that could be undone.\"}");
  return g_strdup ("{\"error\":\"no\"}");
}

static void
test_replies (void)
{
  g_autoptr (GPtrArray) ran = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *time = dictate_offline_reply ("de", "Wie spät ist es?", FALSE, fake_run, ran);
  g_autofree char *alarm = dictate_offline_reply ("fr", "Réveil à six heures trente", FALSE, fake_run, ran);
  g_autofree char *read = dictate_offline_reply ("en", "Read my messages", FALSE, fake_run, ran);
  g_autofree char *quiet = dictate_offline_reply ("en", "Read my messages", TRUE, fake_run, ran);
  g_autofree char *undo = dictate_offline_reply ("it", "Annulla", FALSE, fake_run, ran);
  g_autofree char *unknown = dictate_offline_reply ("ru", "Расскажи анекдот", FALSE, fake_run, ran);
  g_autofree char *text = dictate_offline_reply ("en", "Text Anna", FALSE, fake_run, ran);
  g_autofree char *uk = dictate_offline_reply ("uk", "Котра година?", FALSE, fake_run, ran);

  g_assert_cmpstr (time, ==, "Es ist 14:05 Uhr.");
  g_assert_cmpstr (alarm, ==, "Réveil réglé à 06:30. Dites « annuler » pour le supprimer.");
  g_assert_cmpstr (read, ==, "Unread messages: 1. The newest, from Anna: Bin gleich da.");
  /* private mode on the speaker: no names, no texts */
  g_assert_cmpstr (quiet, ==, "Unread messages: 1.");
  g_assert_cmpstr (undo, ==, "Non c'è niente da annullare.");
  g_assert_nonnull (strstr (unknown, "Офлайн"));
  /* no text: asked for, nothing run */
  g_assert_nonnull (strstr (text, "What should the message say"));
  g_assert_cmpstr (uk, ==, "Зараз 14:05.");
  g_assert_cmpuint (ran->len, ==, 7);
}

/* "send" and "cancel" said to a card, in every language, and what is not either */
static void
test_confirm_word (void)
{
  static const struct {
    const char *language, *said;
    DictateConfirmWord word;
  } cases[] = {
    { "en", "Send.", DICTATE_CONFIRM_WORD_CONFIRM },
    { "en", "Yes, send it please", DICTATE_CONFIRM_WORD_CONFIRM },
    { "en", "OK, call her now.", DICTATE_CONFIRM_WORD_CONFIRM },
    { "en", "Cancel", DICTATE_CONFIRM_WORD_CANCEL },
    { "en", "No, don't send it!", DICTATE_CONFIRM_WORD_CANCEL },
    { "en", "never mind", DICTATE_CONFIRM_WORD_CANCEL },
    { "en", "Send it to Anna instead", DICTATE_CONFIRM_WORD_NONE },
    { "en", "Change 10 to 10:30", DICTATE_CONFIRM_WORD_NONE },
    { "en", "No, send it", DICTATE_CONFIRM_WORD_NONE },
    { "en", "please", DICTATE_CONFIRM_WORD_NONE },
    { "en", "", DICTATE_CONFIRM_WORD_NONE },
    { "de", "Ja, schick es bitte ab", DICTATE_CONFIRM_WORD_CONFIRM },
    { "de", "Ja, schick es bitte", DICTATE_CONFIRM_WORD_CONFIRM },
    { "de", "Senden!", DICTATE_CONFIRM_WORD_CONFIRM },
    { "de", "Abbrechen", DICTATE_CONFIRM_WORD_CANCEL },
    { "de", "Nein, nicht senden", DICTATE_CONFIRM_WORD_CANCEL },
    { "de", "Schick es an Anna", DICTATE_CONFIRM_WORD_NONE },
    { "es", "Sí, envíalo", DICTATE_CONFIRM_WORD_CONFIRM },
    { "es", "No, cancélalo", DICTATE_CONFIRM_WORD_CANCEL },
    { "fr", "Oui, envoie-le s'il te plaît", DICTATE_CONFIRM_WORD_CONFIRM },
    { "fr", "Non, ne l'envoie pas", DICTATE_CONFIRM_WORD_CANCEL },
    { "it", "Sì, invialo", DICTATE_CONFIRM_WORD_CONFIRM },
    { "it", "Annulla", DICTATE_CONFIRM_WORD_CANCEL },
    { "ru", "Да, отправь", DICTATE_CONFIRM_WORD_CONFIRM },
    { "ru", "Нет, не надо", DICTATE_CONFIRM_WORD_CANCEL },
    { "ru", "Отправь Анне", DICTATE_CONFIRM_WORD_NONE },
    { "nl", "Ja, verstuur het maar", DICTATE_CONFIRM_WORD_CONFIRM },
    { "nl", "Ja, stuur maar", DICTATE_CONFIRM_WORD_CONFIRM },
    { "nl", "Nee, laat maar", DICTATE_CONFIRM_WORD_CANCEL },
    /* accents or none, an apostrophe straight, curly, a space or nothing: as the recogniser writes them */
    { "fr", "D’accord, envoie-le", DICTATE_CONFIRM_WORD_CONFIRM },
    { "fr", "daccord envoie", DICTATE_CONFIRM_WORD_CONFIRM },
    { "fr", "Arrête", DICTATE_CONFIRM_WORD_CANCEL },
    { "fr", "arrete", DICTATE_CONFIRM_WORD_CANCEL },
    { "es", "Envia", DICTATE_CONFIRM_WORD_CONFIRM },
    { "es", "Olvídalo", DICTATE_CONFIRM_WORD_CANCEL },
    { "de", "Bestätigen", DICTATE_CONFIRM_WORD_CONFIRM },
    { "de", "bestatigen bitte", DICTATE_CONFIRM_WORD_CONFIRM },
    { "it", "D'accordo, mandalo", DICTATE_CONFIRM_WORD_CONFIRM },
    { "it", "Si, invialo", DICTATE_CONFIRM_WORD_CONFIRM },
    { "ru", "Всё верно", DICTATE_CONFIRM_WORD_CONFIRM },
    { "ru", "все верно", DICTATE_CONFIRM_WORD_CONFIRM },
    { "nl", "Oké, verstuur het", DICTATE_CONFIRM_WORD_CONFIRM },
    { "en", "dont send it", DICTATE_CONFIRM_WORD_CANCEL },
    { "en", "That’s right", DICTATE_CONFIRM_WORD_CONFIRM },
    { "uk", "Так, надішли", DICTATE_CONFIRM_WORD_CONFIRM },
    { "uk", "Добре, надішли будь ласка", DICTATE_CONFIRM_WORD_CONFIRM },
    { "uk", "Подзвони їй", DICTATE_CONFIRM_WORD_CONFIRM },
    { "uk", "Ні, не треба", DICTATE_CONFIRM_WORD_CANCEL },
    { "uk", "Скасуй", DICTATE_CONFIRM_WORD_CANCEL },
    { "uk", "Не надсилай", DICTATE_CONFIRM_WORD_CANCEL },
    { "uk", "Надішли Анні", DICTATE_CONFIRM_WORD_NONE },
    { "uk", "Ні, надішли", DICTATE_CONFIRM_WORD_NONE },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      DictateConfirmWord got = dictate_offline_confirm_word (cases[i].language, cases[i].said);

      if (got != cases[i].word)
        g_error ("\"%s\" (%s): %d, not %d", cases[i].said, cases[i].language, got, cases[i].word);
    }
  g_assert_cmpint (dictate_offline_confirm_word ("en", NULL), ==, DICTATE_CONFIRM_WORD_NONE);
}

/* V3: Vision help's words, a whole turn only: on, off, and what is for the model */
static void
test_vision_word (void)
{
  static const struct {
    const char *language, *said;
    int on;
  } cases[] = {
    { "en", "Turn on vision help", 1 },
    { "en", "Vibe, turn on Vision help please.", 1 },
    { "en", "I can't see the screen", 1 },
    { "en", "I'm blind", 1 },
    { "en", "turn off vision help", 0 },
    { "en", "Vibe turn off blind mode", 0 },
    { "en", "how do I turn on vision help", -1 },
    { "en", "my friend is blind", -1 },
    { "en", "turn on the flashlight", -1 },
    { "en", "vibe", -1 },
    { "en", "", -1 },
    { "de", "Sehhilfe einschalten", 1 },
    { "de", "Ich kann den Bildschirm nicht sehen.", 1 },
    { "de", "Sehhilfe aus, bitte", 0 },
    { "es", "Activa la ayuda visual", 1 },
    { "es", "No veo la pantalla", 1 },
    { "es", "Desactiva la ayuda visual", 0 },
    { "fr", "Active l'aide visuelle", 1 },
    { "fr", "Je ne vois pas l’écran", 1 },
    { "fr", "Désactive l'aide visuelle", 0 },
    { "it", "Attiva aiuto visivo", 1 },
    { "it", "Modalità cieco", 1 },
    { "it", "Disattiva aiuto visivo", 0 },
    { "ru", "Включи помощь зрению", 1 },
    { "ru", "Я не вижу экран", 1 },
    { "ru", "Вайб, выключи помощь зрению", 0 },
    { "ru", "Как включить помощь зрению?", -1 },
    { "uk", "Увімкни допомогу зору", 1 },
    { "uk", "Я не бачу екран", 1 },
    { "uk", "Вайб, вимкни допомогу зору, будь ласка", 0 },
    { "uk", "Як увімкнути допомогу зору?", -1 },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      int got = dictate_offline_vision_word (cases[i].language, cases[i].said);

      if (got != cases[i].on)
        g_error ("\"%s\" (%s): %d, not %d", cases[i].said, cases[i].language, got, cases[i].on);
    }
  g_assert_cmpint (dictate_offline_vision_word ("en", NULL), ==, -1);
  for (guint l = 0; l < 7; l++)
    for (guint line = 0; line < DICTATE_VISION_N_LINES; line++)
      {
        static const char *const codes[] = { "en", "de", "es", "fr", "it", "ru", "uk" };
        const char *text = dictate_offline_vision_line (codes[l], line);

        g_assert_nonnull (text);
        g_assert_cmpuint (strlen (text), >, 10);
        g_assert_null (strchr (text, '%'));
      }
}

/* plan 2.4 (arch-a11y-b2 P1-4): a call's own words, a whole short turn and no question */
static void
test_call_command (void)
{
  static const struct {
    const char *language, *said, *tool;
  } cases[] = {
    { "en", "answer", "answer_call" },
    { "en", "Answer it.", "answer_call" },
    { "en", "decline", "decline_call" },
    { "en", "decline and text them I'm busy in a meeting right now", "decline_call" },
    { "en", "hang up", "call_control" },
    { "en", "should I decline?", NULL },
    { "en", "who is it, decline?", NULL },
    { "en", "Vibe, should I decline?", NULL },
    { "en", "hey, can you answer", "answer_call" },
    { "en", "can I answer?", NULL },
    { "es", "por favor, contesta", "answer_call" },
    { "es", "¿por qué contesto?", NULL },
    { "de", "Vibe, soll ich annehmen?", NULL },
    { "en", "should I answer", NULL },
    { "en", "don't answer", NULL },
    { "en", "answer Anna's email about the meeting tomorrow", NULL },
    { "en", "please could you decline this one for me now", NULL },
    { "en", "what's the weather", NULL },
    { "de", "ablehnen", "decline_call" },
    { "de", "Soll ich ablehnen?", NULL },
    { "ru", "Кто звонит?", NULL },
    { "uk", "Відповідай", "answer_call" },
    { "uk", "Відхили", "decline_call" },
    { "uk", "Хто дзвонить?", NULL },
    { "uk", "Чи відповісти?", NULL },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *got = dictate_offline_call_command (cases[i].language, cases[i].said);

      if (g_strcmp0 (got, cases[i].tool))
        g_error ("\"%s\" (%s): %s, not %s", cases[i].said, cases[i].language, got ? got : "none",
                 cases[i].tool ? cases[i].tool : "none");
    }
}

/* "read me the code": Vibe's own, never the model's (dictate-codes.h) */
static void
test_code_asked (void)
{
  g_assert_true (dictate_offline_code_asked ("en", "Read me the code"));
  g_assert_true (dictate_offline_code_asked ("en", "vibe, what's the code?"));
  g_assert_true (dictate_offline_code_asked ("de", "Lies mir den Code vor"));
  g_assert_true (dictate_offline_code_asked ("ru", "Прочитай код"));
  g_assert_true (dictate_offline_code_asked ("uk", "Прочитай мені код"));
  g_assert_true (dictate_offline_code_asked ("es", "léeme el código"));
  g_assert_false (dictate_offline_code_asked ("en", "read me the code of conduct of the club"));
  g_assert_false (dictate_offline_code_asked ("en", "send the code to Anna"));
  g_assert_false (dictate_offline_code_asked ("en", "what's the weather"));
  for (guint i = 0; i < DICTATE_CODE_N_LINES; i++)
    g_assert_cmpstr (dictate_offline_code_line ("fr", i), !=, "");
  g_assert_nonnull (strstr (dictate_offline_code_line ("en", DICTATE_CODE_READ), "%s"));
  /* printf's arguments: who, when, the digits twice; without who, three */
  for (guint l = 0; l < 7; l++)
    {
      static const char *const LANGS[] = { "en", "de", "es", "fr", "it", "ru", "uk" };
      static const struct { DictateCodeLine line; guint n; } FORMATS[] = {
        { DICTATE_CODE_READ, 4 }, { DICTATE_CODE_READ_ANON, 3 }, { DICTATE_CODE_NONE, 0 }, { DICTATE_CODE_LOCKED, 0 },
        { DICTATE_CODE_IN_CALL, 0 }, { DICTATE_CODE_ALOUD_ONLY, 0 }, { DICTATE_CODE_NO_ACCESS, 0 },
      };

      for (guint f = 0; f < G_N_ELEMENTS (FORMATS); f++)
        {
          const char *line = dictate_offline_code_line (LANGS[l], FORMATS[f].line);
          guint n = 0;

          for (const char *p = strchr (line, '%'); p; p = strchr (p + 1, '%'))
            {
              g_assert_cmpint (p[1], ==, 's');
              n++;
            }
          if (n != FORMATS[f].n)
            g_error ("%s: code line %d has %u %%s, not %u", LANGS[l], FORMATS[f].line, n, FORMATS[f].n);
        }
    }
}

/* a11y-r3 item 8: Vibe's own speech, a whole turn */
static void
test_speech_command (void)
{
  static const struct {
    const char *language, *said;
    DictateSpeechCommand command;
  } cases[] = {
    { "en", "Repeat that.", DICTATE_SPEECH_REPEAT },
    { "en", "vibe, say that again please", DICTATE_SPEECH_REPEAT },
    { "en", "Faster", DICTATE_SPEECH_FASTER },
    { "en", "slow down", DICTATE_SPEECH_SLOWER },
    { "en", "Louder!", DICTATE_SPEECH_LOUDER },
    { "en", "turn it down", DICTATE_SPEECH_QUIETER },
    { "en", "What can I say?", DICTATE_SPEECH_HELP },
    { "en", "what's waiting", DICTATE_SPEECH_WAITING },
    { "de", "Sprich langsamer", DICTATE_SPEECH_SLOWER },
    { "es", "Más rápido", DICTATE_SPEECH_FASTER },
    { "fr", "Répète", DICTATE_SPEECH_REPEAT },
    { "it", "più forte", DICTATE_SPEECH_LOUDER },
    { "ru", "Тише", DICTATE_SPEECH_QUIETER },
    { "ru", "Что ты умеешь?", DICTATE_SPEECH_HELP },
    /* a11y-redesign-r7: what's happening, home, the lesson */
    { "en", "What's happening?", DICTATE_SPEECH_STATUS },
    { "en", "vibe, what's going on", DICTATE_SPEECH_STATUS },
    { "en", "Status.", DICTATE_SPEECH_STATUS },
    { "en", "What can I do now?", DICTATE_SPEECH_STATUS },
    { "en", "What do I do now?", DICTATE_SPEECH_STATUS },
    { "en", "Where am I?", DICTATE_SPEECH_NONE },
    { "en", "Go home.", DICTATE_SPEECH_HOME },
    { "en", "home", DICTATE_SPEECH_HOME },
    { "en", "Home screen", DICTATE_SPEECH_HOME },
    { "en", "go back home please", DICTATE_SPEECH_HOME },
    { "en", "Lesson.", DICTATE_SPEECH_LESSON },
    { "en", "teach me", DICTATE_SPEECH_LESSON },
    { "en", "Teach me again.", DICTATE_SPEECH_LESSON },
    { "en", "Start the lesson", DICTATE_SPEECH_LESSON },
    { "en", "How do I use this?", DICTATE_SPEECH_LESSON },
    { "de", "Was ist los?", DICTATE_SPEECH_STATUS },
    { "de", "Was mache ich jetzt?", DICTATE_SPEECH_STATUS },
    { "de", "Wo bin ich?", DICTATE_SPEECH_NONE },
    { "de", "Zum Startbildschirm", DICTATE_SPEECH_HOME },
    { "de", "Startbildschirm", DICTATE_SPEECH_HOME },
    { "de", "Lektion", DICTATE_SPEECH_LESSON },
    { "de", "Bring es mir nochmal bei", DICTATE_SPEECH_LESSON },
    { "de", "Was wartet?", DICTATE_SPEECH_WAITING },
    { "es", "¿Qué pasa?", DICTATE_SPEECH_STATUS },
    { "es", "¿Qué hago ahora?", DICTATE_SPEECH_STATUS },
    { "es", "¿Dónde estoy?", DICTATE_SPEECH_NONE },
    { "es", "Pantalla de inicio", DICTATE_SPEECH_HOME },
    { "es", "Vuelve al inicio", DICTATE_SPEECH_HOME },
    { "es", "Lección", DICTATE_SPEECH_LESSON },
    { "es", "Enséñame otra vez", DICTATE_SPEECH_LESSON },
    { "fr", "Qu'est-ce qui se passe ?", DICTATE_SPEECH_STATUS },
    { "fr", "Je fais quoi maintenant ?", DICTATE_SPEECH_STATUS },
    { "fr", "Où suis-je ?", DICTATE_SPEECH_NONE },
    { "fr", "Retour à l’accueil", DICTATE_SPEECH_HOME },
    { "fr", "Accueil", DICTATE_SPEECH_HOME },
    { "fr", "Leçon", DICTATE_SPEECH_LESSON },
    { "fr", "Apprends-moi encore", DICTATE_SPEECH_LESSON },
    { "it", "Cosa sta succedendo?", DICTATE_SPEECH_STATUS },
    { "it", "Cosa faccio adesso?", DICTATE_SPEECH_STATUS },
    { "it", "Dove sono?", DICTATE_SPEECH_NONE },
    { "it", "Torna alla home", DICTATE_SPEECH_HOME },
    { "it", "Home", DICTATE_SPEECH_HOME },
    { "it", "Lezione", DICTATE_SPEECH_LESSON },
    { "it", "Insegnami di nuovo", DICTATE_SPEECH_LESSON },
    { "ru", "Что происходит?", DICTATE_SPEECH_STATUS },
    { "ru", "Что мне сейчас делать?", DICTATE_SPEECH_STATUS },
    { "ru", "Где я?", DICTATE_SPEECH_NONE },
    { "ru", "Домой", DICTATE_SPEECH_HOME },
    { "ru", "На главный экран", DICTATE_SPEECH_HOME },
    { "ru", "Урок", DICTATE_SPEECH_LESSON },
    { "ru", "Научи меня ещё раз", DICTATE_SPEECH_LESSON },
    /* "what's new" is the model's, not the moment's status */
    { "en", "What's new?", DICTATE_SPEECH_NONE },
    { "de", "Was gibt's Neues?", DICTATE_SPEECH_NONE },
    { "es", "¿Qué hay de nuevo?", DICTATE_SPEECH_NONE },
    { "fr", "Quoi de neuf ?", DICTATE_SPEECH_NONE },
    { "it", "Che novità ci sono?", DICTATE_SPEECH_NONE },
    { "ru", "Что нового?", DICTATE_SPEECH_NONE },
    /* "home" in a longer turn is not going home */
    { "en", "call home", DICTATE_SPEECH_NONE },
    { "en", "how long is the drive home", DICTATE_SPEECH_NONE },
    { "de", "Ruf zu Hause an", DICTATE_SPEECH_NONE },
    { "es", "Llama a casa", DICTATE_SPEECH_NONE },
    { "fr", "Appelle la maison", DICTATE_SPEECH_NONE },
    { "it", "Chiama casa", DICTATE_SPEECH_NONE },
    { "ru", "Позвони домой", DICTATE_SPEECH_NONE },
    { "en", "teach me French", DICTATE_SPEECH_NONE },
    { "en", "where am I going tomorrow", DICTATE_SPEECH_NONE },
    /* more than the command: the model's */
    { "en", "repeat the alarm every day", DICTATE_SPEECH_NONE },
    { "en", "turn it up to 80", DICTATE_SPEECH_NONE },
    { "en", "help me write to Anna", DICTATE_SPEECH_NONE },
    { "en", "faster route home", DICTATE_SPEECH_NONE },
    { "uk", "Повтори", DICTATE_SPEECH_REPEAT },
    { "uk", "Що-що?", DICTATE_SPEECH_REPEAT },
    { "uk", "Говори повільніше", DICTATE_SPEECH_SLOWER },
    { "uk", "Голосніше!", DICTATE_SPEECH_LOUDER },
    { "uk", "Зменш гучність", DICTATE_SPEECH_QUIETER },
    { "uk", "Що ти вмієш?", DICTATE_SPEECH_HELP },
    { "uk", "Що чекає?", DICTATE_SPEECH_WAITING },
    { "uk", "Що відбувається?", DICTATE_SPEECH_STATUS },
    { "uk", "Вайб, що мені зараз робити?", DICTATE_SPEECH_STATUS },
    { "uk", "Де я?", DICTATE_SPEECH_NONE },
    { "uk", "Додому", DICTATE_SPEECH_HOME },
    { "uk", "На головний екран", DICTATE_SPEECH_HOME },
    { "uk", "Урок", DICTATE_SPEECH_LESSON },
    { "uk", "Навчи мене ще раз", DICTATE_SPEECH_LESSON },
    { "uk", "Що нового?", DICTATE_SPEECH_NONE },
    { "uk", "Подзвони додому", DICTATE_SPEECH_NONE },
    { "uk", "Повтори будильник щодня", DICTATE_SPEECH_NONE },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      DictateSpeechCommand got = dictate_offline_speech_command (cases[i].language, cases[i].said);

      if (got != cases[i].command)
        g_error ("\"%s\" (%s): %d, not %d", cases[i].said, cases[i].language, got, cases[i].command);
    }
  for (guint l = 0; l < 7; l++)
    for (guint i = 0; i < DICTATE_SPEECH_N_LINES; i++)
      {
        static const char *const LANGS[] = { "en", "de", "es", "fr", "it", "ru", "uk" };
        const char *line = dictate_offline_speech_line (LANGS[l], i);

        if (!line || !*line)
          g_error ("%s: speech line %u missing", LANGS[l], i);
        if (strchr (line, '%'))
          g_error ("%s: speech line %u has a %%", LANGS[l], i);
      }
}

/* a11y-r3 item 10: "read it" after a new text, as a whole turn; and the lines' printf arguments in every language */
static void
test_message (void)
{
  static const char *const LANGS[] = { "en", "de", "es", "fr", "it", "ru", "uk" };
  static const struct { DictateMessageLine line; guint n; } FORMATS[] = {
    { DICTATE_MESSAGE_NEW_KEYS, 1 }, { DICTATE_MESSAGE_NEW_VOICE, 1 }, { DICTATE_MESSAGE_CODE, 1 },
    { DICTATE_MESSAGE_SAYS, 2 }, { DICTATE_MESSAGE_LOCKED, 0 }, { DICTATE_MESSAGE_GONE, 0 },
    { DICTATE_MESSAGE_NUMBER, 1 },
    { DICTATE_MESSAGE_BUSY, 1 },
  };

  g_assert_true (dictate_offline_message_read_word ("en", "Read it.", FALSE));
  g_assert_true (dictate_offline_message_read_word ("en", "Vibe, read it to me", FALSE));
  g_assert_true (dictate_offline_message_read_word ("de", "Lies vor", FALSE));
  g_assert_true (dictate_offline_message_read_word ("ru", "Прочитай", FALSE));
  g_assert_true (dictate_offline_message_read_word ("uk", "Прочитай його", FALSE));
  g_assert_true (dictate_offline_message_read_word ("uk", "Так", TRUE));
  g_assert_false (dictate_offline_message_read_word ("en", "read my emails from yesterday", TRUE));
  g_assert_false (dictate_offline_message_read_word ("en", "call Anna", TRUE));
  /* "yes" only right after the announcement (a11y-r5 #5) */
  g_assert_true (dictate_offline_message_read_word ("en", "Yes.", TRUE));
  g_assert_false (dictate_offline_message_read_word ("en", "Yes.", FALSE));
  for (guint l = 0; l < G_N_ELEMENTS (LANGS); l++)
    for (guint f = 0; f < G_N_ELEMENTS (FORMATS); f++)
      {
        const char *line = dictate_offline_message_line (LANGS[l], FORMATS[f].line);
        guint n = 0;

        g_assert_nonnull (line);
        for (const char *p = strchr (line, '%'); p; p = strchr (p + 1, '%'))
          {
            g_assert_cmpint (p[1], ==, 's');
            n++;
          }
        if (n != FORMATS[f].n)
          g_error ("%s: message line %d has %u %%s, not %u", LANGS[l], FORMATS[f].line, n, FORMATS[f].n);
      }
}

/* item 13: the band's colours, each named once, and "what do the colours mean" */
static void
test_colours (void)
{
  static const char *const LANGS[] = { "en", "de", "es", "fr", "it", "ru", "uk" };

  for (guint l = 0; l < G_N_ELEMENTS (LANGS); l++)
    {
      for (guint c = 0; c < DICTATE_COLOUR_N_LINES; c++)
        {
          const char *line = dictate_offline_colour_line (LANGS[l], c);

          g_assert_nonnull (line);
          g_assert_null (strchr (line, '%'));
          g_assert_cmpuint (strlen (line), >, 10);
        }
      g_assert_nonnull (dictate_offline_speech_line (LANGS[l], DICTATE_SPEECH_COLOURS_LINE));
    }
  g_assert_cmpint (dictate_offline_speech_command ("en", "What do the colours mean?"), ==, DICTATE_SPEECH_COLOURS);
  g_assert_cmpint (dictate_offline_speech_command ("en", "colors"), ==, DICTATE_SPEECH_COLOURS);
  g_assert_cmpint (dictate_offline_speech_command ("de", "Was bedeuten die Farben?"), ==, DICTATE_SPEECH_COLOURS);
  g_assert_cmpint (dictate_offline_speech_command ("ru", "Что значат цвета?"), ==, DICTATE_SPEECH_COLOURS);
  g_assert_cmpint (dictate_offline_speech_command ("uk", "Що означають кольори?"), ==, DICTATE_SPEECH_COLOURS);
  /* a question about colours is not the band's */
  g_assert_cmpint (dictate_offline_speech_command ("en", "what colours go with navy blue"), ==, DICTATE_SPEECH_NONE);
}

/* the printf conversions of `line` in order ("sd"); "%%" is none */
static char *
conversions (const char *line)
{
  GString *got = g_string_new (NULL);

  for (const char *p = strchr (line, '%'); p; p = strchr (p + 1, '%'))
    if (p[1] == '%')
      p++;
    else
      g_string_append_c (got, p[1]);
  return g_string_free (got, FALSE);
}

/* a11y-redesign-r7 7.2, 7.3 and a11y-r8: the status lines and their arguments, the lesson's lines, and the words they
 * tell the user to say being the ones that are heard */
static void
test_status_lesson (void)
{
  static const char *const LANGS[] = { "en", "de", "es", "fr", "it", "ru", "uk" };
  static const char *const STATUS_ARGS[DICTATE_STATUS_N_LINES] = {
    [DICTATE_STATUS_TIME_BATTERY] = "sd", [DICTATE_STATUS_TIME_BATTERY_CHARGING] = "sd",
    [DICTATE_STATUS_TIME_ONLY] = "s", [DICTATE_STATUS_MESSAGES] = "d", [DICTATE_STATUS_MISSED] = "d",
    [DICTATE_STATUS_CARD] = "s", [DICTATE_STATUS_TIMER] = "s",
  };
  /* the word INTRO says to skip, and the one END and SKIPPED say to have it again, as written in the lines */
  static const char *const SKIP[] = { "skip", "überspringen", "saltar", "passer", "salta", "пропустить",
                                      "пропустити" };
  static const char *const AGAIN[] = { "lesson", "Lektion", "lección", "leçon", "lezione", "урок", "урок" };
  /* and what END and HELP_KEYS say to ask, to hear what's happening */
  static const char *const STATUS[] = { "what's happening", "was ist los", "qué pasa", "qu'est-ce qui se passe",
                                        "cosa sta succedendo", "что происходит", "що відбувається" };
  /* a11y-r8 P1-9: there is no favourites rule */
  static const char *const FAVOURITES[] = { "favour", "Favorit", "favorit", "favori", "preferit", "избранн",
                                            "обран" };
  static const struct {
    const char *language, *said;
    gboolean skip;
  } cases[] = {
    { "en", "Skip", TRUE },
    { "en", "skip the lesson", TRUE },
    { "en", "Vibe, stop the lesson.", TRUE },
    { "en", "Later.", TRUE },
    { "de", "Lektion überspringen", TRUE },
    { "de", "Später", TRUE },
    { "es", "Salta la lección", TRUE },
    { "es", "Más tarde", TRUE },
    { "fr", "Arrête la leçon", TRUE },
    { "fr", "Plus tard", TRUE },
    { "it", "Salta la lezione", TRUE },
    { "it", "Più tardi", TRUE },
    { "ru", "Пропусти урок", TRUE },
    { "ru", "Потом", TRUE },
    { "uk", "Пропусти урок", TRUE },
    { "uk", "Пізніше", TRUE },
    { "uk", "Вайб, не зараз", TRUE },
    /* "skip" in a longer request is that request */
    { "en", "skip this song", FALSE },
    { "en", "skip to the next track", FALSE },
    { "en", "remind me later to call Anna", FALSE },
    { "de", "Überspring dieses Lied", FALSE },
    { "es", "Salta esta canción", FALSE },
    { "fr", "Passe à la chanson suivante", FALSE },
    { "it", "Salta questa canzone", FALSE },
    { "ru", "Пропусти эту песню", FALSE },
    { "uk", "Пропусти цю пісню", FALSE },
    { "en", "lesson", FALSE },
    { "en", "", FALSE },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    if (dictate_offline_lesson_skip_word (cases[i].language, cases[i].said) != cases[i].skip)
      g_error ("\"%s\" (%s): skip %d, not %d", cases[i].said, cases[i].language, !cases[i].skip, cases[i].skip);
  g_assert_false (dictate_offline_lesson_skip_word ("en", NULL));
  for (guint l = 0; l < G_N_ELEMENTS (LANGS); l++)
    {
      for (guint i = 0; i < DICTATE_STATUS_N_LINES; i++)
        {
          const char *line = dictate_offline_status_line (LANGS[l], i);
          g_autofree char *args = NULL;

          if (!line || !*line)
            g_error ("%s: status line %u missing", LANGS[l], i);
          args = conversions (line);
          if (g_strcmp0 (args, STATUS_ARGS[i] ? STATUS_ARGS[i] : ""))
            g_error ("%s: status line %u has \"%s\", not \"%s\"", LANGS[l], i, args, STATUS_ARGS[i]);
        }
      for (guint i = 0; i < DICTATE_LESSON_N_LINES; i++)
        {
          const char *line = dictate_offline_lesson_line (LANGS[l], i);

          if (!line || !*line)
            g_error ("%s: lesson line %u missing", LANGS[l], i);
          if (strchr (line, '%'))
            g_error ("%s: lesson line %u has a %%", LANGS[l], i);
        }
      /* about 20 s of speech to be stopped */
      g_assert_cmpuint (g_utf8_strlen (dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_POWER_ONCE_TEXT), -1),
                        >, 250);
      g_assert_nonnull (strstr (dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_INTRO), SKIP[l]));
      g_assert_true (dictate_offline_lesson_skip_word (LANGS[l], SKIP[l]));
      g_assert_nonnull (strstr (dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_END), AGAIN[l]));
      g_assert_nonnull (strstr (dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_SKIPPED), AGAIN[l]));
      g_assert_cmpint (dictate_offline_speech_command (LANGS[l], AGAIN[l]), ==, DICTATE_SPEECH_LESSON);
      /* the card's read-back has its name and text */
      g_assert_nonnull (strstr (dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_PRACTICE_CARD),
                                dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_PRACTICE_NAME)));
      g_assert_nonnull (strstr (dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_PRACTICE_CARD),
                                dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_PRACTICE_TEXT)));
      /* a11y-r8 P2-3: INTRO comes after the mode-on line, and doesn't say its first sentence again */
      {
        g_autofree char *on = g_strdup (dictate_offline_vision_line (LANGS[l], DICTATE_VISION_ON));

        *strchr (on, '.') = '\0';
        g_assert_null (strstr (dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_INTRO), on));
      }
      /* a11y-r8 P2-17, P1-1: HELP_KEYS and END say how to ask what's happening and to have the lesson again, in the
       * words that are heard */
      g_assert_nonnull (strstr (dictate_offline_speech_line (LANGS[l], DICTATE_SPEECH_HELP_KEYS), AGAIN[l]));
      g_assert_cmpint (dictate_offline_speech_command (LANGS[l], STATUS[l]), ==, DICTATE_SPEECH_STATUS);
      {
        g_autofree char *keys = g_utf8_casefold (dictate_offline_speech_line (LANGS[l], DICTATE_SPEECH_HELP_KEYS), -1);
        g_autofree char *end = g_utf8_casefold (dictate_offline_lesson_line (LANGS[l], DICTATE_LESSON_END), -1);

        g_assert_nonnull (strstr (keys, STATUS[l]));
        g_assert_nonnull (strstr (end, STATUS[l]));
      }
      g_assert_null (strstr (dictate_offline_status_line (LANGS[l], DICTATE_STATUS_QUIET_HOURS), FAVOURITES[l]));
      /* "Home." names the place "go home" goes to */
      g_assert_cmpint (dictate_offline_speech_command (LANGS[l], dictate_offline_status_line (LANGS[l],
                                                                                             DICTATE_STATUS_HOME)),
                       ==, DICTATE_SPEECH_HOME);
    }
  /* an unknown language is English */
  g_assert_cmpstr (dictate_offline_status_line ("nl", DICTATE_STATUS_READY), ==, "Ready.");
  g_assert_cmpstr (dictate_offline_lesson_line (NULL, DICTATE_LESSON_PRACTICE_CARD), ==, "To Practice: hello. Send?");
  /* a11y-r8 P1-7: the volume key is one rocker, its top and bottom ends; P1-1: power once is the last step, and the
   * screen goes dark with it */
  for (guint i = 0; i < DICTATE_LESSON_N_LINES; i++)
    {
      const char *line = dictate_offline_lesson_line ("en", i);

      if (strstr (line, "upper") || strstr (line, "lower") || strstr (line, "two volume keys"))
        g_error ("en: lesson line %u: \"%s\"", i, line);
      if (strstr (line, "Last one") && i != DICTATE_LESSON_POWER_ONCE)
        g_error ("en: lesson line %u says last: \"%s\"", i, line);
    }
  g_assert_nonnull (strstr (dictate_offline_lesson_line ("en", DICTATE_LESSON_POWER_ONCE), "screen goes dark"));
  g_assert_nonnull (strstr (dictate_offline_lesson_line ("en", DICTATE_LESSON_POWER_ONCE_DONE), "screen off"));
  g_assert_nonnull (strstr (dictate_offline_lesson_line ("en", DICTATE_LESSON_INTRO), "power button twice"));
}

/* the help line's "In an emergency, say: call 112", as it words it in each language, is a call to 112 offline
 * (dictate_tools_run then makes it the emergency card: test-tools /tools/emergency); a11y-r6 */
static void
test_emergency_words (void)
{
  static const char *const SAID[][2] = {
    { "en", "Call 112." }, { "de", "Ruf 112 an." }, { "es", "Llama al 112." }, { "fr", "Appelle le 112." },
    { "it", "Chiama il 112." }, { "ru", "Позвони 112." }, { "uk", "Подзвони 112." },
  };

  for (guint i = 0; i < G_N_ELEMENTS (SAID); i++)
    {
      g_autofree char *arguments = NULL;
      g_autofree char *tool = dictate_offline_parse (SAID[i][0], SAID[i][1], &arguments);

      if (g_strcmp0 (tool, "propose_call") || g_strcmp0 (arguments, "{\"to\":\"112\"}"))
        g_error ("\"%s\" (%s): %s %s", SAID[i][1], SAID[i][0], tool, arguments);
    }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/offline/confirm-word", test_confirm_word);
  g_test_add_func ("/offline/parse", test_parse);
  g_test_add_func ("/offline/numbers", test_numbers);
  g_test_add_func ("/offline/replies", test_replies);
  g_test_add_func ("/offline/vision-word", test_vision_word);
  g_test_add_func ("/offline/call-command", test_call_command);
  g_test_add_func ("/offline/code-asked", test_code_asked);
  g_test_add_func ("/offline/speech-command", test_speech_command);
  g_test_add_func ("/offline/message", test_message);
  g_test_add_func ("/offline/colours", test_colours);
  g_test_add_func ("/offline/status-lesson", test_status_lesson);
  g_test_add_func ("/offline/emergency-words", test_emergency_words);
  return g_test_run ();
}
