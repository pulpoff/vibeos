/* Show notes: HTML as Pango markup (checked as well-formed markup, as GtkLabel parses it): links kept (http, https
 * and mailto only), scripts and pictures dropped, emphasis kept, paragraphs and lists on their own lines, entities
 * decoded, times made links that seek with the right milliseconds (and not inside a link, nor "10:30am"), addresses
 * in the text made links; text without tags keeping its lines; and the text alone for summaries. */
#include <string.h>

#include "pod-parse.h"

/* well-formed as Pango markup's XML: the tags open and close in order and the text is escaped */
static void
assert_markup (const char *markup)
{
  g_autofree char *wrapped = g_strconcat ("<markup>", markup, "</markup>", NULL);
  static const GMarkupParser parser = { 0 };
  g_autoptr (GMarkupParseContext) context = g_markup_parse_context_new (&parser, 0, NULL, NULL);
  g_autoptr (GError) error = NULL;

  g_markup_parse_context_parse (context, wrapped, -1, &error);
  if (!error)
    g_markup_parse_context_end_parse (context, &error);
  if (error)
    g_printerr ("not markup: %s\n%s\n", error->message, markup);
  g_assert_no_error (error);
}

static char *
markup (const char *html, gboolean times)
{
  char *result = pod_html_to_markup (html, times);

  g_assert_nonnull (result);
  assert_markup (result);
  return result;
}

static void
test_links (void)
{
  g_autofree char *a = markup ("<p>See <a href=\"https://example.com/a?b=1&amp;c=2\">our <b>site</b></a>.</p>"
                               "<p><a href=\"javascript:alert(1)\">bad link</a> and "
                               "<a href=\"mailto:hi@example.com\">mail</a> and <a href=\"/relative\">rel</a></p>",
                               FALSE);

  g_assert_nonnull (strstr (a, "<a href=\"https://example.com/a?b=1&amp;c=2\">our <b>site</b></a>"));
  g_assert_null (strstr (a, "javascript"));
  g_assert_nonnull (strstr (a, "bad link"));
  g_assert_nonnull (strstr (a, "<a href=\"mailto:hi@example.com\">mail</a>"));
  g_assert_null (strstr (a, "/relative"));
  g_assert_nonnull (strstr (a, " rel"));
}

static void
test_dropped (void)
{
  g_autofree char *a = markup ("<div><script>var x = \"<b>\";</script><style>p { color: red }</style>"
                               "<img src=\"x.png\" alt=\"picture\">Kept <i>text</i> <u>under</u> <s>gone</s> "
                               "<span style=\"x\">span</span><iframe src=\"https://example.com\">frame</iframe></div>",
                               FALSE);

  g_assert_cmpstr (a, ==, "Kept <i>text</i> <u>under</u> <s>gone</s> span");
}

static void
test_entities (void)
{
  g_autofree char *a = markup ("<p>Fish &amp; chips &lt;3 &quot;quoted&quot; &eacute;t&eacute; &#8364;5 &nbsp;x</p>",
                               FALSE);
  g_autofree char *b = markup ("Tom &amp; Jerry < 3 > 2", FALSE);

  g_assert_cmpstr (a, ==, "Fish &amp; chips &lt;3 &quot;quoted&quot; été €5 \xc2\xa0x");
  g_assert_cmpstr (b, ==, "Tom &amp; Jerry &lt; 3 &gt; 2");
}

static void
test_structure (void)
{
  g_autofree char *a = markup ("<h2>Topics</h2><ul><li>One</li><li>Two <b>bold</b></li></ul>"
                               "<p>First paragraph<br>second line</p><p>Next   paragraph\n with   spaces</p>",
                               FALSE);
  g_autofree char *b = markup ("Plain text line one\nline two\n\n\n\nNew paragraph   here", FALSE);

  g_assert_cmpstr (a, ==, "<b>Topics</b>\n\n• One\n• Two <b>bold</b>\n\nFirst paragraph\nsecond line\n\n"
                          "Next paragraph with spaces");
  g_assert_cmpstr (b, ==, "Plain text line one\nline two\n\nNew paragraph here");
}

