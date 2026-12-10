# UI architecture: one owner per concept

The player UI keeps its policy out of the LVGL screens. This note records the modules that own the decisions a screen
must not re-derive, the interfaces they expose, and the host tests that hold them. It follows the domain terms in
`GLOSSARY.md` and the switch decisions in `docs/adr/`.

## Working Mode switch

`srcswitch` owns one switch from the moment a Working Mode is picked to the moment the Disc is on the new mode. The
interface is a request, a status and one event:

- `ui_set_source_mode(mode)` starts a switch.
- `srcswitch_status()` returns the phase (`LEAVING`, `WAITING`, `ENTERING`, `SETTLING`, `IDLE`), the from and to
  modes, the mode it landed on, and the failure reason.
- The listener receives `SRCSWITCH_EV_CHANGED`, `SRCSWITCH_EV_SETTLE_RESTART` and `SRCSWITCH_EV_ABANDONED`.

The picker in `modes.c` renders the status and no longer guesses the outcome with a settle timer. After the last
deferred step and a settle (3.2 s, 10 s for USB DAC and USB Storage), `srcswitch` checks the landed mode through
`detected_mode` (the sysfs check in `main.c`) and reports `Mode didn't switch` once. The via Local policy and the
ordered USB DAC exit are unchanged; see ADR-0001. The USB DAC path itself is in [USB_DAC.md](USB_DAC.md).

The Local sequence itself is `0666 6` (internal analog), `0642 0` (no gadget) and `0657 8` (Local Player work
mode), so returning to Local Playback selects the Disc's own CS43131 DAC. The Player re-initialises that DAC on the
way back, which resets Gain, DRE and the DAC Filter. Two seconds after any source sequence lands, `srcswitch` calls
`reapply_audio`; the adapter in `main.c` re-sends only the values diskOS has actually stored, so an unset key leaves
the Player's own value alone instead of forcing Low.

Tests: `ui/tests/srcswitch_test.c`, including the transaction, the mismatch and the overlay-row cases.

## Card

`card` owns the physical microSD facts and their mutations. `sdio` keeps the admission decision; everything else asks
`card` instead of re-deriving the state.

- Facts: `card_mounted()`, `card_exported_to_host()`, `card_host_confirmed()` and `card_player_guarded()`. The export
  check treats an unreadable LUN path as exported, so a card whose state cannot be confirmed never looks safe.
- `card_unmount()` is the **Release ladder**: a plain `umount`; then the Player's USB Storage release with 40 retries at
  100 ms; then a lazy detach; then the block-device `fsync`. Every outcome, including a failed unmount, is logged and
  the shutdown continues.
- `card_coldplug_start()` and `card_coldplug_step()` own the boot-time **Cold mount** and its export rollback.
- Every system action arrives through `struct card_env`; `main.c` supplies the adapters and `card_test` supplies fakes.

Tests: `ui/tests/card_test.c`.

## Card close

`cardclose` is the transaction power off and Restart share before either cuts power: wait for SD access to drain (10 s),
run the sync child (15 s), then unmount through the **Release ladder**. Each ending adds its own last step:

- Power off quiesces first, then runs the shared close, then sends the MCU power frame and keeps the protected recovery
  path. `power.c` keeps its phase names (`PW_DRAIN`, `PW_SYNC`) but the steps come from `cardclose_tick()`.
- Restart quiesces first, then runs the shared close, optionally arms flash mode, then reboots.

`cardclose_begin()` takes a `struct cardclose_ops` of drain, sync, kill, unmount and clock callbacks; `cardclose_tick()`
advances one phase per call; the UI drives it from its 100 ms timer. A second begin while a machine is draining or
syncing is refused with `CARDCLOSE_BUSY`, and both callers arm the machine before touching the shared SD quiesce gate,
so a refused power request cannot release a restart's quiesce (or the reverse). Taking over a finished machine kills a
leftover sync child. The WAL checkpoint runs after quiesce on both paths.

Tests: `ui/tests/cardclose_test.c`.

## Restart

`restart` owns the ordered reboot: quiesce SD access, stop readers, save the clock, run the shared **Card close**
(drain, sync, unmount), optionally arm flash mode, then reboot. The settings screen only shows the confirmation and the
row that starts it.

- `restart_begin(RESTART_UI | RESTART_FLASH)` returns 0 when the transaction starts.
- `restart_tick()` advances it; the UI drives it from a 100 ms timer while `restart_busy()`.
- Every system action comes through `struct restart_env`: drain, quiesce, readers, clock, unmount, spawn, wait, kill,
  flash arm, reboot and toast. `main.c` supplies the device adapters; the test supplies fakes.

