#!/usr/bin/env python3
"""Read AZFREEZ1 shared memory without suspending the game.
Two stable row snapshots and publication state are required. The snapshot
is best-effort, not transactional across rows; pointers are never dereferenced.
"""
import argparse
import json
import mmap
import struct
import time
from pathlib import Path

HEADER = struct.Struct("<8s6I4Q")
ENTRY = struct.Struct("<4I10Q")
KINDS = """unknown EXEC_HOOK EXECUTE EXEC_BATCH QUEUE_SIGNAL QUEUE_WAIT
FENCE_EVENT CPU_FENCE_WAIT CPU_RECOVERY RESET_HOOK RESET CLOSE PRESENT_HOOK
PRESENT PRESENT1_HOOK PRESENT1 SDK_BEFORE SDK_AFTER RESIZE_HOOK RESIZE
RESIZE1_HOOK RESIZE1 COLOR_HOOK COLOR SDK_CHANGE FULLSCREEN RESIZE_TARGET
PREVIEW_LOCK REAP RETIRE_BATCH RETIRE_GROUP DEPENDENCY_FATAL RESOLVE
SWAPCHAIN_CREATE SDK_REGISTER_QUEUE SDK_FINAL_OBSERVE NATIVE_EXEC_HOOK
NATIVE_SUBMIT_LOCK NATIVE_QUEUE_LOCK NATIVE_METADATA_LOCK NATIVE_EXECUTE
NATIVE_SIGNAL NATIVE_WAIT NATIVE_RESET NATIVE_CLOSE NATIVE_RETIRE
NATIVE_SIGNAL_POINT SDK_CORE SDK_FINAL DXGI_GET_WAITABLE DXGI_SET_LATENCY DXGI_GET_LATENCY""".split()


def snapshot(buf, recent=80, now_qpc=None):
    if len(buf) < HEADER.size:
        raise ValueError("truncated freeze trace header")
    magic, version, size, active, history, pid, _, frequency, serial, ended, lost = HEADER.unpack_from(buf)
    if (magic, version, size, active, history) != (b"AZFREEZ1", 1, ENTRY.size, 256, 8192):
        raise ValueError("unknown freeze trace layout")
    if frequency <= 0 or len(buf) != HEADER.size + size * (active + history):
        raise ValueError("incomplete freeze trace mapping")
    live, done = {}, {}
    unstable = 0
    for i in range(active + history):
        at = HEADER.size + i * size
        a = bytes(buf[at:at + size])
        b = bytes(buf[at:at + size])
        if a != b:
            unstable += 1
            continue
        state, kind, tid, hr, ident, begin, end, obj, cl, fence, val, rec, resolve, ctx = ENTRY.unpack(a)
        if state == 1:
            unstable += 1
        if state != 2 or not ident or not begin or not tid or (i >= active and (not end or end < begin)):
            continue
        if i < active and end:
            continue
        row = dict(id=ident, kind=KINDS[kind] if kind < len(KINDS) else f"kind_{kind}",
                   tid=tid, hr=f"0x{hr:08x}", begin_qpc=begin, end_qpc=end,
                   object=f"0x{obj:x}", list=f"0x{cl:x}", fence=f"0x{fence:x}",
                   value=val, recording=rec, resolve=resolve, context=ctx)
        if end:
            row["duration_ms"] = (end - begin) * 1000 / frequency
            done[ident] = row
        else:
            if now_qpc is not None and now_qpc >= begin:
                row["age_ms"] = (now_qpc - begin) * 1000 / frequency
            live[ident] = row
    for ident in done:
        live.pop(ident, None)
    return dict(pid=pid, qpc_frequency=frequency, begun=serial, completed_reservations=ended,
                dropped=lost, unstable_rows=unstable,
                outstanding=sorted(live.values(), key=lambda x: x["begin_qpc"]),
                recent=sorted(done.values(), key=lambda x: x["end_qpc"], reverse=True)[:recent],
                caveat="Best-effort stable rows; outstanding does not by itself prove a deadlock.")


def read(path, recent=80):
    with Path(path).open("rb") as f:
        with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
            return snapshot(m, recent)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--recent", type=int, default=80)
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--interval", type=float, default=1.0)
    args = parser.parse_args()
    if not 0 <= args.recent <= 8192 or not 1 <= args.repeat <= 30 or not 0.1 <= args.interval <= 30:
        parser.error("invalid snapshot bounds")
    for i in range(args.repeat):
        if i:
            time.sleep(args.interval)
        print(json.dumps(read(args.trace, args.recent), indent=2))


if __name__ == "__main__":
    main()
