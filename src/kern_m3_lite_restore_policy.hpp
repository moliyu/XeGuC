#pragma once
#include <stdint.h>

namespace XEGUCM3LiteVigia {

// Linux i915 and xe never set GUC_CTL_ENABLE_LITE_RESTORE (GUC_CTL_FEATURE bit 4)
// and CTX_DESC_FORCE_RESTORE (hwlrca_lo bit 2) simultaneously:
//   - i915 (intel_guc.c + intel_lrc.c): FORCE_RESTORE = 1, ENABLE_LITE_RESTORE = 0
//   - xe   (xe_guc.c + xe_lrc.c):       FORCE_RESTORE = 0, ENABLE_LITE_RESTORE = 1
// Setting both instructs GuC 70 to schedule lite-restores while instructing Gen12 CS
// hardware to reject lite-restores and force full preempt + save/restore, causing
// frequent lost scheduling on closing windows (M3Vigia stalls).

inline bool resolveForceRestoreEnabled(bool argNoFr) {
	return !argNoFr;
}

inline bool resolveLiteRestoreEnabled(bool forceRestoreEnabled, bool argNoLite, bool argForceLite) {
	if (argNoLite) return false;
	if (argForceLite) return true;
	return !forceRestoreEnabled;
}

// g15FinWait was introduced to work around closing-window stalls when FORCE_RESTORE
// and ENABLE_LITE_RESTORE conflicted. Once they are mutually exclusive, the 2 ms
// spin-wait under g15E4Lock is unnecessary by default in Scheduler 3 (still opt-in
// via -xeguc-finwait and opt-out via -xeguc-modo3-nofinwait).
inline bool resolveFinWaitEnabled(
	bool modo3,
	bool forceRestoreEnabled,
	bool liteRestoreEnabled,
	bool argModo3NoFinWait,
	bool argForceFinWait,
	bool legacyNoFinWait) {
	if (modo3) {
		if (argModo3NoFinWait) return false;
		if (argForceFinWait) return true;
		return forceRestoreEnabled && liteRestoreEnabled;
	}
	return !legacyNoFinWait;
}

static constexpr uint32_t kVigIdlePeriodMs = 250U;
static constexpr uint32_t kVigActivePeriodMs = 50U;
static constexpr uint32_t kVigConfirmPeriodMs = 25U;
static constexpr uint16_t kVigInvalidCtx = 0xFFFFU;

struct VigEngineState {
	uint32_t lastRingStart = 0;
	uint32_t lastHead = 0;
	uint16_t suspectId = kVigInvalidCtx;
	uint32_t suspectLrcHead = 0;
	uint8_t stage = 0; // 0 = clear, 1 = idle+pending spotted, awaiting confirmation

	void reset() {
		stage = 0;
		suspectId = kVigInvalidCtx;
		suspectLrcHead = 0;
	}
};

enum class VigAction : uint8_t {
	Active = 0,  // Engine running (not MODE_IDLE or head != tail) or no pending contexts
	Suspect = 1, // First observation of MODE_IDLE + pending work (or target changed)
	Kick = 2,    // Confirmed: engine stayed MODE_IDLE at same (rs, h) AND ctx LRC head unchanged
};

inline VigAction evaluateVigiaEngine(
	VigEngineState &st,
	uint32_t ringStart,
	uint32_t ringHead,
	uint32_t ringTail,
	uint32_t miMode,
	const uint16_t *pendIds,
	const uint32_t *pendLrcHeads,
	uint32_t pendCount) {
	const uint32_t h = ringHead & 0x1FFFFCU;
	const uint32_t t = ringTail & 0x1FFFF8U;
	const bool engineIdle = (h == t) && ((miMode & 0x200U) != 0) && (miMode != 0xFFFFFFFFU);
	if (!engineIdle || pendCount == 0 || !pendIds || !pendLrcHeads) {
		st.lastRingStart = ringStart;
		st.lastHead = h;
		st.reset();
		return VigAction::Active;
	}

	if (st.stage == 1 && ringStart == st.lastRingStart && h == st.lastHead) {
		for (uint32_t i = 0; i < pendCount; ++i) {
			if (pendIds[i] == st.suspectId && (pendLrcHeads[i] & 0x1FFFFCU) == st.suspectLrcHead) {
				st.reset();
				return VigAction::Kick;
			}
		}
	}

	st.lastRingStart = ringStart;
	st.lastHead = h;
	st.suspectId = pendIds[0];
	st.suspectLrcHead = pendLrcHeads[0] & 0x1FFFFCU;
	st.stage = 1;
	return VigAction::Suspect;
}

inline uint32_t selectNextVigiaDelayMs(bool anySuspect, bool anyPending) {
	if (anySuspect) return kVigConfirmPeriodMs;
	if (anyPending) return kVigActivePeriodMs;
	return kVigIdlePeriodMs;
}

} // namespace XEGUCM3LiteVigia
