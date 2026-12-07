#ifndef AZIMUTH_POSTFX_CANDIDATE_POLICY_H
#define AZIMUTH_POSTFX_CANDIDATE_POLICY_H
/* A shader match alone does not belong to this resolve's scene chain.
   Keep the one-attempt rule for a related candidate, including a related
   candidate whose draw/state checks fail. Unrelated passes cannot consume
   the slot or close the group before its own Final is observed. This is
   permitted only for a known target disjoint from all tracked inputs and
   intermediate outputs. A possible write into that chain poisons the
   remaining stages: a later address match cannot prove the old SR snapshot
   still matches the native image. Return -1 for that invalidation. */
static inline int azpv_claim_postfx(unsigned *seen, unsigned bit,
                                  int identity_chain, int final_mode_matches,
                                  int known_disjoint_target) {
    if (!seen || (bit != 1u && bit != 2u && bit != 4u)) return 0;
    if (!identity_chain || !final_mode_matches) {
        if (!known_disjoint_target) { *seen |= 7u; return -1; }
        return 0;
    }
    if (*seen & bit) return 0;
    *seen |= bit;
    return 1;
}
#endif
