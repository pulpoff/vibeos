/* pod-download: episodes downloaded, two at a time, the rest waiting in order.
 *
 * An episode goes to pod_download_dir ()/<podcast>/<file>, named after its address's file name (or its title) with
 * the right extension, written as <file>.part until it is whole. A download that stopped (the network went, the app
 * was closed) resumes where it stopped: Range from the part's length, with If-Range on the validator the first answer
 * had, so that a file changed meanwhile starts again from the start rather than being spliced. A cancelled one is
 * deleted. Downloads that were waiting or running when the app stopped wait again at the next start.
 *
 * A download the network or the server broke off (the Wi-Fi went, no answer, a server error) goes on from its part
 * by itself: after a wait that grows (1 s, 3 s, 10 s ... 10 min), or at once when the network comes back; the episode
 * stays downloading meanwhile, and it fails only after eight breaks in a row with nothing got between them (breaks
 * with no network there do not count).
 *
 * While a download runs, the phone is kept awake (logind's sleep inhibitor, pod-inhibit): asleep, its Wi-Fi is off.
 * It is let go as soon as none runs (done, failed, cancelled), and while the downloads only wait for the network or
 * for a long wait to pass.
 *
 * On a network that counts the data, an episode asked for is downloaded only when mobile-download allows it, or it
 * was allowed once (pod_settings_allow_once); otherwise "blocked" is emitted, for the app to ask. Auto downloads keep
 * to mobile-auto-download. One that ran already (on Wi-Fi, gone meanwhile; at the app's start) is not asked about
 * again: it waits for a network it may use. */
#pragma once

#include "pod-store.h"

G_BEGIN_DECLS

#define POD_TYPE_DOWNLOADER (pod_downloader_get_type ())
G_DECLARE_FINAL_TYPE (PodDownloader, pod_downloader, POD, DOWNLOADER, GObject)

PodDownloader *pod_downloader_get_default (void);

/* queued for download (`automatic`: by the auto-download rules, which keep to mobile-auto-download) */
void      pod_downloader_add       (PodDownloader *self, PodEpisode *episode, gboolean automatic);
void      pod_downloader_cancel    (PodDownloader *self, PodEpisode *episode);
/* the download deleted (the file, the part, the state); from the queue too when delete-removes-from-queue */
void      pod_downloader_delete    (PodDownloader *self, PodEpisode *episode);
/* the downloads waiting or running when the app last stopped, waiting again */
void      pod_downloader_resume_all (PodDownloader *self);
/* downloads running, waiting, or broken off and waiting to go on */
gboolean  pod_downloader_busy      (PodDownloader *self);
/* the phone kept awake for them now (logind's inhibitor wanted) */
gboolean  pod_downloader_holds_sleep (PodDownloader *self);
/* the file name an episode is downloaded to (without the directory): its address's, else its title's */
char     *pod_download_file_name   (PodEpisode *episode);

/* Signals: "blocked" (PodEpisode): not started, the network counts the data; "finished" (PodEpisode, gboolean ok);
 * "idle" (): nothing left to do */

G_END_DECLS
