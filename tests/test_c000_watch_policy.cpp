#include "../src/kern_c000_watch_policy.hpp"
#include <cassert>
#include <cstdio>

using namespace XEGUCC000Watch;

int main() {
	// 1. Exact 2026-12-08 23:14 incident:
	//    First naked read 0x800301ec (UKERNEL=0x01, MIA=CORE_STATE|HALT_REQUESTED),
	//    re-read microseconds later 0x8005f0ec (UKERNEL=0xF0 READY).
	assert(!isGucReady(0x800301ecU));
	assert(isGucReady(0x8005f0ecU));
	assert(needsConfirm(/*busy=*/false, /*dead=*/false, 0x800301ecU));
	assert(!needsConfirm(false, false, 0x8005f0ecU));
	assert(!needsConfirm(false, false, 0x8002f0ecU));
	assert(!needsConfirm(false, false, 0x00000000U));
	assert(!needsConfirm(false, false, 0xFFFFFFFFU));
	assert(!needsConfirm(/*busy=*/true, false, 0x800301ecU));
	assert(!needsConfirm(false, /*dead=*/true, 0x800301ecU));

	// Confirmed back to READY under FORCEWAKE_GT -> Ok (no panic, no recovery).
	assert(evaluateConfirmed(/*fixOn=*/true, /*hangPanic=*/false, false, /*fwAck=*/true, 0x8005f0ecU) ==
	       WatchAction::Ok);
	assert(evaluateConfirmed(/*fixOn=*/true, /*hangPanic=*/true, false, /*fwAck=*/true, 0x8005f0ecU) ==
	       WatchAction::Ok);

	// 2. Genuine GuC fault (UKERNEL=0x70 EXCEPTION or 0x60 DPC_ERROR or 0x00 with GT awake):
	//    In default recovery mode -> TriggerRecovery; in hangpanic mode -> Panic.
	assert(evaluateConfirmed(true, /*hangPanic=*/false, false, /*fwAck=*/true, 0x800270ecU) ==
	       WatchAction::TriggerRecovery);
	assert(evaluateConfirmed(true, /*hangPanic=*/true, false, /*fwAck=*/true, 0x800270ecU) ==
	       WatchAction::Panic);
	assert(evaluateConfirmed(true, false, false, /*fwAck=*/true, 0x00000000U) ==
	       WatchAction::TriggerRecovery);
	assert(evaluateConfirmed(true, false, false, /*fwAck=*/true, 0x800301ecU) ==
	       WatchAction::TriggerRecovery);

	// 3. Sleep / unacked GT power-down edge case (!fwAck && 0/0xFFFFFFFF) -> Ok (do not false panic).
	assert(evaluateConfirmed(true, false, false, /*fwAck=*/false, 0x00000000U) == WatchAction::Ok);
	assert(evaluateConfirmed(true, false, false, /*fwAck=*/false, 0xFFFFFFFFU) == WatchAction::Ok);
	assert(evaluateConfirmed(true, true, false, /*fwAck=*/false, 0xFFFFFFFFU) == WatchAction::Ok);
	// But if !fwAck still reads a real exception value, treat as fault:
	assert(evaluateConfirmed(true, false, false, /*fwAck=*/false, 0x800270ecU) ==
	       WatchAction::TriggerRecovery);

	// 4. Recovery became busy/dead concurrently during confirmation -> Ok (let active recovery run).
	assert(evaluateConfirmed(true, false, /*busyOrDeadAfter=*/true, true, 0x800301ecU) == WatchAction::Ok);
	assert(evaluateConfirmed(true, true, /*busyOrDeadAfter=*/true, true, 0x800301ecU) == WatchAction::Ok);

	// 5. Kill-switch (-xeguc-no-c000fix) -> legacy immediate Panic.
	assert(evaluateConfirmed(/*fixOn=*/false, false, false, true, 0x8005f0ecU) == WatchAction::Panic);

	// 6. Post-wake 3s check (g15E8WakeCheck):
	assert(!wakeNeedsReload(true, true, 0x8005f0ecU));
	assert(!wakeNeedsReload(true, false, 0x00000000U));
	assert(!wakeNeedsReload(true, false, 0xFFFFFFFFU));
	assert(wakeNeedsReload(true, true, 0x00000000U));
	assert(wakeNeedsReload(true, true, 0x800270ecU));
	assert(wakeNeedsReload(false, false, 0x00000000U));

	std::puts("PASS test_c000_watch_policy: RC6 transient recovery, real fault handling, unacked sleep guard, busy race, kill-switch");
	return 0;
}
