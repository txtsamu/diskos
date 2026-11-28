# Changelog

All notable changes to diskOS are documented here.

Entries follow the Keep a Changelog format, with Added, Changed, and Fixed categories where applicable.

## [Unreleased] - txtsamu/diskos `dev`

Changes in this fork since 1.2.1. Flashed and checked on a Snowsky Disc running V2.57.

### Added

- **Animated boot splash (`ui/splash.c`, `ui/splash_miku.c`, `ui/splash_miku.h`).** The drawn-disc intro is
  replaced by a four-frame chibi Hatsune Miku animation on a seamless black background: 720 ms per cycle, a 250 ms
  fade, and at least 1 s on screen. The frames are compiled into the binary as LVGL image descriptors, so the splash
  reads no files at boot, and it closes as soon as the UI reports ready.
- **USB Audio confirmation & charger guard (`ui/modes.c`):** Tapping **USB Audio** in Working Mode checks
  `vbus_external_input()` first; if a charger or computer is connected, a warning modal blocks the switch until unplugged.
  Otherwise, a confirmation modal (*Cancel* / *Switch*) reminds you to make sure an external USB DAC is connected before
  powering OTG 5 V.
- **Working Mode switching spinner (`ui/modes.c`, `ui/main.c`):** Switching modes now displays a full-screen solid black
  blocking overlay with a centered animated spinner and live per-mode status text (*Leaving ...*, *Enabling USB DAC...*,
  *Powering USB DAC...*, *USB DAC connected*, etc.) instead of overlapping bottom toasts, absorbing taps until the
  transition settles.
- **USB Debug** row in the Working Mode picker (Quick Settings > source): puts the USB-C port into a diskOS-owned CDC-ACM
  gadget with a root serial shell (`/dev/ttyGS0` on the Disc, `/dev/ttyACM0` on the computer). It is an overlay on Local
  Playback: playback keeps going, no Player frame is sent, it is not saved and never restored at boot, and leaving it runs
  the same ordered exit as the other USB modes (gadget removed, then the next mode). The row shows the command to run on the
  computer. Needs the new `diskos-debug.sh` (`usb-on`, `usb-off`, `usb-status`), which ships in the image, so it takes a flash.
  USB Ethernet (ECM/RNDIS) was asked for and is not possible: the Disc kernel has no such gadget function (`docs/USB_DEBUG.md`).
  Not yet checked on a flashed image or with USB DAC / USB Storage entered afterwards.
- **Headset click gestures** for USB Audio: a USB IEM or DAC with a single button now maps one click to
  play/pause, two clicks to next and three clicks to previous. Dedicated next, previous and volume keys
  still act at once. Play/pause lands about 350 ms after the click while diskOS waits for more clicks.
  Not yet checked with a real USB IEM or DAC on the normal build.
- **Pet** app on the Apps page: a Tamagotchi-style virtual pet (Agumon line) that lives in real
  time, with Feed, Play, Clean, Sleep and Heal, mood and sickness, and a Digi-Egg to start over.
- **Persistent debug** checkbox in Debug Mode: keeps Wi-Fi on and re-enables SSH at every boot.
- Debug Mode now shows the key-only SSH on port 2222 (the development login that starts at boot
  while an `authorized_keys` file is installed), whether Debug access is on or off, with a
  checkbox to stop and start it. Disable does not touch it. Stopping it also releases the `/root`
  bind mount (`diskos-debug.sh key-off`); it is runtime only, so it starts again at the next boot.
- **Persistent clock**: the last good time is kept in `/usr/data/diskos_time` and restored when the
  clock comes up wrong after the RTC lost power or `hwclock -s` did not apply, with a log line for
  every decision.
- USB DAC and USB Audio fixes from the earlier fork builds: the ordered exit with a host attached,
  the DAC volume set outright after entering the mode, and USB Audio waits for the DAC to appear.
- Power off in Settings > System (and an opt-in Quick Settings tile), a command guard that refuses
  destructive player opcodes, and an option to block FiiO update checks.

### Changed

- **Boot splash paints before the first Home frame (`ui/main.c`, `ui/splash.c`, `ui/splash.h`).** `splash_start()` now
  runs before `screen_show()` and the first `lv_refr_now()`, so the Home screen no longer flashes for about a second
  on a cold boot. The splash waits for the first main-loop frame and the end of the boot state before fading, and
  Wi-Fi supervision, SD coldplug, cover art prewarm and the art poll are held back until it closes, which removes the
  animation stutter.
- **Process, Wi-Fi, playback, gesture, artwork and database policy now live in their own modules.** `command_spawn`
  owns bounded capture, async handles and one deferred reaper, which deletes four duplicate pid pools and stops
  `main.c` and `wifi.c` importing a shell-capture helper from the Bluetooth screen. `wifisup` takes the radio and
  DHCP lease state machine out of the LVGL Wi-Fi screen. `playctl` owns playback start and restores book single mode
  when a book start fails. `gesture` owns touch and rim-scroll routing, `coverart` owns art identity and slot
  ping-pong, and `mdb_core` plus `playlistdb` split the database core and M3U code so host tests link normal objects
  instead of including `musicdb.c`. No screen, setting or gesture changed.
- **Faster startup and Working Mode settles (`ui/main.c`, `ui/modes.c`).** The deferred IPC connect retry now
  starts at 250 ms and makes 40 quick attempts before backing off (it used to start at 1 s and double immediately),
  and the boot-state poll runs every 100 ms (was 200 ms). A successful Working Mode switch holds its status line for
  500 ms after the spinner closes; only a failure keeps it for 1.2 s.
