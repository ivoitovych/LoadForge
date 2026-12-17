# Journal fragment 41 — the weekly mutation sweep, telemetry sources

**Written:** 2026-12-17
**Change:** tests under `tests/unit/telemetry/sources`, one setter in `tests/support/fake_syscalls.hpp`, and two behaviour-preserving edits in `src/telemetry/sources` (below). `tools/mutation-allowlist.txt` is unchanged and empty. No mutant exposed dead or wrong code.
**Evidence:** the logs of the sweep of 2026-12-14 (11 surviving mutants in the shards `telemetry-sources-{power,frequency,counters,fan,thermal}`), and a local replay of each shard with Mull 0.34.2 (`mull-runner-18`, LLVM 18): one `tools/mutation-gate.py` run per shard, scope `src/telemetry/sources/<unit>`, with the shard's own test program. After the last change every shard ends "0 unexplained, 0 allowed, 0 stale" with exit 0.

## Killed by a test

**1. A descriptor numbered 0 (power, three mutants: `fd >= 0` as `fd > 0` at the serve, the close and the sample).** The perf counters are told from the powercap files by `fd >= 0`. A process started with its standard input closed is given descriptor 0 by the kernel, and the mutant would then read such a counter as a powercap file, never read it, and leak it. The fake kernel numbered its counters from 400, so the case never arose. `number_perf_events_from` (the counterpart of `number_pipes_from`) numbers them from 0, and the new test reads and closes two counters on descriptors 0 and 1.

**2. One provider with advice, among those that have none (power, `++actionable` and `actionable > 1`).** Remedies are labelled with their provider only when more than one provider has advice to give. The tests asked that the absent provider's advice be missing, and that the denied one's be present, but not that it stand without a label. They now compare the whole remedy with the one provider's own text. With `actionable > 1` as `>= 1` the label appears; with `++` as `--` the count wraps and the label appears too.

**3. The largest PMU type number (power, `type > UINT32_MAX` as `>=`).** The case table refused 4294967305 but never held 4294967295, the largest number the type can carry. It is added, and accepted.

**4. The place of a bad tick count (frequency, `field + 1` as `field - 1`).** The detail of a malformed `/proc/stat` line says which field is not a count. The tests required only that a detail exist. Three lines now pin the first, a middle and a late field (1, 3 and 11).

**5. The last input of a chip (fan, `input <= 255` as `< 255`).** The test for input 255 counted statuses, and with the bound one short there is still one status, the absence "no fan". It now requires that status to be the reading of fan255, with its series number.

**6. A factor that is not 1 (thermal, `raw * multiplier` as `raw / multiplier`).** The temperature channel is the only user of the factor of 1 in this shard (millidegrees are divided, not multiplied), so its tests could not tell the two apart. The frequency source uses a factor of 1000, which a test of that shard sees but this shard's does not. The channel is now read directly with a factor of 1000 and a divisor of 8.

## Equivalent as written: rewritten so the mutant cannot exist (JOURNAL §2.28)

**7. `busy >= 2^63` in `utilisation` (frequency).** The test `busy >= kBackwards || total >= kBackwards || total == 0 || busy > total` has a first term that no input can make decisive: when `total < 2^63` and `busy >= 2^63`, `busy > total` already holds, and when `total >= 2^63` the second term holds. The first term is removed. Behaviour is preserved because every input it rejected is rejected by one of the remaining terms.

**8. `reserve(kEvents.size() + 1)` (counters).** A capacity hint: `+` as `-` changes nothing a caller can see, only how often the vector grows. It is removed. Behaviour is preserved because the capacity of a returned vector is not part of what the source promises, and no reference into it is held across an insertion.

## The range of the thermal channel

The check `number < minimum || number > maximum` of the channel had no surviving mutant. The bounds it holds today are those of the thermal source (the lowest being absolute zero in millidegrees, -273150, which is accepted); this change does not move them. A plausibility floor for sensors that report 0 K without a fault file is a separate change.

## Allowlist: empty

Nothing was entered.
