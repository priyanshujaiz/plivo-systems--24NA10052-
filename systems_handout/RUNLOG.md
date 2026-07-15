# RUNLOG

All runs: 30-second duration, 127.0.0.1, `make && python3 run.py ...`

---

## Baseline (naive C sender/receiver, before rewrite)

| profile | delay_ms | miss% | overhead | result | notes |
|---------|----------|-------|----------|--------|-------|
| A | 150 | ~99% | 1.00x | INVALID | No recovery, no jitter buffer. Every dropped packet is a permanent miss. |

**Why it fails:** Sender forwards frames once with no redundancy. Receiver passes whatever arrives directly to player — reordered frames arrive out of order, dropped frames never arrive, jitter causes late delivery. The harness player requires frame i to arrive before `t0 + delay_ms + i*20ms`; with no buffer the receiver has no mechanism to absorb jitter at all.

---

## Phase 1 — C++ skeleton, wire protocol, jitter buffer (no FEC)

| profile | delay_ms | miss% | overhead | result | notes |
|---------|----------|-------|----------|--------|-------|
| A | 150 | 99.93% | 1.31x | INVALID | Jitter buffer and playout clock working, but all frames missed due to timing bug. |

**What changed:** Rewrote sender and receiver in C++. Added 8-byte wire header (`type/seq/gid/gpos`), 256-slot circular jitter buffer, and two-thread receiver (recv + playout clock using `sleep_until`).

**What broke:** `sleep_until` fires at exactly the deadline, then the packet traverses loopback and arrives at the player *after* the deadline. On WSL, `sleep_until` granularity is ~10ms, making this systematic.

**Fix applied:** Replaced `sleep_until` with a hybrid: coarse sleep until 15ms before target, then busy-spin to target, then send 2ms before the absolute deadline. Packet now arrives ~1ms before the deadline.

---

## Phase 2 — XOR FEC, FEC_N=4

| profile | delay_ms | miss% | overhead | result | notes |
|---------|----------|-------|----------|--------|-------|
| A | 150 | 0.27% | 1.31x | **VALID** | 42 dropped, FEC recovered all but 4. |
| B | 150 | 1.13% | 1.31x | INVALID | 108 dropped. 5% loss with N=4 → too many 2-loss groups. |

**What changed:** Sender accumulates groups of N=4 frames, computes XOR parity after the 4th frame, sends as `T_PARITY` packet. Receiver maintains per-group state; when a group has 3 of 4 data frames plus parity, reconstructs the missing frame before playout deadline.

**Why B fails:** With N=4, each group contains 5 packets (4 data + 1 parity). At 5% loss, P(≥2 losses per group) ≈ 1.4%, giving a ~0.35% per-frame unrecoverable miss rate — which with seed=1's actual drop pattern landed at 1.13%, over the 1% cap.

---

## Phase 2b — FEC_N=3

| profile | delay_ms | miss% | overhead | result | notes |
|---------|----------|-------|----------|--------|-------|
| B | 150 | 0.67% | 1.40x | **VALID** | Reduced group size shrinks unrecoverable floor. |
| B | 120 | 0.80% | 1.40x | **VALID** | Still within cap with margin. |
| A | 100 | 0.13% | 1.40x | **VALID** | Profile A is mild, easy at 100ms. |
| B | 100 | 1.80% | 1.40x | INVALID | Timing failures appear: parity arrives 40ms after group start, exhausts jitter budget. |
| B | 90  | 2.93% | 1.40x | INVALID | Worse — parity timing problem compounds. |
| B | 85  | 3.20% | 1.40x | INVALID | Diminishing returns; timing dominated. |

**Why B breaks below 120ms with N=3:** With N=3, the parity packet is sent 40ms after the first frame of the group (sender must wait for all 3 frames). If the first frame of a group is lost, reconstruction requires parity, which arrives at `t0 + 40ms + relay_jitter`. Profile B jitter max = 80ms, so parity can arrive up to 120ms after the first frame. At delay_ms=100ms (effective 98ms after send-early offset), jitter > 58ms makes parity arrive after the playout deadline — unrecoverable. P(jitter > 58ms) ≈ 37% for B, causing a large timing-failure tail.

**Key insight:** The structural parity lag is `(N-1) * 20ms`. Reducing N is the fix for the timing-failure tail.

---

## Phase 3 — FEC_N=2 (final configuration)

| profile | delay_ms | seed | miss% | overhead | result | notes |
|---------|----------|------|-------|----------|--------|-------|
| B | 100 | 1 | 0.93% | 1.57x | **VALID** | Worst seed at 100ms, barely under cap. |
| B | 100 | 2 | 0.80% | 1.57x | **VALID** | |
| B | 100 | 3 | 0.53% | 1.57x | **VALID** | |
| B | 110 | 1 | 0.80% | 1.57x | **VALID** | Worst seed at 110ms: 0.80%, 20bp margin. |
| B | 110 | 2 | 0.53% | 1.57x | **VALID** | |
| B | 110 | 3 | 0.47% | 1.57x | **VALID** | |

**What changed:** `FEC_N` reduced from 3 to 2. Structural parity lag drops from 40ms to 20ms (only 1 frame lag). Unrecoverable group floor drops: P(both packets lost at 5%) ≈ 0.25% vs 0.71% at N=3. Both axes improve simultaneously.

**Overhead at N=2:** 168B data + 84B parity amortized = 252B/frame. 252/160 = 1.575×. Still well under 2× cap.

**Decision:** Lock `delay_ms = 110`. Worst-of-3 across seeds = 0.80%, giving a comfortable margin vs the 1% cap. delay_ms=100ms worst-of-3 = 0.93% — too close to the edge for unseen hidden profiles.

---

## Final submission configuration

- **Language:** C++17
- **FEC:** XOR parity, N=2 (groups of 2 data frames + 1 parity)
- **delay_ms:** 110
- **Overhead:** 1.57×
- **Worst observed miss rate:** 0.93% (profile B, seed 1, delay_ms=100) / 0.80% (delay_ms=110)