- **Terminal theme Now Playing header (`ui/theme_kits.c`, `ui/home.c`).** The top status line now shows the battery
  level and a charge mark instead of "> playing" or "> paused"; the play/pause state stays on the transport button,
  whose glyph is updated as before. The transport row uses uniform 56 x 44 boxes with the glyph vertically centred,
  and the title block, seek bar, times and shortcuts moved up a few pixels to match.
- **Online lookups now reuse HTTPS connections.** Cover art, lyrics, weather, the update check and OTA
  downloads use one in-process libcurl + mbedTLS stack instead of spawning `wget` per request. The
  build fetches pinned libcurl 8.11.1 and mbedTLS 3.6.2 tarballs, checks their SHA-256, and links
  them statically; `mq_ui` grows by about 1 MB. OTA downloads now write in-process with the same size
  cap, stall timeout and cancel. Flashed and verified on a V2.57 Disc (`1f68167`).
- **Composition root split**: six modules came out of `ui/main.c`, each with its own host tests. `card` owns the card's
  physical facts and mutations (mount with the filesystem preference, the release-ladder unmount that asks the Player and
  retries for up to 4 s, the flush, and the boot-time cold mount with its export rollback); `cardclose` owns the drain,
  sync and unmount steps that power off and Restart share, with one set of timeouts (the drain is unified at 10 s; it was
  8 s in power off and 10 s in Restart); `playerset` owns the fourteen Player setting frame senders and the reapply
  order, and the volume frame is built in one place (outroute no longer repeats it); `transport.h` names the play/pause,
  next and previous commands, so the transport hex literals now live only in `ipc.h` and `transport.c`; `idlegov` owns
  the power-key, backlight and saver poll decisions. `ui/main.c` keeps only wiring. Behavior is unchanged apart from the
  unified drain timeout; host-tested only, not yet checked on a flashed Disc.
- **Build harness**: adding a host test is now one declaration block in `ui/tests/Makefile` (name, sources, optional
  defines) instead of four hand-edited lists; the run, clean and prerequisite lists all derive from it. Test temp roots
  moved from the shared `/tmp/diskos_cfgtest` directory to a per-test directory inside the checkout, so two checkouts can
  run the suite at the same time (the cover art pipeline is the one exception: it must stage on `/tmp` and is keyed per
  checkout). `ui/Makefile` builds the device source list by glob with an explicit nine-file exclusion set. The sources
  are unchanged; only the link order is now sorted, so the binary bytes differ from the previous hand-written order.
- Working Mode: every switch between two modes other than Local Playback now goes through Local Playback by itself, with the
  usual toasts: USB DAC to Bluetooth Receiving or USB Storage, Bluetooth Receiving to USB DAC, USB Storage, USB Audio or USB Debug,
  and any of them to the USB Audio row (which used to say "Return to local playback first"). Leaving USB Storage restarts the UI,
  so the chosen mode (USB DAC, Bluetooth Receiving, USB Debug or USB Audio) is saved once (`src_pending`) and entered about 15
  seconds after the restart, or dropped with a toast after two minutes. Local Playback to a mode, a mode to Local Playback and
  the USB Audio route to Local are unchanged. Host-tested only; not yet checked on a flashed Disc.
- Settings: the long Display and System pages are split into short group pages (Display > Screen & Saver,
  Player & Lists, Home & Swipes; System > Time & Language, Power & Sleep, Volume Keys, Library, Updates, About), and
  the online lookups moved to Network. Nothing was removed and no saved setting changed; see docs/SETTINGS_TREE.md.
- Dev images: `S99usbserial` no longer re-binds the serial gadget every 2 s. It runs `diskos-debug.sh usb-on` once at boot (three
  tries) and exits, so USB Storage and USB DAC can bind the port; a dev image still starts with USB Debug on.
- Terminal theme Home: the banner is gone, the date sits centred under the clock, the layout has
  more room, the cursor blinks like the title cursors and the prompt reads "$ now playing".
- Working Mode: USB Audio is listed under Local Playback, and the USB Audio and USB DAC
  descriptions fit on one line ("Be a DAC for a phone or PC").
- USB Audio waits up to 20 seconds for the DAC (was 8), which a cold boot needs.
- The output route, source and Bluetooth sink frames now go through one module (`outseq`) with host
  tests. The frames and their order are unchanged.
- Full-screen art closes on any swipe, not only on a tap.
- Round-glass geometry for the lists and keyboards, and the screen-slide edge hairline is drawn
  only while a slide is in progress.

### Fixed

- **Library and database audit fixes (`ui/scanner.c`, `ui/mdb_core.c`, `ui/musicdb.c`).** The scan thread now frees
  `g_rows`, `g_cues` and `g_isos` under `g_mu` before clearing `g_active`, so a new scan cannot race the teardown;
  CUE sheets are read into a buffer sized from `fstat`, and the first scan creates the album, artist, album-artist,
  genre and playlist-name indexes. The song-info worker reads through `mdb_core_db_ro()` instead of the main handle.
  Index creation is idempotent and re-run after a scan, with expression indexes for `trim(ALBUM)` and
  `COALESCE(ALBUM_ARTIST,ARTIST)`, plus the stock `LIST_SONG_0`, `LIST_SONG_3` and `PEQ` cleanup indexes. The queue
  handle is mutex-protected and opened `FULLMUTEX`, `mdb_core_close()` uses `sqlite3_close_v2()`, PEQ writes are
  transactional, subtrack planning batches its path lookups, and `mdb_checkpoint()` uses `TRUNCATE` and logs failures.
