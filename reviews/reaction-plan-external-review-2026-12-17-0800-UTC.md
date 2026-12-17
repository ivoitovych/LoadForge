# Reaction plan: external review of #110, the journal and ipc fixes

**Written:** 2026-12-17 08:00 UTC

The review: [review-response-2026-12-17-0406-UTC.md](review-response-2026-12-17-0406-UTC.md), three findings, all by reading. Each is a claim until a test fails on the unchanged code. The three failing tests were committed first ("Failing tests for three findings of the review of the journal and ipc fixes") and fail on `main` as quoted below.

## F1 [P2]: the writer accepts an entry the reader refuses

**Verdict: CONFIRMED.**

`FormatWriter::append` checked only the label sizes; `decode_entry` refuses a negative `elapsed_ns`. Test `JournalContract.AnEntryTheReaderWouldRefuseIsRefusedAndWritesNothing`, run against the real writer and the reference one:

```
journal_contract.hpp:209: Failure   Actual: true   (append of elapsed_ns = -1 succeeded)
journal_contract.hpp:210: Failure   94 bytes were written, expected 0
journal_contract.hpp:212: Failure   replay ended corrupt (4) after a successful close, expected terminated (1)
```

Options: (a) refuse the entry at `append` with a new fault; (b) clamp a negative time to zero; (c) let the reader accept a negative time again. (b) writes a number the caller did not give and hides the caller's bug; (c) undoes the reader's check, which the journal format document states ("elapsed_ns, not negative") and which keeps a flipped sign bit from being read as an entry. Chosen **(a)**: `JournalFault::kInvalid`, "entry invalid", added at the end of the enum (additive), nothing written, the writer stays open. The reference journal in `tests/contracts/` does the same, so the contract says it for every implementation. The controller never produces a negative time (`elapsed_ns` is a difference of monotonic readings), so no behaviour of a run changes.

## F2 [P2]: a short tail with an impossible prefix is called a cut write

**Verdict: CONFIRMED.**

`could_be_cut_short` checked the type and the label sizes only. Test `JournalScan.ABytesPrefixNoEntryCouldStartWithIsCorruptWhateverTheLength`:

```
format_test.cpp:262: negative elapsed time     expected corrupt (4), got torn tail (3)
format_test.cpp:266: reserved presence bit     expected corrupt (4), got torn tail (3)
format_test.cpp:272: an absent field's bytes   expected corrupt (4), got torn tail (3)
```

The reviewer's example (type, eight zero bytes, presence `0x80`, claimed length 100) is the second case. The third is the reviewer's "consider absent optionals when visible". The check is made as soon as the byte is in the prefix: the sign byte of the time, the presence byte, and each byte of the optionals' block against the presence bits, once both label sizes give its position. A present field's bytes (any value) and every cut of a valid record stay a torn tail; the existing "every cut of a record is a torn tail" test covers the second.

## F3 [P3]: a second drain after a truncated end loses the fault

**Verdict: CONFIRMED.**

`RecordSource::drain` set `ended_` on the read that returned 0 and reported the reader's truncation; the next call took the `ended_` branch and returned a clean end. Test `RecordSourceTest.ATruncationFaultIsFinalAndEveryLaterDrainReportsIt`:

```
record_test.cpp:618: second drain has a fault   Actual: false   Expected: true
```

Read by control flow, the callers close on the first fault; that holds, so no run behaved wrongly, but the contract of `Drained` ("a fault is final") did not hold for the end of stream, and a caller that drains once more (a reaping path) would take a truncated channel for a clean one. Fix: the `ended_` branch reports the reader's fault when it has one (`finish()` is idempotent and keeps the error). Nothing is read past the end, as the test also checks. A clean end is still clean twice.
