# Integration status (experimental, not release validation)
Baseline fc0e217 / CI 47360830927. PR1-4,7-10,12 already in ancestry.
PR5/6 history merged with ours strategy intentionally: exact current
HUDless output and managed lineage supersede old implementation; legacy
PresentCopyTrace crop readback is retained in original branch history,
NOT enabled or ported into the current GPU lifetime/queue path.
PR11 release package, installer, license/README/templates and controls
integrated, preserving latest runtime mailbox, SR epoch, motion-gap and blur.
Old release two-DLL build retired; CI player and diagnostic artifacts separate.
Do not equate ancestry with runtime validation or merge with publication.
No branch deletion or removal of prior evidence. Main integration requires
successful CI and actual race validation. No stale/zero motion, forced FG
or cross-frame blur mismatch. See FH2_RACE_MOTION_TRACE.md.