- **Wi-Fi, Bluetooth and network timeouts (`ui/wifisup.c`, `ui/bt.c`, `ui/http.c`, `ui/ota.c`).** A persistent DHCP
  `FAILED` state now backs off 1 s, 2 s, 4 s, 8 s, 16 s and 30 s instead of capturing `wpa_cli status` every 100 ms,
  and the `wpa_cli -a` listener respawn backs off on repeated exits. Every `bluetoothctl` call has a finite timeout
  (2.5 s to 20 s), the scan worker owns `g_scan_running`, and enable/disable is serialized with a generation marker so
  a late teardown cannot kill a new enable. HTTP requests without an explicit timeout get a cap-scaled deadline
  (`max(60 s, cap / 8 KiB/s + 60 s)`) and a 1 KiB/s low-speed floor, DNS and TLS sessions are shared across request
  threads, and the OTA verifier gets a 120 s deadline instead of none.
- **Lifecycle, settings and playlist audit fixes (`ui/cardclose.c`, `ui/restart.c`, `ui/power.c`, `ui/settings.c`,
  `ui/playlistdb.c`).** `cardclose_begin()` refuses a second drain/sync and callers arm it before quiescing, so a
  shutdown during restart (or the reverse) no longer strands a `sync` child; WAL checkpoints now run after quiesce on
  both paths. Returning to Automatic writes the RTC in UTC before removing `localtime`, and a failed theme reload
  restores the previous zone and RTC. The M3U import runs on a worker with a completion toast, builds one suffix index
  per import, reuses its prepared statements, sizes its buffer from `fstat`, and keeps `BEGIN IMMEDIATE` around the
  writes only. Missing `lv_timer_create()` results are handled.
- **Remaining audit fixes (`ui/theme_kits.c`, `ui/netart.c`, `ui/ipc.c`, `ui/sdio.c`, `ui/config.c`,
  `ui/command_spawn.c`, `ui/coverart.c`, `ui/folderbrowser.c`, `ui/dacvol.c`, `src/launcher/diskos_launch.c`,
  `tools/tinj.c`, `src/usbboot/usbboot.c`, `ui/touchcap.c`, `ui/touchdisc.c`, `diskos_installer/`).** The Bauhaus row
  decor is linear instead of O(n²). Net art ages future timestamps as expired and prunes outside the file lock; IPC
  receive uses `poll` and the transmit queue backs off; the SD mode lock and config writes no longer hold their mutex
  across fsync; `command_spawn_lifetime()` rejects relative paths and uses `execv`, and the reap pool is larger. Cover
  art foreground decode waits for a same-key prewarm, the folder browser batches ISO presence checks, and DAC volume
  recovery is capped. The launcher log write is clamped, the touch injector flips to `359 - x`, elapsed times use
  `CLOCK_MONOTONIC`, and the installer and flash helpers close files before unlinking.
- **Post-merge regressions from the module consolidation (`82ffa18`).** Bounded capture no longer reports an exact fit
  when the buffer fills exactly and another byte follows: the pipe stays open on `EAGAIN`, a late byte sets the truncation
  flag, and `pipe2(O_CLOEXEC)` replaces the plain pipe. `command_run()` fails at once on `ECHILD` instead of spinning to
  its timeout, blocks `SIGALRM` across the abort, and `spawn_at()` keeps the pass-through descriptor at fd 3 when it
  starts there. The art timer stays paused through the splash instead of the idle-pause resync resuming it, the art resume
  waits for the screen to be on, `coverart_take()` reads the current online-art setting instead of the value captured when
  the request was queued, and a rim letter tick only fires inside the angular limit. An art apply inside the `view` sink
  now republishes once instead of being dropped, and clearing art only signals a publish when something was actually
  cleared, which removes a feedback loop. Flashed to the V2.57 Disc, and the installer verified the written image:
  image md5 `04d80ed4a854157f81e109f36f40a37b`, UI md5 `21c3f99ca03d054b72a3a5526555fce7`, size 5528880. The
  running UI after the first boot is still to be checked.
- **USB Audio & multi-step mode switch polish (`ui/outroute.c`, `ui/srcswitch.c`, `ui/main.c`):**
  - Faster USB Audio bringup: skips the 500 ms `OUT_QUIET_MS` wait when already paused, polls `/proc/asound/card1/usbid`
    every 100 ms (was 250 ms), and reports `"USB DAC connected"` as soon as the card enumerates while keeping the 1 s settle
    before resuming playback.
  - Leaving USB Audio for Local Playback now stays paused (`OUTROUTE_MODE_STAY_PAUSED`), preventing `seek` + `PLAYPAUSE`
    from racing `mq_player`'s ~1.15 s `0642 0` host teardown.
  - Suppressed the spurious volume HUD popup during mode/output switches and for 2 s after `dacvol` returns volume control
    to the Player.
  - Reset `g_tx.started_at` on each leg of a multi-step transition (`leave_tick`, `dac_exit_tick`, `dbg_exit_tick`,
    `pending_tick`) so `tx_tick()` no longer times out 200 ms into the second leg and falsely reports Local Playback while
    USB DAC is still coming up.
- **Wi-Fi connect & boot lease speed (`ui/wifi.c`, `1f68167`).** Accept an already-valid initial boot/restart
  DHCP lease (`g_lease.epoch == 0 && o->ip == 1 && o->idle`) instead of force-dropping it with `SIGUSR2` and
  re-acquiring from scratch; wake an idle/sleeping `udhcpc` immediately with `SIGUSR1` on first association
  with no IP; include `LEASE_NONE` in the 100 ms fast-poll path (with backoff to 4 s when idle); and reduce
  `conn_poll_cb` from 1000 ms to 250 ms. Network switches (`epoch >= 1`) still release and re-acquire DHCP.
