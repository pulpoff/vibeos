/* dictate-android-screen: Android's screen as text, and which of its buttons are the user's to tap
 * (dictate-android.h). No D-Bus and no sockets here: tests/test-android.c runs it on dumps. */
#include "dictate-android.h"

#include <stdio.h>
#include <string.h>

#define ELEMENTS_MAX 90
#define LABEL_MAX    100        /* characters */
/* a button's label longer than this is a row's content, whose words say nothing about what a tap does */
#define ACTION_LABEL_MAX 40

static void
element_free (gpointer data)
{
  DictateAndroidElement *e = data;

  g_free (e->label);
  g_free (e->value);
  g_free (e->id);
  g_free (e);
}

void
dictate_android_screen_free (DictateAndroidScreen *screen)
{
  if (!screen)
    return;
  g_free (screen->package);
  g_ptr_array_unref (screen->elements);
  g_free (screen);
}

/* one line, no longer than LABEL_MAX */
static char *
clean (const char *text)
{
  GString *out = g_string_new (NULL);
  gboolean space = FALSE;
  guint n = 0;

  for (const char *p = text ? text : ""; *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      /* also what draws nothing: direction marks and the private glyphs of icon fonts */
      if (g_unichar_isspace (c) || g_unichar_iscntrl (c))
        {
          space = out->len > 0;
          continue;
        }
      if (g_unichar_type (c) == G_UNICODE_FORMAT || g_unichar_type (c) == G_UNICODE_PRIVATE_USE)
        continue;
      if (n >= LABEL_MAX)
        {
          g_string_append (out, "…");
          break;
        }
      if (space)
        g_string_append_c (out, ' '), n++;
      space = FALSE;
      g_string_append_unichar (out, c == '"' ? '\'' : c);
      n++;
    }
  return g_string_free (out, FALSE);
}

/* ---------------- uiautomator's XML ---------------- */

typedef struct {
  DictateAndroidElement *element;       /* the element this node is, when it takes a tap; NULL otherwise */
  gboolean absorbs;                     /* it has no label of its own: the texts inside it are its label */
  GString *inner;
} Level;

typedef struct {
  DictateAndroidScreen *screen;
  GPtrArray *stack;                     /* Level */
  gboolean hierarchy;
} Parse;

static void
level_free (gpointer data)
{
  Level *level = data;

  if (level->inner)
    g_string_free (level->inner, TRUE);
  g_free (level);
}

static const char *
attribute (const char **names, const char **values, const char *name)
{
  for (guint i = 0; names[i]; i++)
    if (!strcmp (names[i], name))
      return values[i];
  return "";
}

