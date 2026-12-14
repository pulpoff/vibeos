/* FmFilter: a file type filter of a file chooser ("Images": *.png, *.jpg, image/png ...), as the portal passes them
 * (a(sa(us)): a name and rules, each a glob (0) or a MIME type (1)). No GTK: the tests link it alone. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum {
  FM_FILTER_GLOB = 0,
  FM_FILTER_MIME = 1,
} FmFilterKind;

typedef struct {
  char *name;
  GPtrArray *rules;             /* FmFilterRule; none: every file is accepted */
} FmFilter;

FmFilter  *fm_filter_new          (const char *name);
void       fm_filter_free         (FmFilter *filter);
void       fm_filter_add          (FmFilter *filter, FmFilterKind kind, const char *pattern);
/* from the portal's (sa(us)); NULL when @variant is of another type */
FmFilter  *fm_filter_from_variant (GVariant *variant);
/* the same, as the portal gets it back */
GVariant  *fm_filter_to_variant   (const FmFilter *filter);
/* a file of this name and content type (NULL when unknown) passes. A glob matches the name without regard to case
 * ("*.png" takes "A.PNG"), a MIME type takes the type and what it is a kind of. */
gboolean   fm_filter_accepts      (const FmFilter *filter, const char *name, const char *content_type);

G_END_DECLS
