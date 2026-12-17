# Journal fragment 38 — the findings of the outside review of the journal and ipc fixes

**Written:** 2026-12-17 08:00 UTC
**Work item:** the review of #110 (`reviews/review-response-2026-12-17-0406-UTC.md`); verdicts and evidence in `reviews/reaction-plan-external-review-2026-12-17-0800-UTC.md`.
**Branch:** `fix/journal-ipc-review-findings`, from `main` at `f2ea505`.
**Change:** `src/controller/journal/{journal.hpp,journal.cpp,format.hpp,format.cpp}`, `src/worker/ipc/record.cpp`; tests, including the journal contract and its reference.

## What is done

- The writer refuses an entry the reader would refuse (a negative `elapsed_ns`) with `JournalFault::kInvalid`, and writes nothing: a journal that was written successfully replays.
- A short tail is a torn tail only if its visible bytes could start a valid entry: the sign of the time, the reserved presence bits and the zero bytes of an absent optional are checked as soon as they are in the prefix.
- `RecordSource::drain` reports a truncation on every call after the end, not only the first.

## Decisions

### D1. Refuse at the writer; do not clamp and do not loosen the reader

Clamping writes a time nobody gave and hides a caller's bug; loosening the reader lets a flipped sign bit read as an entry. The new fault is additive at the end of the enum. The decision is cheap to reverse: no run produces a negative time.

### D2. One rule for a whole record and for a cut one

`could_be_cut_short` now applies the same field rules as `decode_entry` to the bytes it has. When a rule is added to the decoder, the prefix check needs it too; the format header says so next to the list.

## Traps

- A fixed test of a prefix needs the length to be consistent with the label sizes in it, otherwise the test passes for the old reason (a length no entry can have) and proves nothing about the new check. The absent-field case uses 68, the exact length of an entry with two empty labels.
- The journal format tests are their own binary, `loadforge_unit_controller_journal_tests`, not part of `loadforge_unit_tests`.
