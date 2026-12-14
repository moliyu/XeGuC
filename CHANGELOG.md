# Changelog

All notable changes to XeGuC. Patch sites are for `AppleIntelTGLGraphics` 16.0.0 (WhateverXe Graphics package 0.4.4);
each one is checked byte for byte before it is used.

## [Unreleased]

## [0.2.0-beta.3] - 2026-12-13

### Fixed
- Scheduler 3: wake from a sleep state that resets the GT (S0ixStandby / S0i2.0) panicked in `IGGuC::loadBinary`
  ("Failed to load graphics firmware binary, STATUS = 0x830000EC"; #3, thanks @wh41ev3r). `IGGuC::systemDidWake` now
  goes through XeGuC first: if GuC 70 is not READY it is reloaded and the contexts re-registered before Apple's code
  runs, so Apple skips its own `loadBinary` and the rest of its wake path (scheduler, interrupt bridge, wake message)
  still runs. `-xeguc-no-wakefix` disables it.
- The wake reload is no longer counted by the recovery brake (10 recoveries in 60 s) and does not ban tasks, and it
  retries twice (100 ms apart) before panicking, since the GT may still be coming up.

### Changed
- Scheduler 3: before sleep, after Apple's `systemWillSleep`, XeGuC suspends GuC 70 like i915's `intel_guc_suspend`
  (MMIO `CLIENT_SOFT_RESET`), and reloads it on wake. The GPU no longer sleeps with GuC 70 mid-switch, and the reload
  path from #3 runs on every sleep. `-xeguc-no-sleepfix` disables it.
- `G15M3WakeFix`: wakes, reloads, C000 on wake, C000 after, extra reload attempts, sleeps, GuC suspends, last
  suspend response, sleeps without a READY GuC.

## [0.2.0-beta.2] - 2026-12-13

Same reference system. Tested on scheduler 3 with the WhateverXe Graphics G15 layer (`g15` branch, compute SBA fixes):
ten Vision jobs at once for 13 min, and five Vision jobs + 4K video in Safari + Prime Video in Chrome, with 0 CAT,
0 context resets, 0 recoveries and 0 stalls.

### Fixed (scheduler 3)
- Held work is no longer merged when one context holds more than 512 segments: segments now come from a shared pool
  (4096 blocks of 64). Merging mixed the wait of one submission with the write of another and built false cycles in the
  queue (panic with the engines idle). Held-context table 256 -> 1024. Counters in `G15M3Seg`.
- After a GuC recovery, a mode-set or deregister refused for a context the GuC no longer knows is counted
  (`G15M3H2GTol`) instead of panicking; `-xeguc-h2gstrict` restores the panic.
- GuC preemption timeout defaults to 5 s on scheduler 3 (was 640 ms; Linux Xe uses 7.5 s on compute engines). Long
  compute walkers were reset (CONTEXT_RESET and ENGINE_FAILURE without any CAT). `wexg15gucpt=<us>` still overrides it.

### Added
- On a CAT error, the batch being executed is read through the context's page tables and the last STATE_BASE_ADDRESS,
  interface-descriptor load, walker and VFE before it are kept, with the base or address that falls in the freed
  mapping (`G15Guc70CatBb` and the panic text). Diagnostics only.

## [0.2.0-beta] - 2026-12-12

Branch `modo3-oficial`. Same reference system (macOS 26.7.3 25G342, i5-13450HX, UHD 0xA78B); `XeGuCFirmware.kext` unchanged.

### Added
- Scheduler 3 (Apple's `IGGuC`) on GuC 70, opt-in with `-xeguc-modo3` (needs WhateverXe `modo3-oficial`): host FIFO per stamp
  index with no out-of-order exits (256 held contexts), end-of-context wait before render submissions (on by default in
  scheduler 3, 2 ms), 250 ms watchdog that re-enables a context left stalled on an idle engine, `clflush` before reading the
  stamp slot. Counters in `G15Guc70M3`, `G15M3Vigia`, `debug.g15g70fin_info`.
- Panic text for scheduler 3 hangs (`xeguc-modo3-panicn=N`, off by default): held queue with each wait, engine state after
  forcewake, last CAT errors with the page owner and `0x20E4`.

## [0.1.1] - 2026-12-09

Reference binaries for macOS 26.7.3 (25G342), tested on an i5-13450HX (UHD 0xA78B). `XeGuCFirmware.kext` is unchanged
(still 0.1.0, same `tgl_guc_70.bin`); only `XeGuC.kext` changes.

### Added
- fastv8h (by moliyu, WhateverXe#294): the v8h serialisation lets a context run straight through when it waits on its own
  earlier stamp (FIFO within one ring), coalesces pump passes, and wakes held work from `signalStampUpdate` (GPU
  completion) instead of only the 1 ms timer. One more Lilu route. Counters in `G15Guc70V8hFast`, route state in
  `G15Guc70SigPatch`; `-xeguc-no-fastv8h` turns it off.

### Fixed
- Step 7 recovery loop when the hung context sits at `RING_HEAD == RING_TAIL` (trailing `PIPE_CONTROL`/POCS, CAT error,
  `ENGINE_FAILURE` 31-32 times, then the "recuperacao em laco" panic) (by moliyu, WhateverXe#294): `RING_CTL` and
  `RESET_CTL` are read before the reset to find the guilty context; it, and an already banned context that is guilty
  again, is discarded instead of being resubmitted. No new Lilu route. Counters in `G15Guc70E7HtFix`;
  `-xeguc-no-e7htfix` turns it off.
- Watchdog false panic "GuC saiu do READY (c000)" (WhateverXe#294, reported by moliyu): `GUC_STATUS` (0xC000) is in the
  FORCEWAKE_GT domain, and read without forcewake it can catch a GuC RC6 transition (UKERNEL 0x01) on a healthy GPU.
  A non-READY raw read is now confirmed with forcewake GT (own bit 8) for up to 20 ms; a confirmed non-READY GuC goes to
  full recovery instead of a panic (panic only with `-wex-g15-guc70-hangpanic`). The 3 s post-wake check uses the same
  confirmation. Counters in `G15GucC000Fix` (transient, confirmed); `-xeguc-no-c000fix` restores the old behaviour.

## [0.1.0] - 2026-12-05

First public version. Reference binaries for macOS 26.7.3 (25G342), tested on an i5-13450HX (UHD 0xA78B).

### Added
- GuC 70 in place of Apple's GuC 33 (firmware from `XeGuCFirmware.kext`, Intel's `tgl_guc_70.bin` 70.49.5).
- GuC 70 interface: ADS (with engine register save/restore and capture lists), CT buffers, context registration and
  submission, completion and interrupts, workarounds, engine reset/recovery, sleep/wake.
- SLPC (GPU frequency by the firmware), GuC RC6 and media power gating (render not gated), on by default.
- No boot-args needed; WhateverXe (with XeGuC support) enters firmware mode when it sees XeGuC.
