/* Undo and redo (nt-undo.h). */
#include "nt-undo.h"

struct _NtUndo {
  GPtrArray *states;    /* char *: the first is the content at the start */
  guint      at;        /* the current state's index */
  guint      group;     /* the last push's group */
  gint64     when;      /* and its time */
};

NtUndo *
nt_undo_new (const char *state)
{
  NtUndo *undo = g_new0 (NtUndo, 1);

  undo->states = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (undo->states, g_strdup (state ? state : ""));
  return undo;
}

void
nt_undo_free (NtUndo *undo)
{
  if (!undo)
    return;
  g_ptr_array_unref (undo->states);
  g_free (undo);
}

void
nt_undo_push (NtUndo *undo, const char *state, guint group, gint64 now)
{
  gboolean join;

  if (!g_strcmp0 (state, undo->states->pdata[undo->at]))
    return;
  /* a change after undoing: what was undone cannot be redone */
  join = group && group == undo->group && now - undo->when < NT_UNDO_PAUSE && undo->at == undo->states->len - 1
         && undo->at > 0;
  if (undo->at + 1 < undo->states->len)
    g_ptr_array_set_size (undo->states, undo->at + 1);
  if (join)
    {
      g_free (undo->states->pdata[undo->at]);
      undo->states->pdata[undo->at] = g_strdup (state);
    }
  else
    {
      g_ptr_array_add (undo->states, g_strdup (state));
      if (undo->states->len > NT_UNDO_MAX + 1)
        g_ptr_array_remove_index (undo->states, 0);
      undo->at = undo->states->len - 1;
    }
  undo->group = group;
  undo->when = now;
}

const char *
nt_undo_undo (NtUndo *undo)
{
  if (undo->at == 0)
    return NULL;
  undo->at--;
  undo->group = 0;
  return undo->states->pdata[undo->at];
}

const char *
nt_undo_redo (NtUndo *undo)
{
  if (undo->at + 1 >= undo->states->len)
    return NULL;
  undo->at++;
  undo->group = 0;
  return undo->states->pdata[undo->at];
}

gboolean
nt_undo_can_undo (NtUndo *undo)
{
  return undo->at > 0;
}

gboolean
nt_undo_can_redo (NtUndo *undo)
{
  return undo->at + 1 < undo->states->len;
}

const char *
nt_undo_current (NtUndo *undo)
{
  return undo->states->pdata[undo->at];
}
