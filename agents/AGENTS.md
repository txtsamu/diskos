# diskOS - contributor working rules

Custom UI for the FiiO Snowsky Disc (Ingenic X2000). These rules cover what automated checks
cannot: device safety, hardware traps, and judgement calls.

## Verify, do not guess

The hardware, firmware, audio path, and command surface are easy to misidentify.

- Check `docs/HARDWARE.md` for chip parts, sample rates, dev nodes, partitions, I2C addresses.
- Read the binary or source for what code does; do not trust memory.
- If a claim is not in a doc and you cannot verify it, say it is unverified.

## Hardware traps

- Wireless is BCM43438 / AP6212, 2.4 GHz only. There is no 5 GHz.
- Four CS43131 DACs, fully balanced, driven by ioctl on `/dev/cs43131{,b,c,d}`, not ALSA.
- No LED, GPU, VPU, hardware JPEG, thermal sensor, or DVFS interface.
- Rootfs `mtd2` is a read-only squashfs; persistent state is `/usr/data` (`mtd7`).

Full map and probe commands: `docs/HARDWARE.md`.

## Device safety

- A flash rewrites the main rootfs. If it fails, follow `RECOVERY.txt`: power off, hold
  Volume Down, reconnect USB for mask-ROM, then reflash. The recovery rootfs is not an A/B slot.
- The first-boot install is fail-closed: if the UI does not match the baked SHA-256 manifest,
  the stock UI runs. Never weaken that contract.
- The device's own "System updates" menu checks FiiO's ECDSA key, so it cannot install diskOS.
- If a mask-ROM run hangs, keep power and USB connected for at least 25 minutes after the error,
  with the host awake, before recovery. Do not resume at a guessed NAND block or bypass a refusal.

## Working habits

- Say plainly when hardware or a toolchain blocks something. Do not imply it works.
- Every new failure mode gets an error code and a row in `docs/INSTALL.md`;
  `tests/test_error_codes.py` enforces the link.
- Cite `file:line` when summarising a change.
- When asked to flash, state the local finish time (now + build + about 20 minutes mask-ROM) before
  starting and when reporting. Repeat the do-not-disconnect warning; an unknown result needs the
  25-minute wait.
- Build the flashed image from the same binary you tested. SPDIF Output is behind
  `make EXTRA_CFLAGS=-DDISKOS_TEST_OUTPUTS`; say which variant you built.

## Contributing

- Keep the flashed image = stock FiiO rootfs + the minimal diskOS patch. Never redistribute FiiO's rootfs.
- Keep GPL corresponding source and `NOTICE.md` in sync with how components are bundled.
- Add explicit firmware mappings; retain refusals for unknown versions.