- **SQLite WAL mode (`ui/musicdb.c`, `ui/scanner.c`, `ui/power.c`, `ui/settings.c`).** Enable
  `PRAGMA journal_mode=WAL` on `song.db` with `PRAGMA wal_checkpoint(PASSIVE)` on power-off and UI restart.
- **Audit sweep across the 25 reliability categories in `claude-research/2026-11-28-codebase-audit.md`.** Fixed a
  crash on Opus files with unreadable tags (`tags == NULL` reaching `tags + 8` with a `len - 8` underflow), stdio in a
  `SIGALRM` handler and stdio after `fork` without `exec`, the launcher's pinned-PID data race, unsynchronized reads of
  the config array, un-reaped children on power-off/restart/app close, duplicate cover decodes and the decoder mutex
  held across the external `diskos-artdec` child, and SD probes under the IO mutex. The scanner now parses tags and
  CUE/ISO metadata outside the write transaction and commits in short batches; writes use `BEGIN IMMEDIATE` with a
  rollback on every error path; missing playlist, album/artist/genre and play-stat indexes are created once on first
  open; playlist and subtrack lookups are batched. HTTP fetches bound retries and wall-clock time, `read_file` opens
  then `fstat`s, retry loops back off, DST drift is corrected from the saved offset, and widget timers use
  `CLOCK_MONOTONIC`. The installer closes its writer, image and state handles on every path and reaps the
  sleep-inhibitor child. Host suites, ASan/UBSan tests, mipsel musl build and mask-ROM flash verified on V2.57 (`1f68167`).
- **The microSD card is unmounted before power-off and before Restart.** Neither path called `umount`, so the kernel
  never cleared the FAT clean bit and the next boot could report `Volume was not properly unmounted`. The stock player
  keeps the last track open, so a plain unmount returns `EBUSY`; diskOS now asks the player to release the card through
  its own USB Storage path, retries for up to 4 s, falls back to a lazy detach, and flushes the block device with
  `fsync`. A failed unmount never blocks the shutdown. A card that was already marked dirty needs one `fsck.vfat -a` or
  an equivalent flag clear, because the kernel refuses to clear an already-dirty volume.
- **No more failed exFAT probe at boot.** diskOS used to try `exfat` first and fall back to `vfat`, which logged four
  `exFAT-fs ... failed to mount! (-22)` lines per boot. It now reads the boot sector and tries the detected filesystem
  first, keeping the old order for an unknown signature.
- **Shuffle** no longer sends a start index past the Player's queue. A stale library count could make `mq_player` loop forever
  rebuilding `LIST_SONG_3` and querying `POS_ID 0`, with no audio until a reboot. The start is clamped to the Player's
  `LIST_SONG_0` count and falls back to 1 when that count is unavailable.
- **Durations** are read for CBR MP3 files with no Xing/Info or VBRI header, and for Opus files whose tags and first audio
  packet share a page, whose page has granule 0 while a packet is pending, or whose packets exceed 5760 samples. A Rescan
  Library now fills every row; before, those files stayed at 0:00.
- A failed Custom EQ read keeps the previous curve and slot on screen and refuses editing until a later read succeeds, with an
  "EQ read failed, try again" toast. Before, a failed read showed a flat placeholder. The curve and its parametric check are read
  together from one database snapshot (ported from upstream 1.2.2). Custom EQ is still view-only on V2.57.
- Choice lists (Theme, Language, Saver Style, Equalizer) open with the saved choice in view, and keep their place after a pick
  instead of jumping back to the first row (ported from upstream 1.2.2; a 21-preset Equalizer made it obvious).
- After leaving USB Audio the internal output is no longer quieter: the Player re-initialises the DACs on the way back and Gain, DRE and DAC Filter fell back to their defaults, so diskOS sends them again once the route is back on the internal DAC
- Apps has an Equalizer tile that opens the preset list, and Equalizer in Settings is a list of presets to pick from instead of a
  left/right cycler (as in upstream 1.2.2)
- Settings > Audio > Max Volume has round left/right buttons that lower or raise the cap by 10, and a round slider knob
- Quick Settings shows the battery level (and a charge mark while charging) at the bottom
- USB Audio (external USB DAC output) is now in the normal build on V2.40 and V2.57. The Working Mode row no longer
  needs `-DDISKOS_TEST_OUTPUTS`; SPDIF Output remains a test-build setting.
- USB Audio: the volume keys did nothing when Double click was set to Switch Track. A single click now adjusts the DAC volume
  whatever the double-click action is, a double click stays a track skip without nudging the volume, and holding a volume
  key repeats the change on the DAC when Long press is set to Adjust Volume
  (`docs/USB_AUDIO_VOLUME.md`). Long press is not handled on USB Audio and the key codes for it are not verified.
- Changing the theme while on USB Audio kept the route but then re-ran the whole USB Audio switch
  15 seconds later and paused the music. The route is now carried over at startup and the
  resume-autoplay pause is skipped on a theme relaunch.
- The Vinyl disc on Now Playing turned square on some themes once the cover loaded.
- The Pet's Feed and game panel was see-through on the Terminal theme.
- The Bluetooth info screen showed stack garbage when the Name line had no value.

### Removed

- Last.fm scrobbling.

## [1.2.1] - 2026-10-14

Adds Ogg Opus support and Windows installation, updates the installer experience and
startup animation, and fixes text, playback, Wi-Fi, screen wake and app-update handling.

1.2.0 users can install the signed app update from Settings > System > Update diskOS
if updates are allowed. Fresh installs and older versions use the installer.
App updates do not replace the boot install script. Fixes marked "Requires a full
flash" need the complete 1.2.1 installer.

