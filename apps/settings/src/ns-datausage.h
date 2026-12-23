/* Data usage (ns-datausage.c): how much mobile data and Wi-Fi each app used in a billing cycle, as vibeos-datausage
 * counts it (vibeos.DataUsage on the system bus); an app's own days; the cycle's start and the data warning. */
#pragma once

#include "ns-ui.h"

/* Network and Internet > Data usage: mobile data's (with a modem) or Wi-Fi's first */
void ns_page_data_usage        (GtkWidget *row, gpointer data);
/* the same, on mobile data's or Wi-Fi's tab (SIMs' App data usage, Wi-Fi's Wi-Fi data usage) */
void ns_page_data_usage_mobile (GtkWidget *row, gpointer data);
void ns_page_data_usage_wifi   (GtkWidget *row, gpointer data);
/* SIMs' Data warning: the cycle's start and the warning, for mobile data */
void ns_page_data_warning      (GtkWidget *row, gpointer data);
/* a row's summary filled in with the current cycle's mobile data (or Wi-Fi without a modem), "1.20 GB used Dec 1 –
 * 31", once vibeos-datausage answers; the row is left as it is when it does not */
void ns_data_usage_summary     (GtkWidget *row);

/* the app's action "data-usage-alert" (s net, s kind, t used, t threshold), which vibeos-datausage activates when
 * the cycle's data reaches the warning: a notification in the user's language that opens Data usage */
void ns_data_usage_alert       (GApplication *app, GVariant *param);
