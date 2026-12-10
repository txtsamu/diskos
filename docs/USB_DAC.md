# USB DAC mode

In USB DAC mode the Disc stops being a player and becomes a sound card for a computer or phone. The USB-C port is a
device port, the phone or computer is the USB host, and the audio goes straight into the Disc's own DAC.

diskOS does not decode, mix or resample on this path. The gadget is stock FiiO code inside `mq_player`; diskOS asks
for the mode, protects the switch, and reports the stream it sees.

## Who owns what

| Piece | Owner | Role |
|---|---|---|
| Mode request | diskOS, `ui/srcswitch.c` and `ui/outseq.c` | Send `0642 2` (build `uac_demo`) and `0657 1` (USB DAC work mode) |
| USB gadget | stock `mq_player` | Write `device` to the role switch, mount configfs, build `uac_demo` with function `uac2.a`, bind the UDC |
| Sample rate | the host | Pick an alt setting and set the rate through the UAC2 clock source, per track |
| Capture PCM | kernel | Exposed as ALSA card id `FIIOUAC2Gadget` |
| Playback | stock `mq_player` | Read the capture and drive the internal DAC at the negotiated rate |
| Rate display | diskOS, `ui/dacinfo.c` and `ui/dac_ui.c` | Read the uevents and ALSA, show rate and PCM/DSD on the Apps page tile |

The function is `uac2.a`, not `uac1.a`, so the gadget can advertise rates above the UAC1 ceiling. The descriptors
themselves live in the stock player, so the ceiling is FiiO's, not diskOS's. The hardware supports 384 kHz and
DSD256 (`docs/HARDWARE.md`).

## Entering and leaving

USB DAC is reached through Local Playback, like every non-Local source mode (ADR-0001). `source_switch()` pauses
playback, sends the two frames, and then watches the result instead of assuming it.

Two behaviours matter for a host that is already plugged in:

- **Ten-second settle.** `TX_DAC_SETTLE_MS` in `ui/srcswitch.c` gives USB DAC and USB Storage 10 s to land, where
  the other modes get 3.2 s. The gadget takes longer to enumerate with a phone attached, and a premature failure
  used to write the session back to Local and re-apply audio while the host was still negotiating.
- **Re-select rebind.** Tapping USB DAC while already in USB DAC, with the gadget present, tears the gadget down and
  rebuilds it. The stock player applies `0642` only when the selector value changes, so a plain re-send is a no-op
  and cannot recover a gadget that enumerated but stayed at a low rate.

Leaving with a host attached is an ordered exit: `0642 0` first, then wait for the gadget directory to disappear
plus 1.5 s, then the normal switch. The stock capture thread can deadlock if the teardown races its own uevent
listener, which is why the order matters. `cfg dac_safe_exit=0` restores the old refusal.

## What the rate display reads

`ui/dacinfo.c` uses two sources, neither of which involves a Player command.

- The kernel's UAC gadget uevents on `NETLINK_KOBJECT_UEVENT` group 1. `UAC_SRATE=<hz>` sets the rate, with 0
  meaning the host stopped, and `UAC_FORMAT=PCM|DSD` sets the format. This is the only place the PCM or DSD verdict
  exists; nothing in sysfs carries it.
- ALSA's capture side, `/proc/asound/card<N>/pcm0c/sub0/hw_params` on the card whose id is `FIIOUAC2Gadget`. This is
  read on every call, because a nonzero rate proves the gadget still has a live stream even after a missed uevent.
  When ALSA reports a closed stream, the cached rate and format are dropped, so a host that stops without a final
  uevent does not leave a stale "48 kHz PCM" on screen.

The cache is reset on every switch into or out of USB DAC, and after a Player reconnect. `dacinfo_reconcile()` makes
the decision in one pure, host-tested function (`ui/tests/dacinfo_test.c`).

## Volume

The gadget has no hardware volume control, so the player attenuates digitally. The player also keeps a separate
saved `UAC_VOLUME`, around 27 of 120, which made USB DAC start far quieter than Local. After the switch lands,
diskOS raises the volume once to the Local level, capped by the Max Volume setting. Set `dac_match_volume` to 0 to
keep the player's own value.

For the cleanest path, keep Max Volume at full and attenuate at the DAC or the headphones rather than in the player.

## Check the stream on the device

With Debug Mode enabled, and the card number adjusted if needed:

```sh
cat /proc/asound/card1/pcm0c/sub0/hw_params
cat /proc/asound/card1/stream0
```

`hw_params` gives the rate and format the host opened. `stream0` gives the alt setting, the packet size and the
momentary feedback rate. `S32_LE` is the container the kernel picked from the advertised formats, not evidence of
upsampling.

A 24-bit 192 kHz Apple Music track on an iPhone should therefore show 192000 in `hw_params` and "192 kHz" with the
PCM pill on the USB DAC tile. Apple Music's hi-res tier tops out at 24-bit 192 kHz ALAC as far as this project
knows; that ceiling is Apple's, and the Disc has headroom above it.

## Limits

- The UAC2 descriptors are stock. diskOS cannot add rates or formats the stock gadget does not advertise.
- No diskOS code resamples here. The kernel container width is not a conversion.
- Which rate the host chooses per track is host policy. iOS and macOS differ, and neither is controlled here.
- The rate display depends on either a uevent or an open ALSA stream. A host that holds the device open but sends
  nothing shows "Waiting for the computer or phone to play".

## Related

- `docs/DEV_WORKFLOW.md`, "Check the USB audio sample rate", for the host-mode (external DAC) direction.
- `docs/USB_AUDIO_VOLUME.md` for the volume keys on the opposite route.
- `docs/USB_DEBUG.md` for the USB port ownership table.
- ADR-0001, "Reach non-Local Working Modes through Local Playback".
