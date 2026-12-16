/* dictate-release: see dictate-release.h. */
#include "dictate-release.h"

#ifdef __GLIBC__
#include <malloc.h>
#endif

/* glibc's own starting value, which it would otherwise raise as large blocks are freed */
#define MMAP_THRESHOLD (128 * 1024)

void
dictate_release_prepare (void)
{
#ifdef __GLIBC__
  static gsize done;

  if (g_once_init_enter (&done))
    {
      /* set by hand, it stays: glibc no longer adjusts it (nor the trim threshold) by itself */
      mallopt (M_MMAP_THRESHOLD, MMAP_THRESHOLD);
      g_once_init_leave (&done, 1);
    }
#endif
}

void
dictate_release_memory (const char *what)
{
#ifdef __GLIBC__
  /* every arena's free pages, not only the top of the main heap's */
  malloc_trim (0);
#endif
  g_debug ("release: %s unloaded, its memory given back", what);
}
