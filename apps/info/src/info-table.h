/* InfoTable: what one tab shows, as rows, made afresh at every refresh by the tab's reader (info-tabs.h).
 *
 * A row has an id (stable from one refresh to the next: "cpu.3.clock"), a label in the user's language and a value
 * already formatted ("1300 MHz"). The page keeps its widgets and changes only the values while the rows stay the same
 * (info_table_same_shape); a row that comes or goes (a CPU taken offline, a sensor unplugged) makes it lay the page
 * out again. The text report is the tables of every tab written out (info_table_write). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  INFO_ITEM_ROW,      /* a label and its value, on one row (the value under the label when it is long) */
  INFO_ITEM_SUB,      /* the same, indented under the row before it (CPU 0, CPU 1 under Clock speed) */
  INFO_ITEM_GROUP,    /* a heading over the rows after it; the label may be NULL for a new card without one */
  INFO_ITEM_HERO,     /* the big line at a tab's top: the label large, the value under it (the SoC and its clock) */
  INFO_ITEM_TWO_LINE, /* a name over a line of values (a sensor's axes) */
  INFO_ITEM_NOTE,     /* a line of text on its own (No battery) */
} InfoItemKind;

typedef struct {
  InfoItemKind kind;
  char        *id;
  char        *label;
  char        *value;   /* never NULL for a row: "Not available" */
} InfoItem;

typedef struct _InfoTable InfoTable;

InfoTable      *info_table_new        (void);
void            info_table_free       (InfoTable *table);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (InfoTable, info_table_free)

/* the value is copied; NULL says "Not available" */
void            info_table_add        (InfoTable *table, InfoItemKind kind, const char *id, const char *label,
                                       const char *value);
/* the same, taking `value` */
void            info_table_take       (InfoTable *table, InfoItemKind kind, const char *id, const char *label,
                                       char *value);
void            info_table_group      (InfoTable *table, const char *id, const char *title);

guint           info_table_size       (InfoTable *table);
const InfoItem *info_table_item       (InfoTable *table, guint index);
const InfoItem *info_table_find       (InfoTable *table, const char *id);
/* the same rows, in the same order, of the same kinds and labels: only values differ */
gboolean        info_table_same_shape (InfoTable *a, InfoTable *b);
/* the rows as text: "Label: value" lines, a group's title on a line of its own, values of several lines indented */
void            info_table_write      (InfoTable *table, GString *out);

/* "Not available", in the user's language */
const char     *info_not_available    (void);

G_END_DECLS
