#include "../src/kern_m3_lite_restore_policy.hpp"
#include <cassert>
#include <cstdio>

using namespace XEGUCM3LiteVigia;

int main() {
	// --- 1. LITE_RESTORE vs FORCE_RESTORE mutual exclusion ---

	// 1a. Default (no args): Linux i915 mode (FORCE_RESTORE=1, LITE_RESTORE=0, finwait=0 in modo3)
	assert(resolveForceRestoreEnabled(/*argNoFr=*/false) == true);
	assert(resolveLiteRestoreEnabled(/*fr=*/true, /*noLite=*/false, /*forceLite=*/false) == false);
	assert(resolveFinWaitEnabled(/*modo3=*/true, /*fr=*/true, /*lite=*/false, false, false, true) == false);

	// 1b. -wex-g15-guc70-nofr: Linux xe mode (FORCE_RESTORE=0, LITE_RESTORE=1, finwait=0 in modo3)
	assert(resolveForceRestoreEnabled(/*argNoFr=*/true) == false);
	assert(resolveLiteRestoreEnabled(/*fr=*/false, /*noLite=*/false, /*forceLite=*/false) == true);
	assert(resolveFinWaitEnabled(/*modo3=*/true, /*fr=*/false, /*lite=*/true, false, false, true) == false);

	// 1c. Explicit -wex-g15-guc70-nolite always disables LITE_RESTORE (even with -nofr or -lite)
	assert(resolveLiteRestoreEnabled(/*fr=*/false, /*noLite=*/true, /*forceLite=*/false) == false);
	assert(resolveLiteRestoreEnabled(/*fr=*/false, /*noLite=*/true, /*forceLite=*/true) == false);

	// 1d. Explicit -wex-g15-guc70-lite forces the legacy mixed mode and auto-enables finwait protection
	assert(resolveLiteRestoreEnabled(/*fr=*/true, /*noLite=*/false, /*forceLite=*/true) == true);
	assert(resolveFinWaitEnabled(/*modo3=*/true, /*fr=*/true, /*lite=*/true, false, false, true) == true);
	assert(resolveFinWaitEnabled(/*modo3=*/true, /*fr=*/true, /*lite=*/true, /*modo3NoFin=*/true, false, true) == false);

	// 1e. Explicit -xeguc-finwait opt-in works even in clean i915/xe modes (unless -xeguc-modo3-nofinwait overrides)
	assert(resolveFinWaitEnabled(/*modo3=*/true, /*fr=*/true, /*lite=*/false, false, /*forceFin=*/true, true) == true);
	assert(resolveFinWaitEnabled(/*modo3=*/true, /*fr=*/true, /*lite=*/false, true, /*forceFin=*/true, true) == false);

	// 1f. Scheduler 4 (!modo3) preserves existing xgArg("-wex-g15-guc70-nofinwait") semantics exactly
	assert(resolveFinWaitEnabled(/*modo3=*/false, true, false, false, false, /*legacyNoFin=*/true) == false);
	assert(resolveFinWaitEnabled(/*modo3=*/false, true, false, false, true, /*legacyNoFin=*/true) == false);
	assert(resolveFinWaitEnabled(/*modo3=*/false, true, false, false, true, /*legacyNoFin=*/false) == true);
	assert(resolveFinWaitEnabled(/*modo3=*/false, true, false, false, false, /*legacyNoFin=*/false) == true);

	// --- 2. g15M3oVigFire two-stage stall confirmation & adaptive delay ---

	VigEngineState st {};
	const uint16_t pendA[1] { 6 };
	const uint32_t hdA[1] { 0x00001200U };

	// Busy engine (MODE_IDLE=0) or running ring (h!=t) or invalid MMIO (0xFFFFFFFF) -> Active
	assert(evaluateVigiaEngine(st, 0x48040000U, 0x100U, 0x100U, 0x00000000U, pendA, hdA, 1) == VigAction::Active);
	assert(evaluateVigiaEngine(st, 0x48040000U, 0x100U, 0x140U, 0x00000200U, pendA, hdA, 1) == VigAction::Active);
	assert(evaluateVigiaEngine(st, 0x48040000U, 0x100U, 0x100U, 0xFFFFFFFFU, pendA, hdA, 1) == VigAction::Active);

	// First idle+pending observation -> Suspect (25 ms confirm)
	assert(evaluateVigiaEngine(st, 0x48040000U, 0x100U, 0x100U, 0x00000200U, pendA, hdA, 1) == VigAction::Suspect);
	assert(selectNextVigiaDelayMs(/*anySuspect=*/true, /*anyPending=*/true) == kVigConfirmPeriodMs);

	// Second observation (+25 ms) with same (rs, h) and same ctx LRC head -> Kick
	assert(evaluateVigiaEngine(st, 0x48040000U, 0x100U, 0x100U, 0x00000200U, pendA, hdA, 1) == VigAction::Kick);
	assert(st.stage == 0 && st.suspectId == kVigInvalidCtx);

	// False-kick protection: LRC head advanced -> stays Suspect
	assert(evaluateVigiaEngine(st, 0x48040000U, 0x100U, 0x100U, 0x00000200U, pendA, hdA, 1) == VigAction::Suspect);
	const uint32_t hdMoved[1] { 0x00001280U };
	assert(evaluateVigiaEngine(st, 0x48040000U, 0x100U, 0x100U, 0x00000200U, pendA, hdMoved, 1) == VigAction::Suspect);

	// False-kick protection: engine switched RING_START -> stays Suspect
	assert(evaluateVigiaEngine(st, 0x48050000U, 0x100U, 0x100U, 0x00000200U, pendA, hdMoved, 1) == VigAction::Suspect);

	// Suspect context found at index 1 with unchanged LRC head -> Kick
	const uint16_t pendTwo[2] { 5, 6 };
	const uint32_t hdTwo[2] { 0x00000400U, 0x00001280U };
	assert(evaluateVigiaEngine(st, 0x48050000U, 0x100U, 0x100U, 0x00000200U, pendTwo, hdTwo, 2) == VigAction::Kick);

	assert(selectNextVigiaDelayMs(true, true) == 25U);
	assert(selectNextVigiaDelayMs(false, true) == 50U);
	assert(selectNextVigiaDelayMs(false, false) == 250U);

	puts("test_m3_lite_restore_policy: ok");
	return 0;
}
