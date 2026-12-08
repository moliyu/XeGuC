# Local Patches (`local/0.1.0-sync-a560cc9`)

This branch is based on upstream [`rodgod-rr/XeGuC`](https://github.com/rodgod-rr/XeGuC) (`a560cc9`, GuC `70.49.5`) and adds four focused patches tested on an **Alder Lake-S desktop (i7-12700K, Intel UHD Graphics 770 `0x4680`, macOS 26.7.3 Tahoe `25G342`, Graphics `0.4.6`)**, paired with [`moliyu/WhateverXe` (`local/0.8.7-xeguc`)](https://github.com/moliyu/WhateverXe/tree/local/0.8.7-xeguc).

All new behaviors are guarded by opt-out boot-args and include ASan/UBSan host unit tests under `tests/`.

## Patch Summary

| Commit | Title & Purpose | Opt-out Flag | IORegistry Telemetry |
|---|---|---|---|
| `39beaad` | **Publish `XeGuCNoSLPC` property**: Exposes `XeGuCNoSLPC = true` when `-xeguc-noslpc` is set so `WhateverXe` / diagnostics can observe SLPC disablement cleanly. | `-xeguc-noslpc` | `XeGuCNoSLPC` |
| `cf94f61` | **Optimize `g15V8h` serialization latency (`fastv8h`)**: Adds same-context self-wait pipelining (FIFO within one LRC), pump coalescing, and lockless GPU-completion IRQ wakeup via `IntelAccelerator::signalStampUpdate` (keeping the 1 ms timer as fallback). Cuts single/dual-process Metal queue wait from ~8–12 ms down to ~0.1–1.7 ms on desktop workloads. Uses 1 additional Lilu route; see `src/kern_v8h_fast.hpp` & `tests/test_v8h_fast.cpp`. | `-xeguc-no-fastv8h` | `G15Guc70SigPatch`, `G15Guc70V8hFast` |
| `8874e52` | **Fix `g15E7Full()` `HEAD == TAIL` hang attribution & banned-guilty loop**: Snapshots `RING_CTL` and `RESET_CTL` before `GDRST`; matches active hung contexts even when `RING_HEAD == RING_TAIL` (e.g., stuck on trailing `PIPE_CONTROL` / `POCS` with `ENGINE_FAILURE` or `RESET_CTL` stall) while never false-matching healthy idle engines' stale `RING_START`; hard-discards (`g15E8Complete` + clean LRC reset to `HEAD == TAIL`) contexts hung at `HEAD == TAIL` or already-banned contexts causing another guilty hang; moves `g15V8RebaseAll()` after Phase 1 cleanup and before Phase 3 GuC re-submission. Zero new Lilu trampolines; see `src/kern_e7_recovery_policy.hpp` & `tests/test_e7_recovery_policy.cpp`. | `-xeguc-no-e7htfix` | `G15Guc70E7HtFix` (`[enabled, htMatched, stampsCompleted, banGuiltyDiscarded]`) |
| `302988b` | **Confirm transient non-`READY` `GUC_STATUS (0xC000)` under `FORCEWAKE_GT`**: Keeps the unguarded fast-path read in `g15E4Tick()` so healthy 10 s ticks do not wake GT out of RC6. On a non-zero/non-`0xFFFFFFFF` non-`READY` read (e.g., `0x800301ec` during a microsecond RC6 wake transition that returns to `0x8005f0ec`), acquires dedicated `FORCEWAKE_GT` bit 8 (`0x0100`, unused by Apple/GuC/RPS/E7/EvtTimeout) and polls `0xC000` for up to 20 ms before releasing bit 8. Triggers graceful recovery (`g15E7Kick(0, 7)`) instead of unconditional panic if genuinely non-`READY` in recovery mode, and applies the same confirmation to `g15E8WakeCheck`. Zero new Lilu trampolines; see `src/kern_c000_watch_policy.hpp` & `tests/test_c000_watch_policy.cpp`. | `-xeguc-no-c000fix` | `G15Guc70C000Watch` (`[enabled, confirmRuns, lastRawNonReady, transientRecovered, recoverTriggered, lastConfirmed, lastFwAck]`) |

## Running Host Unit Tests

```bash
for t in tests/test_v8h_fast.cpp tests/test_e7_recovery_policy.cpp tests/test_c000_watch_policy.cpp; do
  clang++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined "$t" -o /tmp/xeguc_test && /tmp/xeguc_test
done
```