static void
start_element (GMarkupParseContext *context, const char *tag, const char **names, const char **values,
               gpointer data, GError **error)
{
  Parse *parse = data;
  DictateAndroidScreen *screen = parse->screen;
  const char *text, *desc, *class, *id;
  gboolean editable, checkable, actionable, visible, large;
  g_autofree char *label = NULL;
  int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
  Level *level;

  if (!strcmp (tag, "hierarchy"))
    {
      parse->hierarchy = TRUE;
      return;
    }
  if (strcmp (tag, "node") != 0)
    return;
  level = g_new0 (Level, 1);
  g_ptr_array_add (parse->stack, level);

  text = attribute (names, values, "text");
  desc = attribute (names, values, "content-desc");
  class = attribute (names, values, "class");
  id = attribute (names, values, "resource-id");
  if (sscanf (attribute (names, values, "bounds"), "[%d,%d][%d,%d]", &x1, &y1, &x2, &y2) != 4)
    return;
  if (!screen->package)
    screen->package = g_strdup (attribute (names, values, "package"));
  if (parse->stack->len == 1)
    {
      screen->width = MAX (screen->width, x2);
      screen->height = MAX (screen->height, y2);
    }
  visible = x2 > x1 && y2 > y1 && x2 > 0 && y2 > 0;
  if (!visible || screen->elements->len >= ELEMENTS_MAX)
    return;
  editable = g_str_has_suffix (class, "EditText") || strstr (class, "AutoCompleteTextView") != NULL;
  checkable = !strcmp (attribute (names, values, "checkable"), "true");
  actionable = editable || checkable || !strcmp (attribute (names, values, "clickable"), "true");
  large = (gint64) (x2 - x1) * (y2 - y1) * 2 > (gint64) screen->width * screen->height;
  label = clean (*text && !editable ? text : desc);

  if (actionable)
    {
      DictateAndroidElement *e;
      const char *name = strstr (id, ":id/");

      /* a whole screen, or a list, that takes taps is not a button: what is inside it is read on its own */
      if (!editable && !checkable && !*label
          && (large || !strcmp (attribute (names, values, "scrollable"), "true")))
        return;
      e = g_new0 (DictateAndroidElement, 1);
      e->kind = editable ? DICTATE_ANDROID_FIELD : checkable ? DICTATE_ANDROID_SWITCH : DICTATE_ANDROID_BUTTON;
      if (editable)
        {
          e->label = clean (*desc ? desc : attribute (names, values, "hint"));
          e->value = clean (text);
        }
      else
        e->label = g_steal_pointer (&label);
      e->id = g_strdup (name ? name + 4 : "");
      e->checked = !strcmp (attribute (names, values, "checked"), "true");
      e->password = !strcmp (attribute (names, values, "password"), "true");
      e->x = (x1 + x2) / 2;
      e->y = (y1 + y2) / 2;
      g_ptr_array_add (screen->elements, e);
      level->element = e;
      level->absorbs = !editable && !large && !*e->label;
      return;
    }

  if (!label || !*label)
    label = clean (*text ? text : desc);
  if (!*label)
    return;
  /* inside a button without words of its own, they are the button's */
  for (int i = (int) parse->stack->len - 2; i >= 0; i--)
    {
      Level *outer = g_ptr_array_index (parse->stack, i);

      if (!outer->element)
        continue;
      if (!outer->absorbs)
        break;
      if (!outer->inner)
        outer->inner = g_string_new (NULL);
      if (outer->inner->len < LABEL_MAX * 4)
        g_string_append_printf (outer->inner, "%s%s", outer->inner->len ? ", " : "", label);
      return;
    }
  {
    DictateAndroidElement *e;
    const DictateAndroidElement *before
      = screen->elements->len ? g_ptr_array_index (screen->elements, screen->elements->len - 1) : NULL;

    /* a button's caption, drawn next to it, says nothing more */
    if (before && !strcmp (before->label, label))
      return;
    e = g_new0 (DictateAndroidElement, 1);
    e->kind = DICTATE_ANDROID_TEXT;
    e->label = g_steal_pointer (&label);
    e->id = g_strdup ("");
    e->x = (x1 + x2) / 2;
    e->y = (y1 + y2) / 2;
    g_ptr_array_add (screen->elements, e);
  }
}

static void
end_element (GMarkupParseContext *context, const char *tag, gpointer data, GError **error)
{
  Parse *parse = data;
  Level *level;

  if (strcmp (tag, "node") != 0 || !parse->stack->len)
    return;
  level = g_ptr_array_index (parse->stack, parse->stack->len - 1);
  if (level->element && level->inner)
    {
      g_free (level->element->label);
      level->element->label = clean (level->inner->str);
    }
  g_ptr_array_remove_index (parse->stack, parse->stack->len - 1);
}

DictateAndroidScreen *
dictate_android_parse (const char *xml, GError **error)
{
  static const GMarkupParser parser = { start_element, end_element, NULL, NULL, NULL };
  g_autoptr (DictateAndroidScreen) screen = g_new0 (DictateAndroidScreen, 1);
  g_autoptr (GPtrArray) stack = g_ptr_array_new_with_free_func (level_free);
  g_autoptr (GMarkupParseContext) context = NULL;
  const char *start = strstr (xml, "<hierarchy"), *end;
  Parse parse = { screen, stack, FALSE };

  screen->elements = g_ptr_array_new_with_free_func (element_free);
  /* the XML declaration before it, and what uiautomator may say after it, are left out */
  end = start ? g_strrstr (start, "</hierarchy>") : NULL;
  if (!end)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "not a screen dump");
      return NULL;
    }
  context = g_markup_parse_context_new (&parser, 0, &parse, NULL);
  if (!g_markup_parse_context_parse (context, start, end + strlen ("</hierarchy>") - start, error)
      || !g_markup_parse_context_end_parse (context, error))
    return NULL;
  if (!screen->package)
    screen->package = g_strdup ("");
  return g_steal_pointer (&screen);
}

