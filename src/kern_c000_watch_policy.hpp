// Host-testable policy for XeGuC GUC_STATUS (0xC000) watchdog & wake verification:
// Prevents false panics when an unguarded MMIO read of 0xC000 lands on a transient
// GuC RC6 sleep/wake transition (e.g. 0x800301ec -> 0x8005f0ec within microseconds).
#ifndef XEGUC_KERN_C000_WATCH_POLICY_HPP
#define XEGUC_KERN_C000_WATCH_POLICY_HPP

#include <stdint.h>

namespace XEGUCC000Watch {

enum class WatchAction : uint8_t {
	Ok = 0,              // Normal READY / transient recovered / recovery already active / sleep unacked
	TriggerRecovery = 1, // Confirmed non-READY in recovery mode -> kick g15E7Full()
	Panic = 2,           // Legacy mode (-xeguc-no-c000fix) or -wex-g15-guc70-hangpanic
};

// True when GUC_STATUS (0xC000) ukernel status field [15:8] is READY (0xF0).
inline bool isGucReady(uint32_t gs) {
	return ((gs >> 8) & 0xFFU) == 0xF0U;
}

// Fast-path filter on an unguarded 0xC000 read (matches original guard):
// Only returns true when the raw read is non-zero, non-0xFFFFFFFF, and not READY,
// avoiding unnecessary FORCEWAKE_GT wakes on healthy 10 s ticks.
inline bool needsConfirm(bool busy, bool dead, uint32_t rawGs) {
	if (busy || dead) return false;
	if (rawGs == 0 || rawGs == 0xFFFFFFFFU) return false;
	return !isGucReady(rawGs);
}

// Decide watchdog action after acquiring FORCEWAKE_GT (bit 8) and polling 0xC000
// over the bounded debounce window (20 ms).
inline WatchAction evaluateConfirmed(
	bool fixOn,
	bool hangPanic,
	bool busyOrDeadAfter,
	bool fwAck,
	uint32_t confirmedGs) {
	if (!fixOn) return WatchAction::Panic;
	if (busyOrDeadAfter) return WatchAction::Ok;
	if (isGucReady(confirmedGs)) return WatchAction::Ok;
	if (!fwAck && (confirmedGs == 0 || confirmedGs == 0xFFFFFFFFU)) return WatchAction::Ok;
	return hangPanic ? WatchAction::Panic : WatchAction::TriggerRecovery;
}

// Decide whether post-wake 3 s check (g15E8WakeCheck) needs a GuC reload after confirmation.
inline bool wakeNeedsReload(bool fixOn, bool fwAck, uint32_t confirmedGs) {
	if (isGucReady(confirmedGs)) return false;
	if (fixOn && !fwAck && (confirmedGs == 0 || confirmedGs == 0xFFFFFFFFU)) return false;
	return true;
}

} // namespace XEGUCC000Watch

#endif // XEGUC_KERN_C000_WATCH_POLICY_HPP