Flash arming (`/dev/mem`, `0x10000000 + 0xCC`) lives in `restart.c`, not in a UI file. The settings table keeps the
"Restart to Flash Mode" row and its note.

Tests: `ui/tests/restart_test.c` (drain timeout, sync failure, sync timeout, flash arm failure and success).

## Player settings

`playerset` owns the fourteen Player setting senders and the frames they build: equalizer preset, DRE, gain, DAC
filter, replay gain, gapless, artist class, folder jump, track display, memory, max volume, balance, play mode and
favorite. The volume frame and its three senders also live here, so `outroute` calls `playerset_frame_volume()` instead
of rebuilding the frame.

- The senders are the `ui_set_*` entry points the screens already call; the frame builders take the value guards.
- `ui_reapply_audio()` is the order used after a route switch, with three retries 1500 ms apart.
- `struct playerset_env` carries the configuration, DAC-volume and quiet-window hooks; `main.c` supplies them.

Tests: `ui/tests/playerset_test.c`, plus the existing `outroute_test`, `dacvol_test` and `srcswitch_test`.

## Idle governor

`idlegov` owns the power-key, backlight and screen-saver decisions. The caller owns the state struct (`idlegov_t`) and
applies the decisions; the module reads facts and returns actions.

- `idlegov_powerkey_step()` and `idlegov_powerkey_pass()` handle a press, a wake and a foreign brightness change.
- `idlegov_screen_frame_step()` decides whether to send the Player's screen frame, including the inject deferral.
- `idlegov_blpoll_due()` sets the 250 ms backlight poll; `idlegov_saver()` walks the saver ladder and the screen-off
  limit; `idlegov_foreign_relevel()` decides when another owner's brightness has to be re-levelled.
- `IDLEGOV_TMAP_N` keeps the time-map size used by the saver.

Tests: `ui/tests/idlegov_test.c`.

## Transport commands

`transport.h` names the transport actions instead of spelling the frames at every call site:

- `ui_transport_command(UI_TRANSPORT_PLAYPAUSE | NEXT | PREV)` sends the one frame for that action.
- `ui_transport_click_command(clicks)` maps one, two and three clicks to play/pause, next and previous.
- The transport hex now lives only in `ipc.h` and `transport.c`. `ui_seek_to` deliberately stayed in `admit.c`: moving it
  would break `admit_test`'s link closure.

Tests: `ui/tests/transport_test.c`.

## Player view

`ipc` owns the Player link and the decoded state. The public state is a compact view; the evidence fields stay inside
the parser.

- `player_view_t` carries what the UI renders: title, artist, album, path, position, duration, play state, volume,
  ids, flags and change counters.
- `player_evidence_t` carries what only the parser and the play request need: raw ids and their validity, the
  playback token, the Player generation, the path and position sequence numbers, `player_confirmed` and
  `provisional`.
- `ipc_get_view(view)` and `ipc_get_now(view, evidence)` copy under the IPC mutex. `ipc_title_event` carries both.

Consumers that only draw a track use the view. `playreq`, `booksess`, the opus-title worker and the art identity use
the evidence where they need to judge freshness. Four exports with no callers were removed: `ipc_player_mode`,
`ipc_seed_state`, `ipc_send_cmd_unsafe` and `ipc_send_quiet`.

Tests: the existing `ipc_guard_test`, `ipc_tx_test`, `playreq_test`, `booksess_test`, `transport_test`,
`outroute_test`, `dacvol_test` and `srcswitch_test`, all rebuilt against the split types.

## Screens

`screenmgr` owns the lifecycle of every screen through one table in `screenmgr.c`:

```c
screen_def_t { create, refresh, visible, figure }
```

`screens_init` creates the roots and calls each `create`; `transition` calls the target's `refresh` and the
`visible` hooks (Tama, DAC). Adding a screen is one row plus its create function.

The interface is split:

- `screens.h` keeps the screen enum, the manager, and the helpers every module really uses (toast, header, clock,
  accents, backlight, playback plumbing): 94 declarations.
- `screens_ui.h` keeps the screen-owned create, refresh, open and setter declarations: 163 declarations. Nineteen
  modules include it; twenty modules that only use the shared interface do not.

## Now Playing fan-out

`nowplay` owns the change rules for the current-track view and pushes typed updates to the screens:

