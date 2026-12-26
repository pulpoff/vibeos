/* libvibeos: the building blocks of the phone's own apps: Material 3 widgets on GTK 4, with their motion.
 *
 *   vibeos-style.h        the palette, the font and stylesheet, the window with its overlay (vibeos_init first)
 *   vibeos-anim.h         one value animated on the frame clock
 *   vibeos-ripple.h       the touch ripple, for widgets that draw their own
 *   vibeos-pressable.h    a tappable child with a ripple: rows, text and icon buttons, FABs
 *   vibeos-switch.h       the Material 3 switch with thumb icons
 *   vibeos-nav-bar.h      the bottom navigation bar
 *   vibeos-snackbar.h     the snackbar
 *   vibeos-dialog.h       the alert dialog, inside the window
 *   vibeos-time-picker.h  the clock-face time picker and its dialog
 *   vibeos-locale.h       dates and times in the user's language, the 12/24-hour setting, locales' names, the
 *                         session's language changed at once
 *   vibeos-location.h     Location's switch, the system's offer to turn it on, and its going on followed
 *   vibeos-clamp.h        a column no wider than a maximum, centred (a page's content on a tablet)
 *   vibeos-fit-label.h    a label drawn smaller where its words do not fit, before any breaks
 *
 * Sizes are dp: on the phone (scale 3) one GTK pixel is one dp.
 *
 * LGPL-2.1-or-later (COPYING): apps under any license, closed ones included, may use libvibeos and ship it in their
 * own bundle.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#pragma once

#include "vibeos-style.h"
#include "vibeos-anim.h"
#include "vibeos-ripple.h"
#include "vibeos-pressable.h"
#include "vibeos-switch.h"
#include "vibeos-nav-bar.h"
#include "vibeos-snackbar.h"
#include "vibeos-dialog.h"
#include "vibeos-time-picker.h"
#include "vibeos-locale.h"
#include "vibeos-location.h"
#include "vibeos-restart.h"
#include "vibeos-layout.h"
#include "vibeos-page-stack.h"
#include "vibeos-nav-rail.h"
#include "vibeos-list-detail.h"
#include "vibeos-fab-column.h"
#include "vibeos-list-row.h"
#include "vibeos-clamp.h"
#include "vibeos-fit-label.h"
#include "vibeos-card-list.h"
#include "vibeos-top-bar.h"
#include "vibeos-search.h"
#include "vibeos-settings-page.h"
#include "vibeos-window-mode.h"
#include "vibeos-app-icon.h"

/* The layouts, for phones and tablets:
 *
 *   vibeos-layout.h       what the window is on: a phone or a tablet, and how wide it is
 *   vibeos-page-stack.h   pages pushed and popped, with their transitions
 *   vibeos-nav-rail.h     the navigation rail, the nav bar's place on a tablet
 *   vibeos-list-detail.h  a list and the page an item opens: side by side on a tablet, one at a time on a phone
 *   vibeos-fab-column.h   the floating action buttons, in a column beside the content or a row under it
 *   vibeos-list-row.h     a settings-style row on its card
 *   vibeos-card-list.h    rows on cards, in groups
 *   vibeos-top-bar.h      the top app bar: small, large and in selection mode
 *   vibeos-search.h       the search bar and the search view it opens
 *   vibeos-settings-page.h an app's settings as VibeOS Settings shows its own: pages, cards, switches, pickers */
#include "vibeos-sheet.h"
#include "vibeos-about.h"
#include "vibeos-menu.h"

/* Sheets:
 *
 *   vibeos-sheet.h        the bottom sheet, inside the window, with pages pushed over its first
 *   vibeos-about.h        the About sheet every app shows: its icon, name, the VibeOS release, links, credits, legal
 *   vibeos-menu.h         the ⋮ overflow menu, its last row About */
#include "vibeos-text.h"

/* Text that follows the system's font settings:
 *
 *   vibeos-text.h         Font size and Bold text: sp and dp in stylesheets, vibeos_sp () for sizes set in C */
#include "vibeos-original-colors.h"
#include "vibeos-extended-fab.h"

/* More colours and widgets:
 *
 *   vibeos-original-colors.h  the theme's colours by Material 3's original rules, for apps that draw parts in them
 *   vibeos-extended-fab.h     the extended floating action button, which collapses to its icon on scroll */
#include "vibeos-unified-push.h"

/* Push messages:
 *
 *   vibeos-unified-push.h     an app's push messages, through the system's UnifiedPush distributor */
