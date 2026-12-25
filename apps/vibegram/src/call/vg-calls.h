/* vg-calls: the app's one call manager (vg-call-manager.h) on its TDLib client, told of the phone's own calls
 * (vg-call-phone.h). vg-app.c makes it before TDLib starts; the windows and the call screen take it from here. */
#pragma once

#include "vg-call-manager.h"
#include "vg-store.h"

G_BEGIN_DECLS

/* TDLib's updates for calls through the store's "update" signal, the requests through `td` */
void           vg_calls_init     (VgTd *td, VgStore *store);
/* the manager, or NULL with no TDLib */
VgCallManager *vg_calls_get      (void);
/* a call up is hung up (the app ends) */
void           vg_calls_shutdown (void);

G_END_DECLS