### Added

- [Public website](https://b0hemia.github.io/diskos/) with screenshots, a feature tour
  and installation links.
- Ogg Opus support for .opus, .oga and .ogg files: the scanner reads their tags and
  available lengths, and playback uses the Disc's stock player. When the player's
  title is empty or matches the filename, diskOS reads the file's TITLE tag and
  uses it when the read succeeds. If tags are absent or unreadable, the player's
  title is retained. Lengths the scanner cannot read remain unknown.
  The resolved title also reaches the current Up Next row, Song Info, lyrics and
  online artwork searches, and Last.fm.
- Playback progress around Home's now-playing border in the halo theme.
- Settings > System > Old tags: Auto / Western / Cyrillic for legacy music tags and
  CUE-sheet text. Auto is the default and guesses CP1251 Cyrillic; Western keeps
  Latin-1 decoding, and Cyrillic selects CP1251. Use Rescan Library after changing
  it. Valid UTF-8 and UTF-16 tags are unchanged.
- Windows 10/11 x64 installer support. Extract the complete
  `diskos-installer-windows-x86_64.zip` and open `diskos-installer.exe`.
  Keep `_internal`, `RECOVERY.txt` and the other files together. The program is
  unsigned; Windows SmartScreen may warn on first run.
- A Ready checklist before image preparation, with flash-mode detection, USB driver
  or permission hints, the firmware choice and installer tools. It shows items
  needing attention and a Refresh action. When no Disc is found, it explains how
  to power off, hold Volume Down and connect USB; the screen stays black.
  Checklist warnings do not block the install. Firmware and actual USB access
  are checked before flashing.
- A confirmation screen listing the firmware base, duration and update choice.
  Begin flash stays disabled until the acknowledgement is ticked.

### Changed

- The Default theme is now called halo.
- The installer on Windows, macOS and Linux uses the website's diskOS wordmark,
  Archivo and Michroma display lettering, a disc illustration, quieter sections
  and a rose primary button. Dynamic text uses the system font; no fonts are
  installed on the computer. Dev is under Advanced.
- The installer has dedicated preparation, flashing and result views. Flashing
  shows elapsed time, progress and a reminder to keep the Disc connected and
  computer awake. Details opens the log. Success explains the next step; errors
  show the code and recovery action. An unknown flash result shows the 25-minute
  wait and offers no Back action.
- The installer layout is compact for 1366x768 screens. Taller content scrolls
  inside the window, and result-screen Back and Close buttons remain outside
  the scrolling content.
- Restore stock firmware uses the saved stock image and offers a firmware ZIP
  picker only when no saved image is found. For a damaged saved backup, use
  `restore-stock --firmware <zip>` to rebuild it from matching stock firmware.
- Remove installer data clearly describes host cleanup. It removes saved state
  and owned GUI logs, while keeping the app and Windows USB driver binding.
  It does not remove diskOS from the Disc.
- A new startup animation: a light splits into two spectra across the disc,
  the diskOS wordmark appears in the hub, and the hub opens to reveal the
  interface. It lasts about 2.4 seconds; the glow follows the theme's accent.
  The wordmark uses Archivo, matching the website and installer.
- Settings > Display > Disc Colour is removed. It controlled only the previous
  startup drawing; the new animation uses the theme's accent.
- Theme details extend through lists, empty states, missing artwork and
  screensaver song displays: hi-fi's amber row lights, bauhaus's geometric
  bullets, blueprint's figure numbers and drafting marks, stone's pebble
  controls, and zine's tape and pressed-row underlines.
- Something has a blinking clock colon, dot arrows and a dotted Now Playing
  progress ring. Terminal has a blinking header cursor, aligned playlist
  durations and a highlighted Now Playing label in Up Next. Hi-fi uses bezel
  ticks for progress; stone uses a fading progress arc.
- Bauhaus Now Playing fills the left half with artwork, uses sharper covers
  when available and gives queue position its own line.
- Screensavers show song text while playing and hide it when paused. The Analog
  dial is smaller and higher. Vinyl hides song labels while showing a cover
  and keeps fallback text when no cover is available.
- Unchanged song and clock text no longer causes repeated text and layout work.
  Now Playing title scrolling stops off screen, and Vinyl rotation stops when
  there is no cover. With Covers only selected, idle cover preparation waits
  for work instead of waking every second.
- Screen-off drawing is paused and repainted before the backlight returns.
  Cover Flow and the Library scroll-letter timer stop checking when idle.
  Library row loading pauses on other screens and resumes on return.
  Sliding screens avoid repainting areas already covered by the moving panel.
- A-Z jumps wait for their target rows without building the remaining list
  at once; manual scrolling cancels a pending jump. Large playlists build
  rows incrementally. Folders are read in the background.
- Cover Flow prepares missing covers in the background, uses placeholders
  until they are ready and releases its cover memory after leaving.
  Library buffers are allocated as needed rather than all at startup.
  Album track-order reads are batched when possible, and artist queue
  membership checks use less work.
- Rescans skip embedded artwork when reading tags and look up existing files
  more efficiently. Cancelling or failing a rescan no longer forces an
  otherwise healthy library to reload.
- Unchanged settings and playlist records avoid unnecessary writes. Playlist
  counts are read together, and Last.fm avoids repeatedly rereading its queue
  just to count pending scrobbles.
- Wi-Fi checks back off while a connection remains down and return to faster
  checks after activity, wake, network recovery or a Wi-Fi setting change.
  Weather skips background downloads while offline, fetches after reconnecting
  and backs off repeated connected failures.
- Weather requests now use HTTPS.

### Fixed

- Keep or Go back is not asked again after changing theme, appearance, text size
  or language. A failed save leaves the question open for retry.
- Later app updates can complete their trial after an earlier update was kept,
  instead of rolling back because the running-build record outgrew its buffer.
- After confirmed playback, failed update-health saves are retried for a few
  minutes rather than abandoned after one attempt.
- A build previously rolled back on this Disc is refused before its bundle
  downloads, with an explanation.
- The boot install script no longer performs installation during shutdown.
  Requires a full flash.
- The 1.2.1 system image refuses saved app updates below its update limit.
  An app update does not change that image limit. Requires a full flash.
- Keeping an update waits until the previous saved version has actually been
  moved aside. If that move fails, the update remains on trial instead of
  being moved inside the previous version's directory. Requires a full flash.
- If a trial start cannot be recorded, that boot uses the previous accepted
  or flashed app and leaves the trial for a later start. Requires a full flash.
- A proven healthy update remains on trial if saving its approval fails,
  with promotion retried on a later start. Requires a full flash.
- On startup, an install log larger than 64 KB is trimmed to its newest
  300 lines. Requires a full flash.
- The boot installer removes its spare rejected-app copy after verifying
  the installed app, freeing space for updates. Requires a full flash.
- Returning from Now Playing to top-level Songs, Albums, Artists or Genres
  no longer rebuilds the list.
- Installer console output uses readable replacements for characters the
  terminal cannot display.
- Missing or unloadable firmware-decryption dependencies stop the installer
  before firmware work with E105 and corrective instructions.
- Unknown flash results explain the required wait: leave the Disc powered
  and connected, and the computer awake, for at least 25 minutes after the
  error. Do not retry or disconnect during that wait.
- USB flashing handles partial transfers and bounds stalled communication.
  Reconnection requires exactly one device at the same USB location.
- Chinese, Japanese and Korean names and titles use the stock font fallback
  across themes and text sizes. Latin-1 accented letters retain the zine and
  something title faces; zine also retains its face for Cyrillic U+0400-U+045F.
  Theme letter case handles Latin-1, Latin Extended-A and those Cyrillic pairs.
- V2.57 Wi-Fi skips the extra startup hold when Bluetooth is saved off.
  Other startup cases can still take about a minute.
- Headphone output can recover after a UI restart or boot that left the
  player routed to Bluetooth without a connected audio device (issue #9).
- On V2.57, one power-button press wakes diskOS Screen Off. Button wake
  restores the user's diskOS brightness.
- Now Playing accepts song details containing double quotes rather than
  retaining the previous song.
- diskOS briefly checks for a missed track advance near a track's end while
  the screen is lit, and checks once on wake. Advancing from one mono Opus file
  to another can still leave the old track displayed. Some mono FLAC, MP3 and Opus
  files still play slowed down in the stock player.
- Returning to Now Playing retries missing artwork after a theme restart or
  a temporary refusal of card access.
- Missing and blank artist tags appear under Unknown artist, and opening
  or playing that group finds its songs.
- Screensaver titles and artists refresh for tracks sharing a path, including
  CUE and SACD ISO tracks. Song displays leave room below the date and stay
  inside the round screen at different text sizes.
- Weather unavailable remains tappable on Home. Cancelling the city keyboard
  preserves the saved city; saving an empty city selects automatic location.
- Zine search text, placeholder and cursor remain readable. A populated
  search field stays clear of Back's touch area and the round screen's edge.
- The A-Z grid is readable in zine's dark appearance and dims the list behind
  it in every theme. Long translated Scan Library labels fit the round screen.
- V2.57 Custom EQ sliders visibly show their view-only state; tapping a band
  explains "Not on this firmware".
- Switching Wi-Fi networks renews the address for the selected network.
  Network details refresh during connection; IP and router values wait for
  a ready connection. Slow connections get about 75 seconds before failure,
  and status and scan checks have time limits.
- Saved Back swipe distances are clamped to 20-200 pixels when loaded.
- Delayed song details alone no longer trigger "Couldn't start playback".
  The playback-start check uses player progress and audio-output evidence;
  ambiguous brief starts retire quietly instead of producing a late error.

## [1.2.0] - 2026-10-02

Adds V2.57 firmware support, more library and display choices, and signed in-app diskOS updates.
Installing 1.2.0 requires the complete installer and a new flash.

### Added

- Install from unmodified official V2.57 firmware, alongside V2.09, V2.28, and V2.40. The
  installer checks the Disc's existing kernel and recovery against the image before writing.
- Seven themes alongside Default, dark and light appearance, Outdoor Mode, font sizes, and an
  interface language choice with English fallback for missing text.
- Up Next shows the current queue and lets you jump to an upcoming song. Artists and Genres can
  open albums or All Songs.
- Library indexing for AAC, OGG, APE, AIFF, WMA, DSF, DFF, DTS, external CUE sheets, and SACD ISO
  track rows. Indexing does not guarantee playback of every format.
- Song Info with available audio and file details; settings for Album Artist grouping, Play
  Through Folders, track numbers, online album art, and online lyrics. Local and embedded lyrics
  remain available when online lyrics are off; timed lyrics can follow playback.
- Song lengths in library song lists and Up Next, read from the file when the library is scanned.
  Songs whose length can't be read show no length.
- Manual date and time, time-zone choice, and Automatic Time. A new startup animation has a
  selectable Disc body colour.
- On V2.57, screen rotation, volume-key actions, idle power-off, a charging limit, and a choice
  to pause or request shutdown when the Sleep Timer ends.
- Bluetooth Codec selection on V2.57. On other firmware the row says "Not on this firmware".
- Device Info, battery/board temperature, and a reset for diskOS appearance and behavior
  settings that keeps music, network, Last.fm, EQ, and audio settings.
- Signed in-app diskOS updates for later releases. The 1.2.0 release image includes the diskOS
  release key by default; its GUI checkbox, "Allow diskOS updates over Wi-Fi", starts checked.
  Untick it or use `--no-ota` to omit the key; `--ota-key PATH` uses your own public key.
  Settings > System > Update diskOS updates only the diskOS app, not stock firmware or the whole
  image. Allow diskOS Updates can stop downloads; turning it off with a staged update offers
  Discard or Cancel. A trial update offers Keep or Go back and rolls back if it fails to start.
  The first update over Wi-Fi will be a release after 1.2.0.
- A macOS release package for Apple Silicon with prebuilt flash tools.

### Changed

- Album artwork is now decoded by a new helper, `diskos-artdec`, instead of the stock `ffmpeg`
  command (which stock V2.57 ships without image decoders). It runs as a separate short-lived
  process and covers embedded and same-folder artwork on every supported firmware. Cached covers
  are rebuilt once after the update.
- Restart is back in Settings. It waits for diskOS card work and a successful flush; if either
  cannot finish, it reports the problem and leaves the Disc running.
- Library rescans show progress and a Stop action. Cancelling keeps the previous library.
- Playlists retain their order and appear in the stock playlist registry. You can add a displayed
  album, artist, or genre song list, remove a song, and rename, export, or delete a playlist. M3U
  import searches card folders within limits and preserves a differing same-name playlist.
- V2.57 Favourites use the player's favourite queue and row identity. Gain is available on V2.57;
  its Custom EQ editor is view-only.
- Update from SD Card identifies a file named like a stock update and explains the stock route;
  diskOS does not run that update.
- Wi-Fi lists place the connected network first and handle encoded names, passwords, and
  connection feedback more carefully.
- Setup and tool builds now work on Arch, CachyOS, and Fedora as well as Debian and Ubuntu;
  `doctor` identifies the Linux distribution.

### Fixed

- The installer reports a USB-permission problem when it sees a mask-ROM Disc but cannot open it.
- Saving the clock no longer waits on the interface loop for the RTC.
- Album cover caching no longer depends on an inode that can change for the same card file.
  Saved accent colours can refresh when cover content changes.
- Playlist export uses a unique temporary file instead of a fixed name that could overwrite a
  user's file.
- A refused playback send no longer opens Now Playing as if playback started. Delayed local-player
  setup no longer interrupts a song that has already begun. CUE and SACD track replay avoids a
  timeout route reset that could stop a live stream.
- A back swipe starting on a control no longer also taps that control, which could go back two
  screens or change a setting.
- Long one-button messages are no longer covered by the OK button.
- With Weather on Home off, diskOS no longer makes a weather request at startup.

## [1.1.3] - 2026-09-24

A safety release. The stock FiiO player, which diskOS runs alongside, tries to unmount the microSD
card and then deletes everything at the card's mount point, without checking that the unmount
worked. If the card is still mounted, this can delete its contents. The flaw is confirmed in the
stock player on V2.09, V2.28, and V2.40. It has not been proven to be the cause of the two reported
card wipes. Every diskOS user should update; updating requires the complete installer and a new flash.

### Added

- A delete guard in the flashed image, at `/bin/rm` and first on the stock player's `PATH` (so the
  stock fallback and watchdog launches are covered too). It refuses `rm` on the card or anything on
  it; the card's folder can only be removed when it is empty and unmounted. It blocks this specific
  deletion path, not every possible way to lose data.
- A boot selector that runs before diskOS starts and decides once per boot between diskOS and stock.
  Any missing or invalid result boots stock.
- Hold Volume Up for about three seconds to force-close an external app. A message says if this is
  unavailable.
- Extra punctuation in the 14, 16, 18, and 20 px interface fonts, and eight more CJK characters in
  the fallback font. This is not full CJK support.

### Changed

- USB Storage now waits for diskOS to finish reading and writing the card, confirms the card really
  was handed over and really came back, and only then resumes artwork caching. A pending handoff
  survives a UI restart.
- USB Storage is refused during a library scan, and whenever diskOS cannot confirm that the card is
  protected or who owns it. If a handoff is left uncertain, diskOS keeps card access off and asks for
  a reboot.
- Library scans, browsing, artwork, lyrics, book details, playlists, and playback commands wait for
  these card checks. If protection is unavailable, diskOS keeps its card features off and says so;
  the stock player still starts.
- On V2.40, cold-boot card handling tries the direct mount before sending an insert event.
- First-boot setup uses only the UI built into the flashed image; the SD-card fallback copy is gone.
- Restart is temporarily removed from Settings until it can wait for card writes to finish.
- Bluetooth starts off when there is no saved diskOS preference. Saved preferences are kept.
  Turning it on from Quick Settings now waits for it to become ready.
- Home, Now Playing, and Quick Settings share the same transport controls. The play/pause icon
  responds at once. Quick Settings skips 15 s back and 30 s forward in audiobooks.
- Quick Settings allows the transport row only with five or fewer tiles enabled.
- Settings values sit below their labels, controls use the current accent colour, and search fits
  the round screen better.
- Debug Mode's description now says SSH over Wi-Fi; the USB serial shell is for developer builds.
- The installer accepts only the unmodified official V2.09, V2.28, and V2.40 firmware for install
  and build. The untested-firmware override no longer applies to them. V2.57 is refused.
- Release packaging requires the boot selector, its probe and helper, and the delete guard, and the
  image check verifies all of them and the patched boot script.

### Fixed

- Stopping card access now cancels a running scan and all artwork work. A cancelled scan keeps the
  previous library.
- Artwork cache files are flushed to the card before they are used (where the card supports it);
  artwork and playlist exports also try to flush their folder.
- Player start-up and the hand-off to stock have firmer time limits, clean up their helper
  processes, and reset signals correctly.
- Default UI's boot flag is written by a time-limited helper that reports failure.
- Bluetooth status and audio-route checks are time-limited: the check is killed along with anything
  it started, and cleanup never waits without a limit. Bluetooth shutdown no longer waits on the
  Bluetooth service. This closes one way the screen could freeze, not every possible one.
- Scan messages now tell apart refused, running, failed, and finished scans, with a count of skipped
  files. Help hints no longer replace an active message.
- Failed playback, seek, and playlist-export requests now report failure.
- The mode picker keeps showing "switching" until a mode change finishes, and clears the checkmark
  if it fails.
- The boot log keeps earlier start-up messages until it reaches its size limit.

## [1.1.2] - 2026-09-20

### Fixed

- Install now works from a plain source checkout that does not include the bundled squashfs tools:
  the installer uses a system `mksquashfs`/`unsquashfs` from `PATH` (for example from the
  `squashfs-tools` package) when the vendored copies are absent. `usbboot` and the device files
  remain bundle-only. Previously a source checkout failed with "bundled tool 'unsquashfs' not found"
  even when squashfs-tools was installed.
- Added a squashfs LZO capability check that runs before the build and in `doctor`, so a squashfs
  tool built without LZO support fails with a clear, actionable message instead of failing partway
  through the build.

### Changed

- `doctor` now labels each native tool as bundled or system, flags broken entries, and reports the
  squashfs LZO check result. Tool-not-found guidance points at the correct per-platform build step
  instead of advising a re-download.

## [1.1.1] - 2026-09-20

### Fixed

- Fixed rootfs extraction on the default case-insensitive macOS filesystem, resolving E230
  `unsquashfs ... already exists` failures from filenames that differ only in case.
  The installer automatically creates, mounts, and verifies a case-sensitive APFS scratch image
  using `hdiutil`, uses it for extraction and validation, then detaches and removes it.
  Cleanup failures are reported.
- Kept the existing build path unchanged on Linux with a case-sensitive filesystem and on
  case-sensitive macOS volumes. Validated on real macOS with `back_home.png` and `BACK_HOME.png`
  coexisting after extraction, and on Linux. macOS device flashing remains unverified end to end.

## [1.1.0] - 2026-09-20

### Added

- V2.40 firmware support, flash-tested alongside V2.09 and V2.28 on Linux x86-64.
- Album cover flow with horizontal swipe navigation, pre-baked cover sprites, and reflections.
  Dynamic album lists and a bounded sprite cache accommodate libraries with thousands of albums.
- Dedicated Books view for single-file `.m4b` audiobooks with saved listening positions, plus
  chapter navigation from Now Playing (jump to a chapter, current chapter highlighted, with titles
  and durations).
- File/folder browsing on the microSD card, with playback of selected library tracks.
  Playback uses the all-songs queue, not a folder-only queue.
- Bundled Noto Sans glyphs for Latin-extended, Greek, and Cyrillic library text.
- On-device UI source under GPL-3.0-or-later, with vendored LVGL and build instructions.
  Installer, build tooling, and documentation remain MIT licensed.

### Changed

- Increased image and writer capacity from 580 to 768 NAND blocks (96 MiB) to fit V2.40's
  roughly 88 MB stock root filesystem, without changing the partition layout.
- Shortened the conservative flash wait; flashing and verification now take about 15 minutes.
- Separated `.m4b` entries from music views and queues, including migration of existing entries.
- Refreshed the circular listening interface and browsing views.

### Fixed

- Refuse undersized or unrecognized writers before any NAND write, and check reported capacity
  after flashing to detect writer/image mismatches.
- Repad older short saved stock images into a separate copy, then validate them before restore.
- Preserve USER EQ presets changed on the stock player when reselected in diskOS.

## [1.0.0-beta]

### Added

- Initial public release for the FiiO Snowsky Disc, flash-tested with V2.09 and V2.28 on Linux x86-64.
- Circular player interface with local playback, bezel and alphabet navigation, M3U playlist import,
  and album-art dynamic colors.
- Experimental weather and Last.fm integrations.
- Graphical and command-line installer using a local Python environment.
- Local image builds from user-supplied official FiiO firmware archives.
- Mask-ROM USB flashing with a bad-block-aware writer and block verification.
- Saved-stock restore, persistent stock UI selection, one-time stock boot, and stock UI fallback.
- Opt-in SSH Debug Mode and separate public and development installation variants.
- macOS build-from-source path, unverified for release artifacts and device flashing.
- MIT-licensed installer tooling, recovery documentation, hardware notes, and third-party notices.
  The initial release distributed the UI as a binary; UI source publication followed in v1.1.0.

[1.1.3]: https://github.com/b0hemia/diskos/compare/v1.1.2...v1.1.3
[1.1.2]: https://github.com/b0hemia/diskos/compare/v1.1.1...v1.1.2
[1.1.1]: https://github.com/b0hemia/diskos/compare/v1.1.0...v1.1.1
[1.1.0]: https://github.com/b0hemia/diskos/compare/v1.0.0-beta...v1.1.0
[1.0.0-beta]: https://github.com/b0hemia/diskos/releases/tag/v1.0.0-beta
