/* InfoPager: pages side by side, one at a time as wide as the pager, that a finger swipes between (Android's
 * ViewPager), as Info's tabs do. It is a sideways SpongyScrollView that snaps to whole pages; a page that scrolls
 * up and down (a SpongyScrollView of its own) takes the vertical drags, the pager the sideways ones.
 *
 * "position" (double) is where it is, in pages: 0 on the first, 1.5 halfway from the second to the third. It changes
 * as a finger drags, as a fling settles and on info_pager_set_page, which slides there. The pager stays on its page
 * when it is resized (a phone turned, a window on a tablet resized). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define INFO_TYPE_PAGER (info_pager_get_type ())
G_DECLARE_FINAL_TYPE (InfoPager, info_pager, INFO, PAGER, GtkWidget)

GtkWidget *info_pager_new          (void);
void       info_pager_append       (InfoPager *self, GtkWidget *page);
double     info_pager_get_position (InfoPager *self);
/* slides to page `index` (jumps there when `animate` is FALSE or the pager is not on screen) */
void       info_pager_set_page     (InfoPager *self, int index, gboolean animate);
int        info_pager_get_n_pages  (InfoPager *self);

G_END_DECLS