- `nowplay_publish(env, view, evidence, playing, visible, force)` compares the track sequence, the playing state, the
  path, the title and the artist, and calls only the sinks that need the change.
- `nowplay_invalidate()` forces the next publish (boot state change, returning from an app).
- The sinks are registered in `main.c`: now playing, home, progress, saver state, art, track, quick settings, song
  info and the Now Playing menu.

The main loop no longer keeps `last`, `last_playing`, `np_last_path`, `np_last_title` or `np_last_artist`, and it no
longer decides which screen to touch.

Tests: `ui/tests/nowplay_test.c` (first publish, unchanged view, sequence change, path change, title change,
playing change, invisible deferral, forced republish).

## Play request

The position-advance heuristic moved from `playstate.c` into `playreq.c`. `playstate.c`, `playstate.h` and
`playstate_test.c` are gone; the rule now lives with the only caller, next to the start-failure analysis that reads
the same samples. `playreq_test.c` covers the behavior.

## Command subprocesses

`command_spawn` owns every child process the UI starts. The interface is one spawn path, one bounded run, one bounded
capture, one async handle and one deferred reaper:

- `command_spawn()` and `command_spawn_io()` start a child in its own process group, with stdin on `/dev/null`, stdout
  optionally redirected, and every descriptor above the pass-through closed.
- `command_run()` waits up to a timeout and kills the whole group on expiry. It never blocks in `waitpid` on a child
  stuck in D-state.
- `command_capture()` and `command_capture_shell()` collect bounded stdout, report a truncation flag, and use
  non-blocking reads so a grandchild holding the pipe cannot stall the caller. The pipe stays open while the child
  runs, so a byte that arrives after the buffer filled exactly still sets truncation instead of reading as an exact fit.
- `command_spawn_lifetime()` starts a child that must die with the UI. `posix_spawn` cannot set `PR_SET_PDEATHSIG`, so
  this path uses `fork`, keeps its own process group and checks the parent after the call. It requires an absolute
  `argv[0]` and uses `execv`, because `execvp` is not async-signal-safe after `fork` in a threaded process. The
  `wpa_cli -a` listener uses it.
- `command_child_start()`, `command_child_poll()`, `command_child_abort()`, `command_child_exit()` and
  `command_child_len()` are the handle-based async path for work that must not block the main thread.
- `command_reap_sweep()` drains the single deferred pool, fed by `command_abort()`, `command_run_kill()` and
  `command_child_abort()`. `main.c` sweeps it from a 100 ms timer. Abandoned children are reaped when they exit and
  never waited on.

`bt.c`, `wifi.c`, `settings.c`, `power.c`, `ota.c`, `dacvol_sys.c`, `debug_ui.c` and `main.c` call this module and keep
no pid arrays of their own. `wifi.c` and `main.c` no longer import a capture helper from the Bluetooth screen.

Tests: `ui/tests/command_spawn_test.c` (exit codes, capture and truncation, timeout group kill, abort without blocking,
no zombie after a sweep, descriptor hygiene).

## Touch and rim gestures

`gesture` owns touch geometry, the rim-scroll state machine and screen gesture priority. It is pure C with no LVGL
include and no screen calls, so the feel rules can be tested on host.

- `main.c` fills a `gest_ctx_t` (screen role, point, monotonic time, keyboard and overlay state, scroller identity and
  scroll extents, swipe threshold) and calls `gesture_press()`, `gesture_move()` and `gesture_release()`.
- `gest_result_t` carries a typed action (`GEST_SAVER_WAKE`, `GEST_NP_SEEK_PRESS`, `GEST_RIM_COMMIT`,
  `GEST_ALBUM_OPEN`, `GEST_QUICK_OPEN`, `GEST_BACK` and so on) plus only the payload that action needs: scroll delta,
  overscroll, spring distance, album rotation and target object.
- Release is two phase: `gesture_release_seek()` tells the adapter whether the Now Playing seek consumed the gesture,
  and `gesture_release(seek_consumed)` returns the remaining routing. The adapter must keep that order.
- A saver wake press is consumed at press time, and the matching release is swallowed inside the module, so waking the
  screen cannot also fire a back or quick-settings swipe.
- A library letter tick is reported only for a rim move inside `RIM_ANG_LIMIT`. A rejected large jump updates the angle
  baseline without touching the letter overlay.

Tests: `ui/tests/gesture_test.c` (edge back, album wall drag, rim candidate and radial rejection, overscroll clamp and
spring, cover tap versus seek versus navigation).

## Cover art