static void
test_times (void)
{
  g_autofree char *a = markup ("<p>Intro (00:00), the main part at 12:34 and the end at 1:02:03.</p>"
                               "<p>Not 10:30am, not 2:1, not 99:99, and <a href=\"https://example.com/\">12:00</a>"
                               " in a link.</p><p>Also 3:05:09</p>", TRUE);
  g_autofree char *b = markup ("<p>Times stay text at 12:34.</p>", FALSE);

  g_assert_nonnull (strstr (a, "(<a href=\"pod-seek:0\">00:00</a>)"));
  g_assert_nonnull (strstr (a, "<a href=\"pod-seek:754000\">12:34</a>"));
  g_assert_nonnull (strstr (a, "<a href=\"pod-seek:3723000\">1:02:03</a>"));
  g_assert_nonnull (strstr (a, "<a href=\"pod-seek:11109000\">3:05:09</a>"));
  g_assert_nonnull (strstr (a, "Not 10:30am, not 2:1, not 99:99"));
  g_assert_nonnull (strstr (a, "<a href=\"https://example.com/\">12:00</a>"));
  g_assert_null (strstr (a, "pod-seek:43200000"));
  g_assert_null (strstr (b, "pod-seek"));
}

static void
test_autolink (void)
{
  g_autofree char *a = markup ("More at https://example.com/page?x=1&y=2. And (http://example.org/b).", FALSE);
  g_autofree char *b = markup ("<p>Visit https://example.net/c, then 4:20</p>", TRUE);

  g_assert_nonnull (strstr (a, "<a href=\"https://example.com/page?x=1&amp;y=2\">"
                               "https://example.com/page?x=1&amp;y=2</a>."));
  g_assert_nonnull (strstr (a, "(<a href=\"http://example.org/b\">http://example.org/b</a>)."));
  g_assert_nonnull (strstr (b, "<a href=\"https://example.net/c\">https://example.net/c</a>, then "
                               "<a href=\"pod-seek:260000\">4:20</a>"));
}

static void
test_awkward (void)
{
  g_autofree char *a = markup ("<b>unclosed <i>nested</b> text</p></div><p>", FALSE);
  g_autofree char *b = markup ("", TRUE);
  g_autofree char *c = markup (NULL, TRUE);
  g_autofree char *d = markup ("<pre>  keep\n    these  spaces</pre><a href=\"https://example.com/x.png\"><img "
                               "src=\"x.png\"></a>", FALSE);
  g_autofree char *e = markup ("bad \xff utf-8 <b>bold</b>", FALSE);

  g_assert_nonnull (strstr (a, "unclosed"));
  g_assert_nonnull (strstr (a, "text"));
  g_assert_cmpstr (b, ==, "");
  g_assert_cmpstr (c, ==, "");
  g_assert_nonnull (strstr (d, "<tt>  keep\n    these  spaces</tt>"));
  /* a link around a picture alone: its address as its text */
  g_assert_nonnull (strstr (d, "<a href=\"https://example.com/x.png\">https://example.com/x.png</a>"));
  g_assert_nonnull (strstr (e, "<b>bold</b>"));
}

static void
test_text (void)
{
  g_autofree char *a = pod_html_to_text ("<p>Hello &amp; <b>welcome</b>.</p><p>Second   one<br>line</p>"
                                         "<script>nothing</script><ul><li>a</li><li>b</li></ul>");
  g_autofree char *b = pod_html_to_text ("Just text, 12:34 & 3 < 4");

  g_assert_cmpstr (a, ==, "Hello & welcome.\nSecond one\nline\na\nb");
  g_assert_cmpstr (b, ==, "Just text, 12:34 & 3 < 4");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/html/links", test_links);
  g_test_add_func ("/html/dropped", test_dropped);
  g_test_add_func ("/html/entities", test_entities);
  g_test_add_func ("/html/structure", test_structure);
  g_test_add_func ("/html/times", test_times);
  g_test_add_func ("/html/autolink", test_autolink);
  g_test_add_func ("/html/awkward", test_awkward);
  g_test_add_func ("/html/text", test_text);
  return g_test_run ();
}
