#ifndef FH2_BOKEH_LINEAGE_POLICY_H
#define FH2_BOKEH_LINEAGE_POLICY_H
#include <stdint.h>
#include <string.h>

/* Release hold: recovered source has no retired-fence ownership for the
   eight rotating source copies, and unknown dispatch writes remain unproven.
   Do not enable this path until both contracts are implemented and tested.
   The exact recovered experiment is preserved in the recovery branch. */
enum { AZBK_DELTA_GPU_PROVEN = 0 };

/* CPU-recorded lineage for the FH2 cutscene bokeh DOF input of 479be24a.
   Proven from disassembly (writer-shader run):
     8be9a6a4 (fullscreen DrawInstanced 3,1,0,0): o0 = txSource(t0) sampled at
       the pixel UV; bright high-CoC pixels are appended to a UAV and set to 0.
     6aae0131 (ExecuteIndirect): bokeh sprites drawn into the same RTV.
   The extraction source is copied into an owned texture immediately before
   the extraction draw (where the game itself reads it), so later reuse or
   aliasing of the source does not matter. The derived target is accepted
   only for the same list, recording and resolve, when every observed write
   to it after the extraction is a sprite draw. Any unknown write to the
   target is terminal for the recording. Addresses are never dereferenced. */
typedef struct {
    uintptr_t list, target, source, copy;
    uint64_t recording, resolve, target_id, source_id;
    unsigned sprites, valid, uav_risk, shader_writes;
    const char *reason; /* last invalidation reason, diagnostic only */
} AzbkLineage;

enum { AZBK_OTHER = 0, AZBK_EXTRACT = 1, AZBK_SPRITE = 2 };

/* uav_risk: the target may be written by a dispatch (UAV/simultaneous). */
static inline void azbk_begin(AzbkLineage *p, uintptr_t list, uint64_t recording, uint64_t resolve,
                              uintptr_t target, uint64_t target_id, uintptr_t source, uint64_t source_id,
                              uintptr_t copy, unsigned uav_risk) {
    memset(p, 0, sizeof(*p));
    if(!list || !recording || !target || !target_id || !source || !source_id || target == source || !copy ||
       copy == target || copy == source) { p->reason = "begin"; return; }
    p->list = list; p->recording = recording; p->resolve = resolve;
    p->target = target; p->target_id = target_id; p->source = source; p->source_id = source_id;
    p->copy = copy; p->uav_risk = uav_risk; p->valid = 1;
}
static inline int azbk_same(const AzbkLineage *p, uintptr_t list, uint64_t recording) {
    return p->valid && p->list == list && p->recording == recording && recording;
}
static inline void azbk_fail(AzbkLineage *p, const char *reason) { p->valid = 0; p->reason = reason; }
/* One observed command in the same recording after the extraction.
   rt_target: the command writes through an RTV of the target.
   dst: explicit write destination (copy, clear, discard, ...), 0 if none.
   compute: a dispatch (unknown UAV writes). */
static inline void azbk_work(AzbkLineage *p, uintptr_t list, uint64_t recording, int kind,
                             int rt_target, uintptr_t dst, int compute) {
    if(!p->valid || p->list != list) return;
    if(p->recording != recording) { azbk_fail(p, "recording"); return; }
    if(dst && dst == p->target) { azbk_fail(p, "target_write"); return; }
    if(dst && dst == p->copy) { azbk_fail(p, "copy_write"); return; }
    /* Dispatches in the same recording are same-frame shader transforms of
       the target (the cutscene DOF composites in compute). They keep the
       lineage: the delta transfer reproduces whatever they change. */
    if(compute) ++p->shader_writes;
    if(rt_target) {
        if(kind == AZBK_SPRITE) ++p->sprites;
        else azbk_fail(p, "target_rtv_other");
    }
}
/* A barrier on the list. Transitions: the target may only enter
   RENDER_TARGET/UNORDERED_ACCESS (same-frame shader writes) or read states;
   copy/resolve destinations replace content and are terminal.
   Aliasing: only a barrier that names the target is terminal; a NULL or
   unrelated resource cannot invalidate content the game itself still reads
   through the target in 479be24a. */
static inline void azbk_barrier(AzbkLineage *p, uintptr_t list, uintptr_t res, int write_state,
                                int render_target_only, int aliasing) {
    if(!p->valid || p->list != list || !res) return;
    if(res == p->copy) { azbk_fail(p, "copy_barrier"); return; }
    if(res != p->target) return;
    if(aliasing) azbk_fail(p, "target_aliasing");
    else if(write_state && !render_target_only) azbk_fail(p, "target_write_state");
    else if(write_state) ++p->shader_writes;
}
static inline int azbk_accept(const AzbkLineage *p, uintptr_t list, uint64_t recording, uint64_t resolve,
                              uintptr_t input, uint64_t input_id, uintptr_t scene, uint64_t scene_id) {
    return azbk_same(p, list, recording) && p->resolve == resolve &&
           input == p->target && input_id == p->target_id &&
           scene == p->source && scene_id == p->source_id && p->copy;
}
#endif