`coverart` owns the full Cover art lifecycle, not just decoding. `ui.c` supplies a `coverart_want_t` and renders the
descriptor that comes back.

- `coverart_art_key()` builds the album key from album and directory, or the path itself for a book.
- `coverart_sync()` compares request identity (path, token, generation), owns the `title_ready` to `online_only`
  fallback, holds an already-applied key, and returns `IDLE`, `HOLD`, `LOADING` or `CLEAR`.
- `coverart_take(online_art, ...)` returns the next `SHOW` or `CLEAR`, and the two-slot `/tmp/{cover,thumb,backdrop}%d.bmp`
  ping-pong lives here, so a slot is never handed out while it is displayed. It takes the current online-art setting, so a
  setting change applies to a request already queued.
- `nowplay_art_applied()` marks an applied art generation. The next `nowplay_publish()` runs the art, track and menu
  sinks once for it, which replaces the hand-rolled `home_set_art_src` / `home_set_backdrop` / `saver_set_track` /
  `npmenu_set` fan-out that used to sit in `main.c`. An apply that happens inside the `view` sink is caught after that
  sink returns and forces one republish, so the art cannot be published before the screen has the new track.

`ui.c` keeps the LVGL objects and the loading or clear rendering only. `main.c` no longer polls `ui_take_art_applied()`.

Tests: `ui/tests/coverart_test.c`, `ui/tests/nowplay_test.c` (key rules, slot ping-pong, online retry, applied-art
republish, invisible deferral).

## Database core and playlists

`mdb_core` owns the SQLite handles, the injectable database path, the SD access lease, WAL mode, the busy-timeout
policy, the schema bootstrap and savepoints. `playlistdb` owns custom playlists, registry sync and M3U import/export,
including the in-memory suffix index.

- `mdb_core_set_path()` is accepted only before a handle opens, so a host test points the real object files at a temp
  database instead of macro-overriding `sqlite3_open_v2`.
- The four handles and their read/write leases stay behind `mdb_core_*` accessors; feature modules do not open SQLite
  themselves. The queue handle has its own mutex and `FULLMUTEX`, and the song-info worker uses the read-only handle.
- `mdb_core_ensure_indexes()` is idempotent and re-runs after a scan creates `SONG`, so the trimmed-album, coalesced
  owner, suffix and stock-queue indexes do not wait for a UI restart. Index DDL failures are logged.
- `playlistdb` runs the M3U walk on a worker, builds one suffix index per import, reuses its prepared statements, and
  keeps `BEGIN IMMEDIATE` around the writes only.
- `musicdb.c` keeps the library index and search, plans and Up Next, audiobooks and the reserved slot, cover art accent
  and prewarm, the UI read snapshot and PEQ presets. `mdb_checkpoint()` uses `TRUNCATE` and is called after quiesce.
- `musicdb.h` includes `mdb_core.h` and `playlistdb.h`, so existing callers keep their names.

Tests: `ui/tests/mdb_core_test.c`, `ui/tests/playlistdb_test.c`, `ui/tests/m3u_test.c`, `ui/tests/uiread_test.c`. The
`#define sqlite3_open_v2` plus `#include "../musicdb.c"` hack is gone; every one links normal objects.

## Playback start

`playctl` owns the transaction between a song, playlist, plan, queue row or book and the Player. `ui_play_list`,
`ui_play_favorite`, `ui_play_playlist`, `ui_queue_jump`, `ui_play_plan`, `ui_play_song_by_path` and `ui_play_book` all
live here, behind one header instead of three.

- `ui_play_book` snapshots the book single-mode flag and the previous Player play mode. It sets single mode to 1 and
  sends mode 4, and if the reserved-slot play fails it sends the previous mode back and restores the flag before
  returning.
- The reserved-slot reset sequence exists once in `prepare_reserved()`, shared by a playlist start and a `list_type`
  of 5 plan start.
- `struct playctl_env` carries admission, toast, book resume and end-of-chapter control, the book session handoff,
  work-mode read and play-mode send, migration, the playreq calls and the mdb lookups. `playctl.c` does not include
  LVGL.
- `screens.h` includes `playctl.h`, so the caller modules keep their existing calls.

Tests: `ui/tests/playctl_test.c` (successful list start, book failure rollback, book success handoff, reserved reset,
admission rejection).

## Wi-Fi supervision

`wifisup` owns Wi-Fi radio policy and the DHCP lease state machine. `wifi.c` keeps the LVGL picker and info screens
and sends user actions.

- Boot reconciliation decides whether the radio may come up against the saved radios, the Player config and
  Bluetooth priority, with the same settle, give-up and window timings.
