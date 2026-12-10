// Host-testable core logic for XeGuC fast g15V8h serialization queue:
// 1) Same-context self-wait pipelining (hardware ring is strictly FIFO per LRC)
// 2) Cross-context wait bitmask for lockless GPU completion IRQ wakeup
#ifndef XEGUC_KERN_V8H_FAST_HPP
#define XEGUC_KERN_V8H_FAST_HPP

#include <stdint.h>
#include <stddef.h>

namespace XEGUCV8HFast {

struct SegmentScan {
	bool hasWait = false;
	uint32_t waitOffset = 0;
	uint32_t waitVal = 0;
	bool hasWrite = false;
	uint32_t lastWriteVal = 0;
	bool parseOk = true;
};

// Scan ring segment [from, to) for:
// - the first MI_SEMAPHORE_WAIT on wantAddr not already satisfied by an earlier write in this segment
// - the last stamp write to wantAddr (PIPE_CONTROL post-sync, MI_FLUSH_DW post-sync, MI_STORE_DATA_IMM)
// Caller is responsible for cache-line flushing [from, to) before calling in kernel space.
inline SegmentScan scanSegment(const volatile uint32_t *ring, uint32_t sz, uint32_t from, uint32_t to, uint64_t wantAddr) {
	SegmentScan res {};
	if (!ring || sz < 0x1000 || (sz & (sz - 1)) || !wantAddr) {
		res.parseOk = false;
		return res;
	}
	uint32_t p = (from & 0x1FFFFCU) & (sz - 1);
	const uint32_t end = (to & 0x1FFFF8U) & (sz - 1);
	uint32_t rem = (end + sz - p) & (sz - 1);
	if (rem > 16384U) {
		rem = 16384U;
		res.parseOk = false;
	}
	const uint64_t want = wantAddr & ~3ULL;
	while (rem) {
		const uint32_t w = ring[p / 4];
		const uint32_t ty = w >> 29;
		uint32_t len = 0;
		uint32_t op = 0xFFU;
		if (ty == 0) {
			op = (w >> 23) & 0x3FU;
			len = (op < 0x10U) ? 1U : ((w & 0xFFU) + 2U);
		} else if (ty == 2 || ty == 3) {
			len = (w & 0xFFU) + 2U;
		} else {
			res.parseOk = false;
			break;
		}
		if (len * 4U > rem) {
			res.parseOk = false;
			break;
		}
		auto at = [&](uint32_t k) -> uint32_t {
			return ring[((p + 4U * k) & (sz - 1)) / 4];
		};
		auto a64 = [&](uint32_t lo) -> uint64_t {
			return (static_cast<uint64_t>(at(lo)) | (static_cast<uint64_t>(at(lo + 1) & 0xFFFFU) << 32)) & ~3ULL;
		};
		if (ty == 0 && op == 0x1CU && len >= 4 && a64(2) == want) {
			const uint32_t waitV = at(1);
			if (!res.hasWait && !(res.hasWrite && static_cast<int32_t>(res.lastWriteVal - waitV) >= 0)) {
				res.hasWait = true;
				res.waitOffset = p;
				res.waitVal = waitV;
			}
		} else if (ty == 3 && (w & 0xFFFF0000U) == 0x7A000000U && len >= 6 && ((at(1) >> 14) & 3U) == 1U && a64(2) == want) {
			res.hasWrite = true;
			res.lastWriteVal = at(4);
		} else if (ty == 0 && op == 0x26U && len >= 4 && ((w >> 14) & 3U) == 1U && a64(1) == want) {
			res.hasWrite = true;
			res.lastWriteVal = at(3);
		} else if (ty == 0 && op == 0x20U && len >= 4 && a64(1) == want) {
			res.hasWrite = true;
			res.lastWriteVal = at(3);
		}
		p = (p + 4U * len) & (sz - 1);
		rem -= 4U * len;
	}
	return res;
}

inline void clearOwnSent(int16_t &ownIdx, uint32_t &ownSent) {
	ownIdx = -1;
	ownSent = 0;
}

inline bool canSelfBypass(bool fastOn, bool ctxReady, int16_t ownIdx, uint32_t ownSent, int32_t idx, uint32_t waitVal) {
	return fastOn && ctxReady && idx >= 0 && idx < 64 && ownIdx == static_cast<int16_t>(idx) &&
	       static_cast<int32_t>(ownSent - waitVal) >= 0;
}

inline bool updateOwnSent(int16_t &ownIdx, uint32_t &ownSent, int32_t idx, const SegmentScan &scan) {
	if (!scan.parseOk || idx < 0 || idx >= 64) {
		clearOwnSent(ownIdx, ownSent);
		return false;
	}
	if (scan.hasWrite) {
		ownIdx = static_cast<int16_t>(idx);
		ownSent = scan.lastWriteVal;
		return true;
	}
	return false;
}

inline uint64_t waitMaskBit(int32_t idx) {
	return (idx >= 0 && idx < 64) ? (1ULL << static_cast<unsigned>(idx)) : 0ULL;
}

// ===== Modo 3 imitado (fila FIFO por indice no host, docs/engenharia/igguc-interface.md "Atalho para o modo atual") =====
// Sem serializeSubmission o anel nao traz mais a espera do proprio indice; a ordem dentro do indice vem da fila no host:
// um envio por indice em voo no GuC, o seguinte so sai quando o stamp que o anterior escreve no slot do indice chegou.
// scanM3 le o trecho [from, to): ultima escrita de stamp no slot do proprio indice (o valor que marca o fim do envio) e
// as esperas (MI_SEMAPHORE_WAIT) em qualquer slot da pagina de stamps que o proprio trecho nao satisfaz antes.
struct M3Wait {
	uint8_t idx;
	uint32_t val;
};

struct M3Scan {
	bool parseOk = true;
	bool hasOwnWrite = false;
	uint32_t ownWriteVal = 0;
	uint32_t nWait = 0;
	bool waitOverflow = false;   // mais de 8 esperas: as que sobraram nao entram na lista (parseOk continua)
	M3Wait wait[8] {};
};

inline M3Scan scanM3(const volatile uint32_t *ring, uint32_t sz, uint32_t from, uint32_t to, uint64_t stampBase, int32_t ownIdx) {
	M3Scan res {};
	if (!ring || sz < 0x1000 || (sz & (sz - 1)) || !stampBase || ownIdx < 0 || ownIdx >= 64) {
		res.parseOk = false;
		return res;
	}
	uint32_t p = (from & 0x1FFFFCU) & (sz - 1);
	const uint32_t end = (to & 0x1FFFF8U) & (sz - 1);
	uint32_t rem = (end + sz - p) & (sz - 1);
	if (rem > 16384U) {
		rem = 16384U;
		res.parseOk = false;
	}
	const uint64_t base = stampBase & ~63ULL;
	uint64_t wrote = 0;          // bit i: o trecho ja escreveu no slot i
	uint32_t wroteVal[64] {};
	auto slotOf = [&](uint64_t a) -> int32_t {
		if (a < base || a >= base + 64ULL * 64ULL || ((a - base) & 63ULL)) return -1;
		return static_cast<int32_t>((a - base) >> 6);
	};
	while (rem) {
		const uint32_t w = ring[p / 4];
		const uint32_t ty = w >> 29;
		uint32_t len = 0;
		uint32_t op = 0xFFU;
		if (ty == 0) {
			op = (w >> 23) & 0x3FU;
			len = (op < 0x10U) ? 1U : ((w & 0xFFU) + 2U);
		} else if (ty == 2 || ty == 3) {
			len = (w & 0xFFU) + 2U;
		} else {
			res.parseOk = false;
			break;
		}
		if (len * 4U > rem) {
			res.parseOk = false;
			break;
		}
		auto at = [&](uint32_t k) -> uint32_t {
			return ring[((p + 4U * k) & (sz - 1)) / 4];
		};
		auto a64 = [&](uint32_t lo) -> uint64_t {
			return (static_cast<uint64_t>(at(lo)) | (static_cast<uint64_t>(at(lo + 1) & 0xFFFFU) << 32)) & ~3ULL;
		};
		int32_t wi = -1;
		uint32_t wv = 0;
		if (ty == 0 && op == 0x1CU && len >= 4) {
			const int32_t si = slotOf(a64(2));
			const uint32_t v = at(1);
			if (si >= 0 && !((wrote >> si) & 1ULL && static_cast<int32_t>(wroteVal[si] - v) >= 0)) {
				bool dup = false;
				for (uint32_t k = 0; k < res.nWait; ++k)
					if (res.wait[k].idx == si) {
						if (static_cast<int32_t>(v - res.wait[k].val) > 0) res.wait[k].val = v;
						dup = true;
						break;
					}
				if (!dup) {
					if (res.nWait < 8) res.wait[res.nWait++] = M3Wait {static_cast<uint8_t>(si), v};
					else res.waitOverflow = true;
				}
			}
		} else if (ty == 3 && (w & 0xFFFF0000U) == 0x7A000000U && len >= 6 && ((at(1) >> 14) & 3U) == 1U) {
			wi = slotOf(a64(2));
			wv = at(4);
		} else if (ty == 0 && op == 0x26U && len >= 4 && ((w >> 14) & 3U) == 1U) {
			wi = slotOf(a64(1));
			wv = at(3);
		} else if (ty == 0 && op == 0x20U && len >= 4) {
			wi = slotOf(a64(1));
			wv = at(3);
		}
		if (wi >= 0) {
			wrote |= 1ULL << wi;
			wroteVal[wi] = wv;
			if (wi == ownIdx) {
				res.hasOwnWrite = true;
				res.ownWriteVal = wv;
			}
		}
		p = (p + 4U * len) & (sz - 1);
		rem -= 4U * len;
	}
	return res;
}

// O envio em voo no indice terminou? (slot >= valor que ele escreve; comparacao com volta, como as esperas da Apple)
inline bool m3FlyDone(bool busy, uint32_t flyVal, uint32_t slot) {
	return !busy || static_cast<int32_t>(slot - flyVal) >= 0;
}

} // namespace XEGUCV8HFast

#endif // XEGUC_KERN_V8H_FAST_HPP
