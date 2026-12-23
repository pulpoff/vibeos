# VibeOS App Studio and App Market: architecture and work breakdown

This is the source-level result of the plan's Phase 0 (`vibeos-app-studio-market-plan.html`, 2 December 2026): what
the repository and the store server really contain, the architecture that follows from it, and the work split into
sub-tasks with their order. It replaces the plan's guesses wherever they differ.

## 1. What is already there

| Piece | Where | What it means for the plan |
|---|---|---|
| Software, the store client | `apps/software` | Already talks to the store API (`/api/v1`): catalog, accounts, devices, `/updates/check`. Needs no new package format. |
| App Installer | `apps/installer` | `vibeos.Installer1` on the session bus (`InstallPackage`, `InstallFile`, `RemovePackage`, `SystemUpdate`), over PackageKit and polkit. Refuses to touch `vibeos-*` packages. `InstallFile` is how a locally built `.deb` gets installed. |
| Sandbox | `sandbox` | `vibeos-sandbox` (bubblewrap, xdg-dbus-proxy, the portals' permission store). Fifteen permissions, `vs-perms.h`: `network location camera microphone contacts calendar phone sms files background wifi wifi-scan bluetooth modem usb` (the last five: the radios' status and the Wi-Fi networks around from `vibeos.Device.*` on the session bus, and the USB devices the manifest lists). An app is registered when App Installer installs it, so a market app is sandboxed with no new work. The sandbox has Wayland and no X11: what an app's toolkit needs there is `data/companions.conf`'s, by what its package depends on (LibreOffice's GTK 3 plugin and `SAL_USE_VCLPLUGIN`, Qt's Wayland plugins), installed with it by App Installer (or asked of App Installer by `vibeos-sandbox sync` after apt) and set in its sandbox at every start; an app made with GTK 2, Tk or Motif alone is refused ("can't run on VibeOS yet"). |
| Apt archive | `archive/`, `image/` | One signed archive at `https://vibeos.top/apt`, suite `forky`, components `main` and `system`. Only the keyring and sources file are in the repository; the signing and publishing scripts are not. |
| Store server | vibeos.top (its own repository) | Already has accounts, email verification, devices, reviews, and an importer that reads VibeOS's own apt archive (desktop file, metainfo). It has **no publisher, submission or build concept**: apps reach it only by being in the apt archive, and their permissions are entered by an admin. |
| Shared libraries | `libvibeos`, `libspongy`, `libtonal` | Material 3 widgets, scroll physics; every app is its own meson project; `debian/rules` builds them in order. |
| Vibe assistant | `apps/vibe` | Exists; integration with devd is Phase 9, not needed first. |

Not in the repository: any SDK, `vibeos-devd`, App Studio, the MCP adapter, the build workers, the signing service.

## 2. Decisions that differ from the plan

1. **Names follow the code, not the plan.** The existing system names are `vibeos.Shell`, `vibeos.Installer1`,
   `vibeos.Wakeup`; objects are `/vibeos/<Name>`. So the daemon is bus name `vibeos.Devd`, object `/vibeos/Devd`,
   interfaces `vibeos.Devd1.Projects`, `.Builds`, `.Runtime` (the plan's `top.vibeos.Devd1`). App ids stay reverse-DNS
   (`vibeos.Terminal` is first-party; a third party uses a domain it controls, `top.vibeos.*` is for first-party and
   verified publishers only).
2. **The market backend extends the existing store server** on vibeos.top instead of being a new service:
   accounts, email verification, tokens, the catalog and the importers are already there. Only the **build worker**
   and the **signing service** are separate processes, because they are separate trust boundaries (plan §9.3).
3. **One permission vocabulary.** Enforcement is the sandbox's ten names, so `vibeos-app.yaml` uses those. The store's
   names differ (`phone_calls` for `phone`; `photos_media` and `notifications`, which the sandbox does not gate).
   Reconciled in sub-task B6; until then the manifest is the source of truth and the store maps it.
4. **Packages stay ordinary `.deb` files in the existing archive,** in a new component for third-party apps
   (working name `community`), so a user can see and refuse that source and `main`/`system` stay first-party.
5. **Projects are plain files; SQLite holds job history and audit only** (as the plan says), so an agent, the GTK app
   and an editor all see the same project.
6. **A project's code never runs with the developer's own rights.** Build and preview go through the developer
   sandbox (A8, done), in a scope with resource caps, before any agent (A9) is allowed to call the daemon. Only the
   daemon's own environment turns either off, and that is audited.

## 3. Architecture

```
                       DEVICE (session bus, unprivileged)                             SERVER (vibeos.top)
 ┌────────────┐  ┌────────────┐  ┌─────────────────────┐
 │ App Studio │  │  vibe-sdk  │  │ vibeos-dev-mcp       │ ◄── Claude Code / Codex (stdio MCP)
 │  (GTK 4)   │  │   (CLI)    │  │ (MCP -> GDBus)       │
 └─────┬──────┘  └─────┬──────┘  └──────────┬──────────┘
       └───────────────┴────────────────────┘
                       │ GDBus  vibeos.Devd1.{Projects,Builds,Runtime,Packages,Sdk,Approvals}
              ┌────────▼─────────┐        ┌────────────────────┐
              │   vibeos-devd    │──────► │ systemd user scope  │  caps: memory, tasks, CPU weight (A8)
              │ projects, jobs,  │        │ vibeos-sandbox      │  dev: fetch, configure, compile; run: preview
              │                  │        │ meson / ninja       │  build jobs (process groups, timeout, queue of 1)
              │ SQLite, audit    │──────► │ App Installer       │  vibeos.Installer1.InstallFile (local .deb)
              └────────┬─────────┘        └────────────────────┘
                       │ submit (HTTPS, chunked, token from the store account)
                       ▼
                                          ┌──────────────────────────────────────────────┐
                                          │ store server            /api/v1/submissions   │
                                          │  publishers, ownership, state machine, uploads│
                                          └───────┬──────────────────────────────┬───────┘
                                       job queue  │                              │ catalog import
                                          ┌───────▼────────┐  evidence   ┌───────▼────────┐
                                          │ build worker   │───────────► │ policy engine   │
                                          │ disposable,    │             │ approve/review/ │
                                          │ ARM64, no keys │             │ reject          │
                                          └────────────────┘             └───────┬────────┘
                                                                         approved│ (package + build record)
                                                                         ┌───────▼────────┐
                                                                         │ signing service │ the only holder of keys
                                                                         └───────┬────────┘
                                                                                 ▼
                                                           signed apt archive, component `community`
                                                                                 ▼
                                                   Software (existing) -> App Installer -> sandbox
```

Trust boundaries: (1) device tools vs. the developer's project code; (2) the store API vs. build workers (workers
never see tokens or keys, and submitted code never runs on the API host); (3) workers vs. the signing service.

