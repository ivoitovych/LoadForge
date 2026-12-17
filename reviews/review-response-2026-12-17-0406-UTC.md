# Independent review response, pull request #110: the journal and ipc fixes

- **Received:** 2026-12-17 04:06 UTC, on the pull request, state COMMENTED.
- **Reviewed:** commit `124edaa7c7bbc7b246bda72a227bdefa0fbff187` (already merged).
- **Method, as the reviewer states it:** static reading of the source; no tests were executed by the reviewer.
- **Reaction:** [reaction-plan-external-review-2026-12-17-0800-UTC.md](reaction-plan-external-review-2026-12-17-0800-UTC.md). The text below is the review as received, unaltered.

REVIEW ivoitovych COMMENTED submitted 2026-12-17T04:06:12Z on commit 124edaa7c7bbc7b246bda72a227bdefa0fbff187

Retrospective review of the merged PR, checked against its head commit `124edaa7` and the surrounding code. The framing change correctly carries completed records alongside a framing fault, and the 128-bit slice arithmetic, roster guard, and replacement-tally handling look sound in the paths inspected.

I found **two journal consistency/classification issues** and **one lower-priority IPC state-contract issue** (inline comments). These are code-inspection findings, not claims that I ran the project's tests; the PR reports 4,966 passing tests. No files or merge state were changed.

3 inline comments
--- INLINE FINDING 1 at src/controller/journal/format.cpp line 168 (line numbers are of the reviewed PR head, not of main)

**[P2] Reject invalid elapsed times before writing a journal record.** `decode_entry()` now rejects negative `elapsed_ns`, but `FormatWriter::append()` in `journal.cpp` still checks only label sizes and then writes `encode_entry(entry)` unchanged. Thus `Entry{.elapsed_ns = -1}` can be appended and closed successfully, yet `replay()` returns `kCorrupt` for the journal this very writer produced. Either validate the invariant at `append()` (with an explicit error and contract test) or preserve writer/reader compatibility; successful append should produce a replayable entry.

--- INLINE FINDING 2 at src/controller/journal/format.cpp line 93 (line numbers are of the reviewed PR head, not of main)

**[P2] Validate all already-visible entry invariants when classifying a short tail.** `could_be_cut_short()` checks type and label lengths but not the negative elapsed time or reserved presence bits which `decode_entry()` now rejects. For example, a short payload prefix consisting of `kEntry`, eight zero elapsed-time bytes, and presence byte `0x80`, with a claimed length of 100, is reported `kTornTail`; no valid entry can begin with that prefix. This misclassifies detectable corruption as a power-cut tail, contrary to the new 'could be a valid record prefix' criterion. Check these fields once the prefix contains them (and consider absent-optionals when visible), and add partial-record tests.

--- INLINE FINDING 3 at src/worker/ipc/record.cpp line 271 (line numbers are of the reviewed PR head, not of main)

**[P3] Preserve a truncation fault on later `drain()` calls.** This EOF path sets `ended_ = true` and returns `end_of_stream=true, fault=kTruncated` when `reader_.finish()` finds a partial frame. But the next call hits the earlier `if (ended_)` branch and returns a clean `end_of_stream=true` with **no** fault. The new `Drained` contract says a fault is final, and corrupt-frame faults *are* sticky. Cache/return the terminal fault in the `ended_` branch as well, and test two drains after truncated EOF. Current immediate callers may close on the first fault, but the API's final-state invariant does not hold.

1 conversation comments
COMMENT ivoitovych 2026-12-17T04:06:23Z
**Independent retrospective review — summary (PR already merged)**

I submitted a `COMMENT` review on head `124edaa7` with three inline findings:

1. **P2 — Journal write/read contract:** `FormatWriter::append()` succeeds on negative `elapsed_ns` even though the newly tightened decoder rejects it, making a successfully written journal replay as corrupt.
2. **P2 — Short-tail classification:** `could_be_cut_short()` can label a demonstrably invalid prefix (e.g. reserved presence bit set) as a torn tail rather than corruption.
3. **P3 — EOF fault persistence:** after an EOF with an incomplete frame, the first `RecordSource::drain()` reports truncation, but a second returns clean EOF and loses the fault.

**Positive assessment:** The core aim of preserving whole records before a framing error is correctly reflected in both callers. The widened slice calculation, clamped wait interval, roster-overflow guard, and replacement-tally accounting appear reasonable from inspection.

**Suggested next action:** add focused regressions for these three cases and align the journal writer/reader invariants. This was a static/source review; I did not execute the project's tests. No approval or merge action was taken.

