#ifndef FH2_BOKEH_LINEAGE_POLICY_H
#define FH2_BOKEH_LINEAGE_POLICY_H
#include <stdint.h>
#include <string.h>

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
enum { AZBK_UAV_ABSENT = 0, AZBK_UAV_TARGET = 1, AZBK_UAV_UNKNOWN = 2 };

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
   compute: a dispatch. uav_state: AZBK_UAV_* classification from bound UAV inspection. */
static inline void azbk_work(AzbkLineage *p, uintptr_t list, uint64_t recording, int kind,
                             int rt_target, uintptr_t dst, int compute, int uav_state) {
    if(!p->valid || p->list != list) return;
    if(p->recording != recording) { azbk_fail(p, "recording"); return; }
    if(dst && dst == p->target) { azbk_fail(p, "target_write"); return; }
    if(dst && dst == p->copy) { azbk_fail(p, "copy_write"); return; }
    /* Dispatches in the same recording keep lineage only if UAV risk is absent
       or bound UAV inspection proved either absence or known target transform. */
    if(compute) {
        if(p->uav_risk) {
            if(uav_state == AZBK_UAV_UNKNOWN) { azbk_fail(p, "compute_uav_unknown"); return; }
            if(uav_state == AZBK_UAV_TARGET) ++p->shader_writes;
        }
    }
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

/* GPU-fence ownership state machine for extraction source copy textures.
   A copy slot cannot be reused while still recorded on an open list,
   while submitting/submitted before Reset + fence completion, or if quarantined. */
enum {
    AZBK_COPY_FREE = 0,
    AZBK_COPY_RESERVED = 1,
    AZBK_COPY_RECORDED = 2,
    AZBK_COPY_SUBMITTING = 3,
    AZBK_COPY_SUBMITTED = 4,
    AZBK_COPY_QUARANTINED = 5
};
typedef struct {
    int state, current;
    uintptr_t list;
    uint64_t recording, fence_value;
} AzbkCopyLife;
static inline int azbk_copy_try_reserve(AzbkCopyLife *c) {
    if(c->state != AZBK_COPY_FREE || c->current) return 0;
    c->state = AZBK_COPY_RESERVED;
    return 1;
}
static inline int azbk_copy_commit_record(AzbkCopyLife *c, uintptr_t list, uint64_t recording,
                                          uint64_t fence_value, int recorded) {
    if(c->state != AZBK_COPY_RESERVED) return 0;
    if(!recorded || !list || !recording || !fence_value) {
        memset(c, 0, sizeof(*c));
        return 0;
    }
    c->state = AZBK_COPY_RECORDED;
    c->current = 1;
    c->list = list;
    c->recording = recording;
    c->fence_value = fence_value;
    return 1;
}
static inline void azbk_copy_on_reset(AzbkCopyLife *c, uintptr_t list) {
    if(!c->current || c->list != list) return;
    c->current = 0;
    if(c->state == AZBK_COPY_RECORDED) memset(c, 0, sizeof(*c));
}
static inline int azbk_copy_begin_submit(AzbkCopyLife *c, uintptr_t list, unsigned matches) {
    if(!matches || !c->current || c->list != list) return 0;
    if(matches != 1 || c->state != AZBK_COPY_RECORDED) {
        c->state = AZBK_COPY_QUARANTINED;
        return 0;
    }
    c->state = AZBK_COPY_SUBMITTING;
    return 1;
}
static inline void azbk_copy_finish_submit(AzbkCopyLife *c, int signaled) {
    if(c->state == AZBK_COPY_SUBMITTING)
        c->state = signaled ? AZBK_COPY_SUBMITTED : AZBK_COPY_QUARANTINED;
}
static inline int azbk_copy_reap(AzbkCopyLife *c, uint64_t completed) {
    if(c->state != AZBK_COPY_SUBMITTED) return 0;
    if(completed == UINT64_MAX) {
        c->state = AZBK_COPY_QUARANTINED;
        return 0;
    }
    if(!c->current && c->fence_value && completed >= c->fence_value) {
        memset(c, 0, sizeof(*c));
        return 1;
    }
    return 0;
}
#endif
