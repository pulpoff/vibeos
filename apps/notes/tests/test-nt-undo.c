/* The editor's undo and redo: typing bursts, steps of their own, and no redo after a change. */
#include "nt-undo.h"

static void
test_undo (void)
{
  NtUndo *u = nt_undo_new ("");
  gint64 t = 1000000;

  g_assert_false (nt_undo_can_undo (u));
  /* one burst of typing in the text is one step */
  nt_undo_push (u, "h", 1, t);
  nt_undo_push (u, "he", 1, t + 100000);
  nt_undo_push (u, "hel", 1, t + 200000);
  /* a pause starts another */
  nt_undo_push (u, "hello", 1, t + 5000000);
  /* the title: another field */
  nt_undo_push (u, "hello|T", 2, t + 5100000);
  /* the same state is no step */
  nt_undo_push (u, "hello|T", 2, t + 5200000);
  /* a check: a step of its own, even right after another */
  nt_undo_push (u, "hello|T|x", 0, t + 5300000);
  nt_undo_push (u, "hello|T|xy", 0, t + 5300001);

  g_assert_cmpstr (nt_undo_undo (u), ==, "hello|T|x");
  g_assert_cmpstr (nt_undo_undo (u), ==, "hello|T");
  g_assert_cmpstr (nt_undo_undo (u), ==, "hello");
  g_assert_cmpstr (nt_undo_undo (u), ==, "hel");
  g_assert_cmpstr (nt_undo_undo (u), ==, "");
  g_assert_null (nt_undo_undo (u));
  g_assert_true (nt_undo_can_redo (u));
  g_assert_cmpstr (nt_undo_redo (u), ==, "hel");
  g_assert_cmpstr (nt_undo_redo (u), ==, "hello");
  g_assert_cmpstr (nt_undo_current (u), ==, "hello");
  /* typing after undo: the undone steps are gone, and it does not join the step it went back to */
  nt_undo_push (u, "hello!", 1, t + 5400000);
  g_assert_false (nt_undo_can_redo (u));
  g_assert_cmpstr (nt_undo_undo (u), ==, "hello");
  nt_undo_free (u);

  /* at most NT_UNDO_MAX steps back */
  u = nt_undo_new ("start");
  for (int i = 0; i < NT_UNDO_MAX + 50; i++)
    {
      g_autofree char *s = g_strdup_printf ("%d", i);

      nt_undo_push (u, s, 0, t + i);
    }
  {
    int n = 0;

    while (nt_undo_undo (u))
      n++;
    g_assert_cmpint (n, ==, NT_UNDO_MAX);
  }
  nt_undo_free (u);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/undo/steps", test_undo);
  return g_test_run ();
}
