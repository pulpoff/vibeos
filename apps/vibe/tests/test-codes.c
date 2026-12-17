/* test-codes: sign-in codes hidden from the model (dictate-codes.h) */
#include "dictate-codes.h"

#define H "say read me the code to hear it"

static void
test_hide (void)
{
  static const struct {
    const char *text, *hidden;
  } cases[] = {
    { "Your WhatsApp code: 123-456. Don't share this code with others",
      "Your WhatsApp code: [a hidden 6-digit code: " H "]. Don't share this code with others" },
    { "Telegram code 48213", "Telegram code [a hidden 5-digit code: " H "]" },
    { "G-583921 is your Google verification code.", "G-[a hidden 6-digit code: " H "] is your Google verification code." },
    { "Ваш код подтверждения: 7731", "Ваш код подтверждения: [a hidden 4-digit code: " H "]" },
    { "Tu código de WhatsApp es 902 114", "Tu código de WhatsApp es [a hidden 6-digit code: " H "]" },
    { "Your PIN is 0042", "Your PIN is [a hidden 4-digit code: " H "]" },
    /* no code word: as it is */
    { "Meet at 1930 by the station", "Meet at 1930 by the station" },
    { "Shopping list: 2 eggs", "Shopping list: 2 eggs" },
    /* a code word, and digits that are no code: too short, too long, inside a word */
    { "Code 12 is not one, nor 123456789, nor AB1234", "Code 12 is not one, nor 123456789, nor AB1234" },
    /* a phone number's shape is never a code (arch-a11y-b4 P2-c) */
    { "Confirm your number +1 555 123 4567", "Confirm your number +1 555 123 4567" },
    { "Verification: call (555) 123-4567, code 8812",
      "Verification: call (555) 123-4567, code [a hidden 4-digit code: " H "]" },
    /* a code, then a date: the code hidden (arch-a11y-b5 P2-f), and the year with it (more, never less) */
    { "Kod 482913 16.12.2026", "Kod [a hidden 6-digit code: " H "] 16.12.[a hidden 4-digit code: " H "]" },
    { "Bestätigungscode für +49 151 2345 6789: 4410",
      "Bestätigungscode für +49 151 2345 6789: [a hidden 4-digit code: " H "]" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *got = dictate_codes_hide (cases[i].text);

      g_assert_cmpstr (got, ==, cases[i].hidden);
    }
  g_assert_null (dictate_codes_hide (NULL));
}

/* a screen, element by element: the code word in the one before it counts, one further away does not */
static void
test_near (void)
{
  g_autofree char *code = dictate_codes_hide_near ("[2] text \"583921\"", "[1] text \"Your code\"");
  g_autofree char *year = dictate_codes_hide_near ("[5] text \"Since 2019\"", "[4] text \"Order 30418\"");
  g_autofree char *own = dictate_codes_hide_near ("[3] text \"Order 30418\"", "[2] button \"Confirm order\"");

  g_assert_cmpstr (code, ==, "[2] text \"[a hidden 6-digit code: " H "]\"");
  g_assert_cmpstr (year, ==, "[5] text \"Since 2019\"");
  /* next to "Confirm": more hidden than must be, never less */
  g_assert_cmpstr (own, ==, "[3] text \"Order [a hidden 5-digit code: " H "]\"");
}

static void
test_find (void)
{
  g_autofree char *dash = dictate_codes_find ("Your WhatsApp code: 123-456. Don't share it");
  g_autofree char *plain = dictate_codes_find ("Telegram code 48213, or 99999");
  g_autofree char *none = dictate_codes_find ("Meet at 1930");
  g_autofree char *short_ = dictate_codes_find ("Code 12");

  g_assert_cmpstr (dash, ==, "123456");
  g_assert_cmpstr (plain, ==, "48213");
  g_assert_null (none);
  g_assert_null (short_);
  {
    g_autofree char *after_phone = dictate_codes_find ("Your code, from +1 555 123 4567: 7781");

    g_assert_cmpstr (after_phone, ==, "7781");
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/codes/hide", test_hide);
  g_test_add_func ("/codes/find", test_find);
  g_test_add_func ("/codes/near", test_near);
  return g_test_run ();
}
