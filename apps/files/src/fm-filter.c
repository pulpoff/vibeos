/* File type filters of a file chooser (fm-filter.h). */
#include "fm-filter.h"

typedef struct {
  FmFilterKind kind;
  char *pattern;                /* a glob is kept case-folded */
} FmFilterRule;

static void
rule_free (gpointer data)
{
  FmFilterRule *rule = data;

  g_free (rule->pattern);
  g_free (rule);
}

FmFilter *
fm_filter_new (const char *name)
{
  FmFilter *filter = g_new0 (FmFilter, 1);

  filter->name = g_strdup (name ? name : "");
  filter->rules = g_ptr_array_new_with_free_func (rule_free);
  return filter;
}

void
fm_filter_free (FmFilter *filter)
{
  if (!filter)
    return;
  g_ptr_array_unref (filter->rules);
  g_free (filter->name);
  g_free (filter);
}

void
fm_filter_add (FmFilter *filter, FmFilterKind kind, const char *pattern)
{
  FmFilterRule *rule = g_new0 (FmFilterRule, 1);

  rule->kind = kind;
  rule->pattern = kind == FM_FILTER_GLOB ? g_utf8_casefold (pattern, -1) : g_strdup (pattern);
  g_ptr_array_add (filter->rules, rule);
}

FmFilter *
fm_filter_from_variant (GVariant *variant)
{
  const char *name;
  guint kind;
  const char *pattern;
  GVariantIter *rules;
  FmFilter *filter;

  if (!variant || !g_variant_is_of_type (variant, G_VARIANT_TYPE ("(sa(us))")))
    return NULL;
  g_variant_get (variant, "(&sa(us))", &name, &rules);
  filter = fm_filter_new (name);
  while (g_variant_iter_next (rules, "(u&s)", &kind, &pattern))
    if (kind == FM_FILTER_GLOB || kind == FM_FILTER_MIME)
      fm_filter_add (filter, kind, pattern);
  g_variant_iter_free (rules);
  return filter;
}

GVariant *
fm_filter_to_variant (const FmFilter *filter)
{
  GVariantBuilder rules;

  g_variant_builder_init (&rules, G_VARIANT_TYPE ("a(us)"));
  for (guint i = 0; i < filter->rules->len; i++)
    {
      const FmFilterRule *rule = filter->rules->pdata[i];

      g_variant_builder_add (&rules, "(us)", (guint) rule->kind, rule->pattern);
    }
  return g_variant_new ("(sa(us))", filter->name, &rules);
}

gboolean
fm_filter_accepts (const FmFilter *filter, const char *name, const char *content_type)
{
  g_autofree char *folded = name ? g_utf8_casefold (name, -1) : NULL;

  if (!filter->rules->len)
    return TRUE;
  for (guint i = 0; i < filter->rules->len; i++)
    {
      const FmFilterRule *rule = filter->rules->pdata[i];

      if (rule->kind == FM_FILTER_GLOB)
        {
          if (folded && g_pattern_match_simple (rule->pattern, folded))
            return TRUE;
        }
      else if (content_type && g_content_type_is_a (content_type, rule->pattern))
        return TRUE;
    }
  return FALSE;
}