### Local daemon (this repository, `devtools/`)

```
devtools/
  meson.build                 one meson project `vibeos-devtools` (added to debian/rules' PROJECTS in A7)
  manifest/                   vd-manifest: parse + validate vibeos-app.yaml (libyaml), shared by devd and vibe-sdk;
                              Vibe builds it in for the app id and name checks of its dev tools
  vibeos-devd/                the daemon: dbus/vibeos.Devd1.xml, src/devd-*.c, units, tests
  vibeos-sdk/                 vibe-sdk CLI, templates/<name>/, schema docs
  vibeos-dev-mcp/             the coding agents' MCP server (A9): stdio, JSON-RPC, one call to devd per tool
docs/developer/               this file, the manifest reference, the agents' guide (agents.md)
```

- **Manifest** `vibeos-app.yaml`, schema 1: documented in `docs/developer/manifest.md`; validated by `vd-manifest`
  (strict: unknown keys are problems, so an agent's typo is caught locally).
- **Jobs**: `queued -> running -> succeeded | failed | cancelled`. One build at a time (plan §5.7), 15-minute
  timeout, each job in its own process group so cancel and timeout kill `ninja`'s children too. Output goes to a log
  file the client reads by offset (`GetJobLog`), so a slow client never blocks a build. Every job ends with exactly
  one `JobCompleted`; `JobFailed` precedes it when the cause is not the process's exit status. A build's steps are
  `fetch` (only for a project with Meson wraps), `configure` (the first time) and `compile`; a run has one step. A
  job is a `build`, `run`, `package`, `validate` or `install`; packages and validations wait in the builds' queue.
- **Developer sandbox** (A8): each build step runs as `vibeos-sandbox dev` (the project read-only, its build directory
  writable, the system read-only, an empty home and `/tmp`, no network, no `/run`, no session bus, no other file of the
  user's, its own processes only), and a preview as `vibeos-sandbox run` with only the permissions the manifest
  declares (`--declared`) and the USB devices it lists (`--usb`). Fail closed: without `vibeos-sandbox`, `StartBuild` and `Launch` return the reason and nothing runs.
  `VIBEOS_DEVD_SANDBOX=off` in the daemon's own environment (never from the bus) turns it off; that is in the audit
  trail and on the first line of every job's log.
- **Fetch step** (dependency downloads): a build is offline, so a project with `subprojects/*.wrap` first runs Meson's
  own `meson subprojects download` in the developer sandbox **with** the network, the project read-only except its own
  `subprojects/` directory (where Meson keeps `packagecache/` and unpacks each wrap; `packagecache/` alone is not
  enough, because the offline build cannot unpack into a read-only project). No project code runs in it: Meson reads
  the `.wrap` files, downloads, checks each `source_hash` and unpacks. The configure after it gets
  `--wrap-mode=nodownload`. A `subprojects` that is a link or not the project's own directory is refused, and is
  checked again right before the step starts. What is bound is not looked up by path again: `vibeos-sandbox dev`
  opens each directory it binds without following a link at its end (`O_PATH|O_NOFOLLOW`) and bubblewrap mounts that
  descriptor (`--bind-fd`), then closes it before the command starts. So a `subprojects/` swapped for a link after
  devd's check is refused, and one swapped after it was opened changes nothing that is bound (tested: a link put in
  its place between devd's check and the step, a link exchanged with it hundreds of times against the starts, and a
  swap while the step runs). A project without wraps builds exactly as before.
- **Resource caps**: every step runs through `systemd-run --user --scope` with `MemoryMax`, `MemorySwapMax`,
  `TasksMax` and `CPUWeight=20` (the user's other programs have 100), sized for a phone (plan §5.7) and measured on
  one (A8 status below): `MemoryMax=1G`, `MemorySwapMax=256M` and `TasksMax=256`, for a phone of 4 GB. A compile step
  runs as many compilers as the memory cap holds, one per 160 MiB (six), at most the processors and two, where ninja
  alone would run one per processor and two more. systemd-run makes the scope before it becomes the command, so
  nothing of the project runs outside it; a step over its memory is killed whole, all its processes at once
  (`OOMPolicy=kill`), and the job fails with a `JobFailed` saying so. When the whole phone runs out of memory, the
  kernel kills a step before the session and the user's apps: devd raises the step's `oom_score_adj` to 500 as it
  starts it (a scope cannot carry `OOMScoreAdjust`), and everything the step starts inherits it. Fail closed, like
  the sandbox: without `systemd-run`, a user manager, or its `memory`, `pids` and `cpu`
  controllers (Debian's `user@.service` delegates them), the job is refused with the reason. VibeOS sessions always
  have the user manager, so refusing costs nothing there, and running a build that can take the memory the shell
  needs would cost the phone; tests on a private bus without one, or a build chroot, set `VIBEOS_DEVD_CAPS=off`,
  which is audited and logged like the sandbox switch. `VIBEOS_DEVD_MEMORY_MAX`, `VIBEOS_DEVD_SWAP_MAX`,
  `VIBEOS_DEVD_TASKS_MAX` and `VIBEOS_DEVD_CPU_WEIGHT` change the numbers (the daemon's environment only).
- **Packages** (A10, `devd-package.c`): `CreatePackage` configures the project a second time for `/usr` in a build
  directory of the package's own, compiles it and runs `meson install --destdir` into a staging tree, all as a
  build's steps are (sandbox, caps; the project read-only, only the package's build directory writable). From there
  no project code runs: devd checks the tree against an allowlist (the app's programs in `/usr/bin`, its private
  files under `/usr/lib/<package>`, `/usr/libexec/<package>`, `/usr/share/<app id>` and `/usr/share/<package>`, its
  desktop file, metainfo, icons, translations and settings schema named after the app id; no `DEBIAN/` of the
  project's, no set-id or world-writable files, no links out of `/usr`, no devices; size, depth and entry limits; a
  desktop file whose `Exec` is the package's own program and an icon and metainfo are required), walking it by
  descriptor without following links. Anything in a place the system reads with more rights than the app's
  (systemd, udev, D-Bus services, polkit, autostart, GIO modules…) is refused, not packaged. devd writes
  `X-VibeOS-Permissions` into the desktop file from the manifest (an empty value for none: a desktop file without the
  key would be given every permission by `vibeos-sandbox`), and `X-VibeOS-USB-Devices` from its `usb:` (the key taken
  out when it lists none), and writes `DEBIAN/control` itself (no maintainer scripts,
  `X-VibeOS-App-Id`, `X-VibeOS-Local: yes`). `dpkg-shlibdeps` (when dpkg-dev is there) names the libraries, then
  `dpkg-deb --root-owner-group` makes the `.deb` in an out directory under devd's state (`packages/<app id>/`) that is
  never bound into a project's sandbox, so nothing of the project's can change the package or its record (name,
  version, sha256, permissions) after the checks; `lintian`, when it is installed, gives advice and decides nothing.
  `ValidatePackage` checks the package made last again (its hash against the record, the manifest's version,
  permissions and USB devices against the package's, the tree, lintian), and `InstallPackage` hands it to App Installer's
  `InstallFile` and follows its `Progress` and `Finished` (believed only from App Installer's own unique name, for
  its own job); App Installer asks the user and then `vibeos-sandbox add` registers the app from the desktop file.
- **MCP server** (A9, `vibeos-dev-mcp`): an MCP server over stdio, in C with json-glib, that the agent's client
  starts. Each tool is one devd call (or a few); devd keeps all the logic, so an agent can do no more than vibe-sdk
  can. It answers MCP 2026-07-28's stateless requests (`_meta` with the protocol version and client capabilities,
  `server/discover`) and the earlier revisions' `initialize`. Input is checked before anything is done with it: lines
  of at most 1 MiB, nested at most 64 deep, UTF-8 JSON, no batches, each tool's arguments against its schema (no
  unknown argument, types and bounds), app ids through `vd_app_id_is_valid`, document paths inside the SDK's; log
  reads at most 64 KiB, on a character's boundary. Long work is a job id at once and `vibe_job_status`
  (`wait_seconds` up to 30, under Codex's 60-second tool timeout) and `vibe_job_logs` by offset. No tool writes a
  project's files (the agent's own file tools do) and none publishes: a `vibe_market_*` call is refused.
- **Sessions** (A13c, `devd-sessions.c`, D-Bus `vibeos.Devd1.Sessions` in `dbus/vibeos.Devd1.xml`): a coding agent
  working on one project from one prompt, non-interactively, as the user's own agent with its own sign-in. An agent is
  a **profile**, a key file in `/usr/share/vibeos-sdk/agents/<id>.profile` and never code: its name, the vendor's
  installer, where that puts the program in the agent's home, its sign-in command and the file that means it is
  signed in, the arguments for a prompt (and to continue), how vibeos-dev-mcp is registered with it for the session
  (an argument or an environment variable), the provider and the disclosure sentence that names it, its model, and
  environment settings that are not secrets (a name that looks like a key, token, secret or password is refused:
  devd never stores, passes or proxies a login). Four ship: Claude Code (Anthropic), Codex (OpenAI), and OpenCode
  with `deepseek` and with `zai-coding-plan` (decision 5). **The agent never runs outside the developer sandbox**:
  devd installs it (`InstallAgent`, a session of kind `install`: the vendor's installer with the network on and the
  agent's own home, `~/.local/share/vibeos/agents/<profile>`, as the sandbox's home and the only thing writable),
  signs it in (`SignIn`, kind `sign-in`: its sign-in command on a pty of devd's, the home writable but for the
  program, links on the provider's `SignInDomains` reported as `SessionLink`, a pasted code taken by `SendInput`, a
  shown code given as `code`; all of it, its output included, to the caller that started it only, and stopped when
  that caller leaves the bus) and starts it (kind `agent`). Nothing on `PATH` or in the user's `~/.local/bin` is
  used. A session is a job
  of kind `session` (so `GetJob`, `GetJobLog`, `CancelJob` and the job signals work for it), started at once and not in
  the builds' queue, one at a time (of any kind), stopped after an hour (an install after 15 minutes, a sign-in after
  10). It runs as `vibeos-sandbox dev`: the project read and write, the agent's own home as the home (`--home`), its program
  read-only in it (`--ro-home`, opened beneath the home with no link followed), the network on, not root, every bind
  by descriptor; its session bus is an
  `xdg-dbus-proxy` that lets through only devd's tool calls (Projects, Builds, Runtime, Packages, Sdk, by method;
  never Sessions), and devd answers a call that comes through a session's proxy (it knows the caller by its process
  group) for the session's own project only. **The gate**: devd reads `vibeos.Dictate dev-mode`; while it is off
  `StartSession` is `DevModeOff`, and turning it off stops every session at once (`stopped-by` `dev-mode`). Without
  the key (no Vibe) it is off. **Missing agent**: one devd has not installed is `NotInstalled`, one not signed in
  `NotSignedIn`; Vibe offers the install and sign-in cards.
  **Texts** (A13e): `GetDevMode` gives what turning the switch on means and what turning it off does, and each profile
  its disclosure, so Vibe and App Studio show them as they are. The D-Bus surface: `GetDevMode`, `DevModeChanged`,
  `ListProfiles`, `StartSession (project, profile, prompt, options) -> session`, `InstallAgent (profile, options) ->
  session`, `SignIn (profile, options) -> session`, `SendInput (session, text)`, `StopSession`, `GetSession`,
  `ListSessions`, `ReadOutput (session, offset) -> (data, next)`, `SessionChanged (session, state, stopped_by)`,
  `SessionOutput (session, size)`, `SessionLink (session, url)`.
  How it is built: `devd-profiles.c` reads the profiles (a bad one is left out with the reason in the journal: a
  setting whose name looks like a secret, a program or a directory that is not `~/…` in the agent's home, an
  installer that is not an absolute program, arguments without `{prompt}` as an argument of its own); the program is
  found by following its links inside the agent's home (one to the user's home's path is to the agent's, which is
  mounted there), never out of it; `devd-sessions.c` watches the
  key (its change signal, and a look every quarter second while a session runs) and starts the session through
  `vibeos-sandbox dev` with `--home` the agent's home (made 0700 when missing; a link is refused), `--ro-home` for
  its `ProgramDirs`, `--bind` for the project, `--ro-bind` for vibeos-dev-mcp when it is outside `/usr`, `--network`, `--setenv` for the profile's settings and `NO_COLOR=1`, and
  `--bus-call vibeos.Devd=vibeos.Devd1.<interface>.*@/vibeos/Devd` for the five tool interfaces. vibeos-sandbox starts
  that bus filter, xdg-dbus-proxy, in the sandbox's process group, binds its socket at `/run/vibeos/bus` (the only
  thing of `/run`) and keeps it with `--sync-fd`, so it leaves with the sandbox; it fails closed without a session
  bus. devd asks the bus for a caller's process, and a caller in a session's process group gets its own project only
  (`CreateProject`, another project's jobs and Sessions are `AccessDenied`; `ListProjects` shows its own); a caller
  devd cannot identify is refused. A prompt that starts with `-` gets a space in front, so the agent does not take it
  for an option.
  **Known limits**: a session shares the device's network namespace, so it reaches services on `localhost` and
  abstract sockets as any program does (a shared OpenCode server the user runs, for one: the OpenCode profiles run
  `--standalone` and do not bind `~/.local/state/opencode`, where such a server says where it is); devd's own texts
  are in English (a profile's `Disclosure`, `Install` and `SignIn` can be localized, `Disclosure[de]=`).
- **Storage** (XDG): projects `~/.local/share/vibeos/projects/<app id>/`, state and logs
  `~/.local/state/vibeos/devd/` (packages in its `packages/<app id>/`), build dirs `~/.cache/vibeos/devd/build/<app
  id>/` and the packages' in `~/.cache/vibeos/devd/package/<app id>/`. `VIBEOS_DEVD_ROOT` moves all of it for tests.

## 4. Work breakdown

Tracks A (device tools, this repository), B (store and market: the store server's repository plus a worker
repository) and C (documentation and website). Each sub-task lists what it needs and what makes it done.

### Track A: device tools

Status, 8 December 2026: A1-A6 and A8 are done and tested on x86-64 (the manifest's tests; the daemon and the
command line end to end on a private bus, including a real build of the template against libvibeos, the developer
sandbox with a hostile project, the fetch step with a wrap served locally, the caps under the user's systemd; under
AddressSanitizer and UBSan). A7 is done: the packages build on arm64, with no lintian errors in them.

On an arm64 phone (a POCO X3 on VibeOS 0.1.8, 9 December 2026), installed from the packages: devd's suite (67 tests;
the 4 that failed were the caps', and led to the changes below), the MCP server's scripted client, the developer
sandbox's own checks, and a run by hand. There the template built, ran headless as a preview (in its own namespaces,
the user's home not seen) and was cancelled with nothing left; a hostile project's probes were all refused; a Meson
wrap was fetched once and built offline after; a build was cancelled and another stopped at its timeout; and the
template was packaged as a `.deb`. What set the caps: the template's build took 170 MiB and 22 tasks at most; a
project of 17 GTK files took 1.1 GiB and 48 tasks with ninja's ten jobs, and 526 MiB with six, just as fast. A step
over its memory was killed only in part there (the rest of the step went on), and right after a large scope ended
the user manager took more than 2 s to answer devd's check: the scope is now killed whole, and devd waits up to 10 s.

A9 and A10's package are done and tested on x86-64 the same way (8 December 2026): the MCP server against devd on a
private bus, as a client talks to it (both handshakes, a project from creation through build, preview, cancel, logs,
package and install, hostile input), packages (what they hold, the permissions they declare, what is refused, a
project's code that tries to reach the package, validation) and installs through a stand-in for App Installer.
Built and tested on arm64 in a build chroot, not yet on a device. A9's prerequisite, the fetch step's `subprojects/`
bound by descriptor (§3), is done. Not done: A10's source snapshot, and a run of the real agents against the server
(that needs the owner's accounts).

A13c's daemon side and A13e's texts are done and tested on x86-64 (9 December 2026), under AddressSanitizer and
UBSan: a stand-in agent (`vibeos-devd/tests/stand-in-agent.py`), started by a profile as a real one would be, makes
an app in its project and checks, builds and packages it through vibeos-dev-mcp from inside its sandbox; it cannot
read the home, `~/.ssh`, another agent's directory, another project or devd's database, writes nothing outside its
project and its own directory, and is refused another project, a new project and Sessions, through the MCP server
and on the bus itself. Turning the key off stops it at once, with `stopped-by` `dev-mode`; with the key off,
or not there, nothing starts. Not done: a run of the four real agents (each needs the owner's account; the points
of each that are from its documentation only are in `agents.md`), Vibe's side (A13b, and showing A13e's texts), and
a run on an arm64 device.

| # | Sub-task | Needs | Done when |
|---|---|---|---|
| A1 | Audit and architecture (this file) | | Reviewed |
| A2 | `vd-manifest`: parser, validator, schema doc | | Unit tests: valid, every kind of invalid, hostile YAML (aliases, depth, size) |
| A3 | Template `basic-gtk` (meson, C, desktop, metainfo, icon, manifest, `AGENTS.md`/`CLAUDE.md`) | A2 | A project made from it passes `check`, builds against libvibeos, and starts |
| A4 | `vibeos-devd`: GDBus API, project create/list/validate, build and run jobs, SQLite, audit | A2, A3 | Integration test on a private bus: create, build, log, run, cancel, timeout, restart recovery |
| A5 | `vibe-sdk` CLI: `init check build run log list templates` | A4 | Same test drives the CLI; exit status follows the job |
| A6 | Tests wired into meson | A2-A5 | `meson test` green on x86-64 and arm64 |
| A7 | Packaging: `vibeos-sdk-*`, `vibeos-devd` in `debian/control`, `debian/rules`, changelog | A6 | `dpkg-buildpackage` produces them; the session does not start devd (D-Bus activation only) |
| A8 | Developer sandbox: builds and previews through `vibeos-sandbox` with a developer profile; fail closed; the fetch step for Meson wraps; resource caps in a systemd user scope (§3) | A4 | **Done**: a project cannot read `~` outside itself; no root; preview uses the app's declared permissions; the build is offline; a build over its caps is stopped |
| A9 | `vibeos-dev-mcp` (stdio MCP over GDBus) and `AGENTS.md`/`CLAUDE.md`/`CODEX.md`. First, before an agent can write a project: the fetch step's `subprojects/` bound by descriptor, not by path, in `vibeos-sandbox` (§3, the race between devd's check and the bind; **done**) | A8 | Claude Code and Codex each create, build and run an app through it; swapping a project's `subprojects/` for a link while it builds cannot make the fetch step write outside the project |
| A10 | Packaging and snapshot: `vibe-sdk package` (deb), source snapshot (`.vibeosignore`, secret detection, hashes, zstd, file preview) | A4 | A deb that App Installer installs; a snapshot that excludes secrets and is byte-stable. **The deb: done** (devd's `Packages`, `vibe-sdk package`/`install`, `vibe_package_*`); the snapshot is next |
| A11 | App Studio (GTK 4, libvibeos): Home, Project, Agent, Build, Preview, Permissions, Publish | A4, A9, A10 | A user creates, builds and launches an app without a terminal |
| A12 | Submission client in devd (`Packages`/market interface): resumable chunked upload, status. The publisher is the Software app's store account (decision 6); devd does not keep its token, and where it gets it for an upload (the keyring item Software already keeps, read when the user confirms, or the token handed over by Software or App Studio with the request) is decided here | A10, B2 | Upload survives a dropped connection; no token in devd's files |
| A13a | Vibe Dev mode switch in Vibe's settings (`vibeos.Dictate dev-mode`, default off; where vibeos-devd is not installed, it offers Software to get it) | | **Done** (the row and the key); Vibe's dev tools (A13b) and devd's sessions (A13c) read the key |
| A13b | Vibe's dev tools through devd, offered to the model only while `dev-mode` is on and devd is installed: reading (`dev_list_projects`, `dev_project_info`, `dev_job_status`, `dev_job_log`, `dev_session_status`) and proposals (`dev_propose_create`, `_build`, `_run`, `_package`, `_install`, and `_session`, which asks a coding agent) | A4, A13a, A13c's D-Bus surface | Off: no dev tool is offered, and one called anyway is refused. On: "make a notes app" creates, builds and runs it, each step on a card the user confirms. **Done** on x86-64 (`apps/vibe/tests/test-dev.c`, against a stand-in for devd on a private bus and against devd itself, under AddressSanitizer and UBSan), not yet on a device: each card runs only by its button (no countdown, and a spoken "yes" does not); installing hands the package to App Installer through devd, and App Installer asks for the password itself; the agent's card shows the task word for word and which provider gets it with the project; the switch's row shows devd's texts (A13e) and asks before it turns on. Found on the way: the manifest let `app.name` hold format characters such as a right-to-left override; `vd-manifest` now refuses them in every text field (ZWNJ and ZWJ only between characters that show), and Vibe shows any that reach it as U+FFFD, with a note on the card. The create card checks the new app's name and id with `vd-manifest`'s own `vd_app_name_is_valid` and `vd_app_id_is_valid` (built into Vibe from `devtools/manifest`), the checks devd's `CreateProject` makes, so it never offers a name devd would refuse. **Installing and signing in to an agent** (9 December 2026, §5 rule 7) are cards too: `dev_propose_agent_install`, `dev_propose_agent_sign_in`, and `dev_propose_session` offers them first instead of failing; tested against the stand-in, which keeps a sign-in to its caller as devd does, and against devd itself for the install card from the shipped profiles. **After each card Vibe carries on** (§5 rule 8): it says what came of it and proposes the next, and offers to set up an agent when none is ready |
| A13c | Coding-agent sessions in devd (`Sessions`), in the project, under the developer sandbox, with the MCP adapter. An agent is a **profile**, data and not code: its command, the provider it talks to, the disclosure text naming that provider, and the environment it needs (never a key: the agent keeps its own login). Claude Code and Codex first, then DeepSeek and z.ai (GLM) through OpenCode (decision 5); a new provider is a new profile | A8, A9, A13b | Each profile builds an app through devd from a sentence typed in Vibe; turning the switch off stops every session. **devd's side: done** (Sessions, the four profiles, tested with a stand-in agent); Vibe's side (A13b) too, on x86-64; the real agents and a device are not |
| A13d | Approvals and submission: devd's `Approvals`, Vibe's `dev_submit` card, the snapshot preview, the upload | A10, A12, B1, B2, A13b | Nothing is uploaded until the user taps Submit on the card; the agent and the model cannot do it themselves |
| A13e | The disclosure at first switch-on, and what turning it off does | A13c | The text names the agent's provider; off ends sessions and removes every dev tool. **The texts: done** (`GetDevMode`'s, each profile's `disclosure`; off ends sessions in devd); Vibe shows them under the switch and on the agent's card (A13b) |

### Track B: store and market

| # | Sub-task | Needs | Done when |
|---|---|---|---|
| B1 | Publishers: a publisher is a store account, the one Software signs in with (decision 6: no separate publisher login), with its verified email; ownership of app ids and namespaces, impersonation rules | | A second publisher cannot claim an existing id |
| B2 | Submissions API (`/api/v1/submissions`): create, chunked PUT with SHA-256, finalize, status/logs/cancel/resubmit, immutable storage, state machine with audit | B1 | Contract in `docs/api.md`; tests for resume, bad hash, expiry, duplicate content |
| B3 | Build worker: disposable ARM64 environment, pinned SDK image, no network or keys, resource limits, logs | B2 | Hostile `meson.build` cannot reach the host, the network or the keys |
| B4 | Validation gates 1-9 and the policy engine (approve / review / reject, evidence kept) | B3, A2 | Fixtures for each outcome; appeal path |
| B5 | Signing service and publication into `community`, withdrawal, rollback | B4 | Workers have no key; a withdrawn app disappears from `/updates/check` |
| B6 | Catalog: publish into the store's catalog with permissions from the manifest (one vocabulary), publisher shown in Software | B5 | App appears in Software with correct permissions and publisher |
| B7 | Developer dashboard on vibeos.top (apps, submissions, reports, profile) | B2 | A publisher tracks a submission without the CLI |

### Track C: documentation

C1 manifest and D-Bus reference (with A2/A4), C2 "create your first app", "develop with Claude Code / Codex",
"publish" guides, C3 validation rules and common failures, C4 website navigation (plan §15.2).

### Order

`A2 -> A3 -> A4 -> A5 -> A6` is the local slice (the plan's MVP steps 1-3). It can be tested on any machine with
meson and GTK 4. `B1 -> B2` can start in parallel because it only needs the manifest's shape. `A10`, `B3`-`B5`, `A12`
complete the MVP's remaining steps (snapshot, upload, clean build, validate, staging archive, install through
Software). `A8` comes before `A9` and before any agent is pointed at the daemon. `A11` last: it is a client of
everything else.

## 5. Vibe Dev mode: developing and publishing from Vibe (added 8 December 2026)

The owner's requirement: Vibe's settings get a **Vibe Dev mode** switch, off by default. On, Vibe can be used to make a
new VibeOS app with Claude, Codex or another LLM coding agent, and once the app is built the agent can submit it to
the VibeOS Software market.

How it fits what exists. Vibe (`apps/vibe`) already has the pieces for this kind of feature:
areas that are on or off (`dictate-access.c`), tools that are not offered for an area that is off and are refused if
called anyway, and a rule for what reaches other people or cannot be undone: the tool only *proposes* it as a card
with what exactly will happen, and it runs only when the user confirms (`dictate-tools.h`). Dev mode is a new
gate of that kind, and building, running and submitting are proposals.

```
 user ──► Vibe (its own model, VibeOS's server) ──► dev tools ──► vibeos-devd ──► build / run / snapshot / submit
                │                                       │
                │ "ask the agent to ..."                └── Sessions: the coding agent, in the project's sandbox
                ▼                                            Claude Code | Codex | another command  ──► its provider
          cards the user confirms:  create · build · run · submit
```

Rules:

1. **The switch is the gate.** `vibeos.Dictate dev-mode`, default false. Off: Vibe offers its model no dev tool, refuses
   one called anyway, starts no session. Turning it off ends every session. Where `vibeos-devd` is not installed
   (its D-Bus service file), the row says it needs the Vibe developer tools, and turning it on leaves it off and
   offers to open Software on them: Software's app action `show-app` with their AppStream id, `top.vibeos.Sdk`
   (`devtools/vibeos-sdk/data/top.vibeos.Sdk.metainfo.xml`), and with words to search for instead ("developer
   tools") while the store has no listing of that id; a Software without the action just opens. So the switch is
   never dead, and nothing is installed but by the user's tap in Software. (9 December 2026; before, the row was not
   shown there at all.)
   In Vibe it is a gate of the areas' kind but not one of the areas (`dictate-access.c`, `dictate-tools.c`): a bit of
   its own, on only while the key is on and devd is installed. `request_access` never offers it; only the user turns
   it on, in Vibe's settings under Development, after a dialog with what it means in devd's words (A13e).
2. **Reading is free, doing is proposed.** Reading tools (projects, a job's state and log, a session's state and the
   end of what the agent wrote) run at once. Create, build, run, package, install, "ask the agent" and submit are
   proposals: a card says what will happen, to which app (its name and id, the permissions it declares, whether its
   code runs in the developer sandbox, what is wrong with it, as devd says), and it happens when the user taps its
   button. A spoken "yes" and a countdown do not run these cards: they run code the user may not have read, so they
   are not "undoable at once" in the sense of an alarm. What a project says of itself (its name, its problems, its
   log, what an agent wrote) is shown as it is, but a character that would hide or reorder the text around it is
   shown as U+FFFD, and the model is told it is data. Installing is App Installer's own flow: devd hands it the
   package, and App Installer shows it again and asks for the password. Asking an agent shows the task word for word
   and where it goes with the project (the agent's provider, in devd's sentence); devd starts the session only when
   Vibe calls it after the tap.
3. **Submitting is never done by the model or the agent.** `dev_submit` makes devd prepare the source snapshot (A10),
   then the card shows the app's name, id and version, the publisher, the permissions it declares, and the files
   that would be uploaded with anything that looks like a secret flagged (plan §8.4: a file-by-file preview and an
   explicit confirmation). It has no countdown, needs an unlocked phone, and counts as the strictest class of
   Voice Match. The agent's own MCP tool `vibe_market_submit` can only raise devd's `ApprovalRequired`; the user's tap
   in Vibe or App Studio is what answers it.
4. **The coding agent is the user's, and its provider sees the project.** Vibe's own promise is that what it reads
   goes only to VibeOS's model server. A coding agent is different: its prompts and the project's files go to its
   provider, under the user's own account with it (devd never stores or proxies that login; plan §6.2). So the
   settings and the first switch-on say so (A13e), and every session shows which agent it is.
5. **Sessions run under the developer sandbox** (A8): the project read/write, the agent's own home (devd's, where devd
   installed it and signed it in, also in the sandbox), no other files, no root, outbound network for the agent's
   provider, the build isolated from the session (builds are devd's jobs, in sandboxes of their own). Their D-Bus surface is `vibeos.Devd1.Sessions`
   (§3, Sessions).
6. **Tested without a model.** `apps/vibe/tests/agent-eval-mock.c` already drives the tools with scripted replies; the
   dev tools get cases there (`tests/agent-eval/dev.json`, devd stood in for by `tests/dev-mock.c`), and
   `tests/test-dev.c` checks them with no model at all: off means not offered and refused, on means a proposal that
   does nothing until its button is tapped, the reading tools, and a hostile project (a manifest asking for every
   permission, a name that hides characters, an id in VibeOS's own namespace, problems that give orders) shows up on
   the card as it is. Still to come with A13d and A10: `dev_submit` cannot run without the tap, and a secret in the
   tree is flagged.
7. **Agents are installed and signed in to only through devd, from Vibe's cards** (the owner, 9 December 2026). Vibe
   runs on VibeOS's model; Claude Code, Codex and the others never get the whole file system, so nobody runs
   `claude` or `codex` in the Terminal, and devd's own "run it in a terminal" texts are not relayed. Each step is a
   card that runs only by its button, can wait (an install, a sign-in in the browser) and is stopped by its Cancel,
   which stops devd's session; the next card comes when it is done:
   - **Install** (`dev_propose_agent_install`, devd's `InstallAgent`): what is downloaded, from whom, and where it
     goes, in devd's words (the profile's `install-what`, `install-from`, `install-to`).
   - **Sign in** (`dev_propose_agent_sign_in`, `SignIn`): the account (the provider's), the only sites it opens (the
     profile's `sign-in-domains`), and that the sign-in stays in the developer sandbox for that agent alone. What the
     sign-in writes is never given to the model (`dev_session_status` says it is not read out).
   - **Open sign-in page**: from the sign-in's links (`GetSession`'s `links`; devd reports only those on the
     profile's domains), a link is shown and opened only when Vibe finds it, too, `https` on one of those domains or
     a name under one, with the host in ASCII, no user name and no port but 443. The card shows its host, not the
     link; anything else is never shown or opened, and the card says there was some. The card then waits for the
     user to sign in there, until devd says the sign-in has ended.
   - **The code**, when the provider's page gives one to paste back (`sign-in-code`): a field on that card while it
     waits (and on the first card for a sign-in that gives no page and asks for a key, OpenCode's). What is typed
     goes to `SendInput`, as it is (devd adds the Enter), and nowhere else: not to the model, the action log or the
     history, and it is wiped once sent; text of more than one line, or with characters that do not show, is refused.
     A code the page wants entered instead (`sign-in-shows-code`, a device sign-in) is shown on the card from
     `GetSession`'s `code`.
   - **A sign-in is its caller's own** in devd: only the connection that called `SignIn` may read it or type into it,
     and devd stops it when that connection leaves the bus. So Vibe makes every call for a sign-in on the connection
     it started it on, and keeps that connection until its cards are gone. (GLib keeps the session bus's shared
     connection only while someone holds it, and a new one has another name: the stand-in in `tests/dev-mock.c`
     refuses other callers as devd does, which is how this was found.)
   - `dev_propose_session` for an agent still to be installed or signed in to proposes those cards first, and the
     task's own card after them, so "ask Claude to …" on a new phone is install, sign in, then the task, each by a
     tap. If devd answers the task's card `NotInstalled` or `NotSignedIn` (it changed since), the card says so and
     the install's or sign-in's card comes next. An agent devd cannot install, or whose profile names no sign-in
     domains, is said so, and no card is shown.
8. **After each card, Vibe carries on by itself** (the first use on the owner's phone, 9 December 2026: Create was
   tapped, the project was made, and Vibe said nothing more). A tool's result reaches the model when the card is
   proposed, not when it runs, and what became of a message or an alarm is told with the user's next question: enough
   for one step, silence for a run of them. So the cards of making an app carry the conversation on
   (`dictate_action_carry_on`). Once one has run, done or failed, with no card after it, its exchange goes up with
   the card's outcome on it ("Created top.example.hello_world"), and the model is asked at once, with no words of the
   user's, how it went and what comes next (`dictate_talk_carry_on`); it says so in a sentence and proposes the next
   card. Not after a Cancel, not while the user speaks (it is told with their words then), and once per card. The
   model also knows, when it plans, whether a coding agent is ready: when none is installed and signed in to,
   `dev_list_projects` and the create card's result say which there are, who makes them and what each still needs,
   and that only an agent writes an app's code, and the prompt says to read them first. The journal has one line per
   proposal and per card's end (the tool, the card's kind, done, failed or cancelled, the next card's kind) and one
   per tool call (its name, ok or error, its time and size): never what was said, to whom, or a code.
9. **The user can type to Vibe as well as speak** (the owner, 9 December 2026: "not only voice, also text"; an app's
   task is often easier written). Under the conversation is a field, "Type to Vibe", with a round send button beside
   it while it has text; Enter sends too. Vibe has no microphone button to turn into Send: a tap anywhere on the
   conversation is the microphone and the stop square, so the field sits under it, as Messages' compose bar does,
   and a tap on the field never listens. A typed turn goes exactly the way a heard one does (`vibe_send`, the same
   model, tools, cards and Dev mode, "send" and "cancel" to a waiting card) and shows as the user's line; it is
   asked with `DICTATE_ASK_WRITTEN`, so its reply is only written ("Vibe writes", as if hushed from its start), with
   no cue, and Vibe does not listen after it. A card's carry-on (rule 8) in a typed exchange is written too. The
   next spoken turn is spoken to as before. A touch on the field stops listening and speaking first, as the stop
   square does (a reply still being written goes on, written). The keyboard is the user's to open: the stage takes
   the window's first focus, so nothing focuses the field on Vibe's start, and listening (a tap, the power key
   held) puts the keyboard away. With the keyboard up the window is shorter, and the field stays over it with the
   conversation at its end. The field is only in the conversation (`dictate_stage_set_typing`), not on the
   introduction's or the voice sample's screens, and a card's sign-in code keeps its own field: a code never goes
   into the conversation or to the model. Tested on x86-64 on a headless weston (`apps/vibe/tests/test-stage.c`,
   under AddressSanitizer and UBSan): Enter and Send, nothing blank sent, no focus at the start, the field at the
   bottom as the stage shrinks. That the reply is not spoken and nothing listens after it is in `dictate-talk.c` and
   `vibe-window.c`, which need GStreamer and the models to build: not tested on the desk.

Needs from other tracks: the publisher account, which is the Software app's store account
(`apps/software/src/sw-account.c`, decision 6), and a way for devd to use its token without keeping it (A12); the
submission API (B2); and the snapshot and upload in devd (A10, A12).

## 6. Decisions

### Decided (8 December 2026)

5. **Coding agents.** Vibe offers Claude Code and Codex first, then more providers, starting with DeepSeek and z.ai
   (GLM). A13c's sessions are agent profiles, so that adding one is data. Which route reaches DeepSeek and z.ai was
   checked on 8 December 2026:
   - **OpenCode**, as Lotsman pins it (2.1.4: the npm package `@opencode/cli-linux-arm64` 2.1.4, its sha512 checked
     against the registry's, the binary read, not run), has built-in providers for both: `deepseek` (chat completions
     at `https://api.deepseek.com/v1`, key `DEEPSEEK_API_KEY`), and `zai`, `zai-coding-plan`, `zhipuai`,
     `zhipuai-coding-plan` (chat at `https://api.z.ai/api/coding/paas/v4`, messages at
     `https://api.z.ai/api/anthropic/v1`). The models.dev catalog OpenCode reads its models from lists the same
     providers today (`deepseek`: deepseek-v4-pro, deepseek-v4-flash; `zai-coding-plan`: glm-5.4, glm-5.3 and others).
     The key goes in through OpenCode's own login and stays in OpenCode's store.
   - **Claude Code pointed at an Anthropic-compatible endpoint** also exists for both: DeepSeek documents
     `https://api.deepseek.com/anthropic` (claude-* model names mapped onto its own; it ignores `cache_control`,
     `mcp_servers` and other fields and refuses custom tools), z.ai documents `https://api.z.ai/api/anthropic` for
     Claude Code with a GLM Coding Plan key. Both endpoints answered a request without a key with 401 (DeepSeek's in
     Anthropic's error shape), so they are there; nothing was tried with a key.
   - So DeepSeek and z.ai come through **OpenCode**: one agent for both and for further providers, each provider's own
     protocol, and the key in the agent's own store, as the rule for sessions wants (devd never stores or passes a
     login). Claude Code with `ANTHROPIC_BASE_URL` needs its key in the environment or in Claude Code's settings; it
     stays possible for a user who has set that up, not a profile VibeOS ships.
6. **The publisher account** is the Software app's store account. There is no separate publisher login. Where devd gets
   the token for an upload without storing it itself is a design point of A12.
7. **Who installs the coding agents** (decided 9 December 2026, the owner): devd does, with the vendor's own
   installer, in the developer sandbox, each agent in a home of its own; it signs them in there too (A13c). The user
   never runs an agent outside the sandbox, not even to install it or sign in.

### Open (need the owner)

1. Third-party **app id and package naming** (derive `vibeos-app-<id>`? who may use `top.vibeos.*`?). Needed by B1/A10.
   **Provisional, for local packages only (A10, 8 December 2026):** `localapp-` and the app id in lower case, `_` as
   `-` and each capital letter as `+` and the letter (`top.example.notes` is `localapp-top.example.notes`,
   `org.example.Text_Pad` is `localapp-org.example.+text-+pad`), so no two ids share a name, no name is `vibeos` or
   `vibeos-*` (which App Installer and the sandbox treat as the system's) or looks like an archive package, and the
   control file says `X-VibeOS-Local: yes` and `X-VibeOS-App-Id`. Ids in `vibeos.*` are not packaged. This is not the
   store's scheme: when B1 decides that, a store package of the same app ships the same desktop file and metainfo, so
   one must declare `Conflicts`/`Replaces` on the other (not done yet) or dpkg refuses the second.
2. Name of the apt **component** for third-party apps, and where the signing keys live. Needed by B5.
3. Which machine runs the **ARM64 build workers**, and whether the store's repository also holds the worker code.
4. Whether the store's permission names are changed to the sandbox's, or the manifest keeps a mapping. Needed by B6.