- The lease machine keeps the five phases (`NONE`, `RELEASE`, `ACQUIRE`, `READY`, `FAILED`), the 100 ms fast poll and
  4 s idle backoff, the 250 ms connect poll, the 5 s supervise cadence and the 30 s re-up guard.
- A persistent `FAILED` state backs off from 1 s to 30 s, and the `wpa_cli -a` listener respawn backs off on repeated
  quick exits, so a broken association cannot capture status or respawn a helper ten times per second. A user intent
  change and a `READY` transition reset the backoff.
- An already-valid boot or restart lease enters `READY` without a release. An idle `udhcpc` gets `SIGUSR1` on first
  association. A `wpa_cli` `DISCONNECTED` during release or acquire moves to `FAILED`, and `CONNECTED` retries.
- `struct wifisup_env` carries the clock, config, radio status and actions, capture and run, IPv4, signals, the event
  helper and the UI hooks. `main.c` supplies the Disc adapters; `wifisup_test` supplies fakes and a fake `/proc` and
  rfkill tree. The Disc adapter runs `wifi_down.sh` synchronously with a 2 s bound, so the next supervise tick sees the
  radio actually down and does not start a second teardown.
- The `wpa_cli -a` event listener is spawned with `command_spawn_lifetime()`, so it keeps its own process group and
  dies with the UI instead of surviving a crash and feeding duplicate lease events.

Tests: `ui/tests/wifisup_test.c` (boot lease acceptance, network switch release and acquire, `SIGUSR1` wake, fast poll
and backoff, event transitions, Bluetooth priority, connectivity verdict).

## Boot splash and startup order

`splash` draws the Miku animation on `lv_layer_top()` for at least 1 s and fades it over 250 ms.

- `splash_start()` runs after `theme_init()` and `bootstate_start()`, and before `screen_show(start)` and the first
  `lv_refr_now(NULL)`. The first composited frame therefore contains the opaque splash, and no Home pixel reaches
  `/dev/fb0`. The relaunch path still skips the splash.
- `splash_ready()` is called after the first main-loop `lv_timer_handler`. `splash_should_fade()` requires the minimum
  time, that readiness call and `!bootstate_starting()`, so the splash cannot disappear before the UI can paint.
- `splash_active()` stays true through the fade. While it is true the main loop holds `wifisup_supervise()`, and the
  SD gate defers coldplug, art retry, cover art prewarm and Album Wall prewarm seed, polling in the meantime. The art
  timer is paused and resumed with one immediate poll after the fade. The hold survives the idle-pause resync, and the
  resume waits until the screen is on.
- The watchdog disarm, the first-frame log, the status poll and `hwclock -s` are not deferred.

Tests: `ui/tests/splash_test.c` (the fade predicate: minimum time, readiness and boot state).

## Build and test harness

`ui/tests/Makefile` declares each host test once: `TESTS += name`, then `name_SRCS`, optional `name_DEPS`, `name_DEFS`,
`name_OBJS`, `name_PRE` and `name_POST`. One `$(eval $(call TEST_RULE,...))` expands that into an explicit build rule;
the `run` prerequisite list, `run` itself and `clean` all derive from `TESTS`. Adding a test is one block, not four
hand-edited lists.

The rule must stay an `eval` template. A static pattern rule such as `$(TESTS): %: $($*_SRCS)` parses with an empty
`$*`, so it silently produces empty prerequisites and binaries never rebuild on source changes.

Temp roots are per test under `ui/tests/.tmp/<test>/`, so two checkouts can run the suite at the same time. Two
exceptions are forced by production code: `card_test` needs an absolute `PATH` entry, and `coverart_pipeline_test`
must stage on `/tmp` because `art.c` renames across devices, so its root is keyed per checkout by a hash.

`ui/Makefile` builds the device source list as a sorted wildcard minus an explicit nine-file exclusion set (seven
standalone host tools with their own `main()`, the profiling shim `prof.c`, and `sqlite3.c`). The source set is
unchanged; the sorted link order changes the binary bytes with no behavior change.

## Verification

Host tests:

```sh
make -C ui/tests run
make -C ui/tests check
```

`run` builds and runs the C tests; `run-py` runs the Python guards; `check` is both. The UI itself builds with the
mipsel-musl toolchain (`make -C ui mq_ui`). Without that cross toolchain, every UI source is checked with the host
compiler in syntax-only mode against the vendored LVGL and FreeType headers, with
`-Werror=implicit-function-declaration`.