char *
dictate_android_describe (const DictateAndroidScreen *screen)
{
  GString *out = g_string_new (NULL);

  for (guint i = 0; i < screen->elements->len; i++)
    {
      const DictateAndroidElement *e = g_ptr_array_index (screen->elements, i);

      g_string_append_printf (out, "[%u] ", i + 1);
      switch (e->kind)
        {
        case DICTATE_ANDROID_TEXT:
          g_string_append_printf (out, "text \"%s\"", e->label);
          break;
        case DICTATE_ANDROID_FIELD:
          if (e->password)
            g_string_append (out, "password field (only the user types into it)");
          else
            {
              /* an empty field's grey hint comes as its text, so it "shows" it rather than holding it */
              g_string_append (out, "text field");
              if (*e->label || *e->id)
                g_string_append_printf (out, " \"%s\"", *e->label ? e->label : e->id);
              if (*e->value)
                g_string_append_printf (out, ", shows \"%s\"", e->value);
              else
                g_string_append (out, ", empty");
            }
          break;
        case DICTATE_ANDROID_SWITCH:
          g_string_append_printf (out, "switch \"%s\", %s", *e->label ? e->label : e->id, e->checked ? "on" : "off");
          break;
        case DICTATE_ANDROID_BUTTON:
          if (*e->label)
            g_string_append_printf (out, "button \"%s\"", e->label);
          else if (*e->id)
            g_string_append_printf (out, "button without words (named \"%s\")", e->id);
          else
            g_string_append (out, "button without words");
          break;
        }
      g_string_append_c (out, '\n');
    }
  if (!screen->elements->len)
    g_string_append (out, "(nothing that can be read: a picture, a map, or a screen still loading)\n");
  return g_string_free (out, FALSE);
}

/* ---------------- what only the user taps ---------------- */

/* words on a button that sends, orders, pays, deletes, calls or agrees to something, in the languages Vibe speaks */
static const char *const ACTION_WORDS[] = {
  /* en */
  "send", "pay", "buy", "purchase", "order", "book", "request", "reserve", "confirm", "checkout", "subscribe",
  "transfer", "donate", "withdraw", "delete", "remove", "erase", "reset", "format", "uninstall", "install", "block",
  "unfriend", "post", "publish", "share", "call", "dial", "accept", "agree", "submit", "authorize", "approve",
  "sign in", "log in", "login", "sign up", "signup", "register", "verify",
  /* de */
  "senden", "absenden", "abschicken", "bezahlen", "zahlen", "kaufen", "bestellen", "buchen", "anfordern",
  "reservieren", "bestätigen", "abonnieren", "überweisen", "spenden", "löschen", "entfernen", "zurücksetzen",
  "deinstallieren", "installieren", "blockieren", "posten", "veröffentlichen", "teilen", "anrufen", "annehmen",
  "zustimmen", "akzeptieren", "anmelden", "einloggen", "registrieren",
  /* es, fr, it, nl */
  "enviar", "pagar", "comprar", "pedir", "reservar", "confirmar", "eliminar", "borrar", "llamar", "aceptar",
  "envoyer", "payer", "acheter", "commander", "réserver", "confirmer", "supprimer", "appeler", "accepter",
  "invia", "inviare", "paga", "acquista", "ordina", "prenota", "conferma", "elimina", "chiama", "accetta",
  "verzenden", "versturen", "betalen", "kopen", "bestel", "boeken", "bevestigen", "verwijderen", "bellen",
  /* ru, uk */
  "отправить", "оплатить", "купить", "заказать", "забронировать", "подтвердить", "удалить", "позвонить", "принять",
  "надіслати", "відправити", "сплатити", "оплатити", "купити", "замовити", "забронювати", "підтвердити",
  "видалити", "подзвонити", "прийняти",
  NULL
};

/* the words of a label or of an id's name ("send_button", "btnSend"), folded, between spaces */
static char *
words_of (const char *text)
{
  GString *out = g_string_new (" ");
  gboolean lower = FALSE;

  for (const char *p = text; *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (!g_unichar_isalpha (c))
        {
          if (out->str[out->len - 1] != ' ')
            g_string_append_c (out, ' ');
          lower = FALSE;
          continue;
        }
      if (lower && g_unichar_isupper (c))
        g_string_append_c (out, ' ');
      lower = g_unichar_islower (c);
      g_string_append_unichar (out, g_unichar_tolower (c));
    }
  if (out->str[out->len - 1] != ' ')
    g_string_append_c (out, ' ');
  return g_string_free (out, FALSE);
}

static gboolean
says_action (const char *text)
{
  g_autofree char *words = words_of (text);

  for (guint i = 0; ACTION_WORDS[i]; i++)
    {
      g_autofree char *word = g_strconcat (" ", ACTION_WORDS[i], " ", NULL);

      if (strstr (words, word))
        return TRUE;
    }
  return FALSE;
}

gboolean
dictate_android_needs_tap (const DictateAndroidElement *element, gboolean typed)
{
  /* a tap on a field only puts the cursor there */
  if (element->kind == DICTATE_ANDROID_FIELD)
    return FALSE;
  if (g_utf8_strlen (element->label, -1) <= ACTION_LABEL_MAX && says_action (element->label))
    return TRUE;
  if (element->kind != DICTATE_ANDROID_TEXT && says_action (element->id))
    return TRUE;
  return typed && element->kind == DICTATE_ANDROID_BUTTON && !*element->label;
}
