# D11: standalone owned GPU frame and output contract prototype

Baseline: 6ce8d694adce80d2ad29871704e44d9cd3ff9fe9. This is a new standalone executable and CI workflow. It does not change the game proxy, HDR replay, native hooks, Streamline sidecar, SDK mode or activation guard.

## Evidence and limits

D10 reported delayed producer/copy completion and managed/native backbuffer counts 3/2. The D9.1 and D10 evidence ZIPs were not accessible during this implementation, so their timing numbers are reported, not re-audited. D8-T raw logs and baseline source independently show the managed/physical chain at the same HWND, separate indices, nested Present calls, managed ResizeBuffers count 3 and native count 2. The baseline creates the managed chain via upgraded factory, gets native chain via slGetNativeInterface, returns the managed interface and forwards the ordinary Present exactly once. The game's virtual buffer copies are observed; Streamline-internal data transfer and exclusive native output ownership are not proven. Frame latency flag forwarding is not measured.

Pinned Streamline 2.14.1 source: https://github.com/NVIDIA-RTX/Streamline/tree/2122257e0fce486f91b385aa63b9a09b0a34b363. ProgrammingGuideDLSS_G.md section 12.1: if the app did not request FRAME_LATENCY_WAITABLE_OBJECT, the SL pacer owns the internal waitable and the app must not consume it or set its maximum latency, even with DLSS-G off. The D3D12 eBlockNoClientQueues mode is not supported (Vulkan only). Native interface access is not permission to bypass managed Present. For future mode-off integration keep the existing managed chain, query only according to the original flag/owner contract, use a single managed Present per output, and match owned frame identity, slGetNewFrameToken, slSetConstants, slSetTagForFrame, Reflex PresentStart/End and slDLSSGGetState on the present thread. A private output fence is not an SDK input-consumption fence. Do not fabricate camera semantics or SDK consumption. UI is explicitly NOT_PROVIDED. No mode-off or FG-on SDK path is implemented in this first standalone stage.

## GPU contract

Three real D3D12 DIRECT queues (producer, logical copy, output); five distinct private monotonic fences (produced, snapshot, copied, overwritten, consumed). Two source banks, three logical color buffers (RGB10 RT|UAV), four bounded owned slots. Each slot holds separate committed final/HUDless RGB10 textures, depth R32_FLOAT, MV R16G16_FLOAT, 256-byte synthetic camera buffer, per-slot staging/readback and command allocators. No aliasing, no source AddRef standing in for a snapshot. All queue handoffs use explicit COMMON barriers. Default small textures 64x32, then 96x48; guide textures half dimensions. These are storage patterns, not real camera/motion/HDR semantics or a full-resolution performance model.

For each accepted frame, the logical copy queue first submits Wait(produced,id), the logical color copy and optional owned snapshot, signals copied (and snapshot in copy mode), then the synthetic logical_present function returns. Only afterward does the CPU submit producer writes, optional producer snapshot and produced Signal. Producer then submits Wait(copied,id) AFTER its own Signal and overwrites every source payload with a distinct pattern. This latter dependency is synthetic only and must not be added to FH2 without a verified ownership contract. Output is scheduled FIFO only after all four exact fence points are complete, including overwrite. It reads every owned payload after overwrite, validates byte-for-byte and FNV-1a hashes, verifies original logical color and overwritten source readbacks. It releases the owned lease and reuses command allocators only after the output consumption fence completes. Slot and logical-buffer backpressure are nonblocking CPU polls. No CPU wait for a producer to submit, no manual signal of a game fence, no queue cycle introduced in the designed graph.

Both modes use the same payload identities and frame numbering. Mode copy snapshots on the logical copy queue after the producer wait; mode producer snapshots in the producer command list before the producer Signal. The verifier checks hashes match across modes. Each 1024-frame mode also accepts and explicitly discards one pending frame before resize and one before shutdown; no output is submitted for either. The discarded frame retires only after all its GPU input fences complete. Resource dimensions actually change at the resize boundary even headless. The policy test checks device-removed values, stale generations, non-ready and duplicate consumption, premature reuse, negative/positive HRESULT and TEST classification; these are host cases, not injected real driver errors.

## Executing

The separate D11 CI builds and runs WARP headless for 1024 consumed frames per mode, without NVIDIA runtime or HWND. It validates raw event order, per-frame fence readiness, slot reuse, discard, queue/fence identities and hashes. Artifact: azimuth-d11-owned-prototype-windows-x64. No DLL installation.

On Windows x64 with an interactive desktop:
```powershell
.\d11_owned_gpu.exe --warp --frames 1024 --mode both
.\d11_owned_gpu.exe --hardware --frames 1024 --mode both
.\d11_owned_gpu.exe --hardware --present --frames 1024 --mode both
```
--hardware selects a nonsoftware NVIDIA adapter with RTX 4080 in the description, not a WARP fallback. --present creates ONE standalone test HWND with a real 2-buffer flip-discard RGB10 swapchain; no FH2 process. The logical 3-buffer ring remains a model, not a COM proxy. Uses its own app-owned frame-latency waitable, actual GetCurrentBackBufferIndex/GetBuffer, copies owned color to actual backbuffer, reads it back before Present, alternates real Present/Present1 and requires S_OK and actual index rotation. No fake success or synthetic index advance. ResizeBuffers in copy mode and ResizeBuffers1 in producer mode follow drain/release. DXGI_PRESENT_TEST must leave index unchanged. PQ transition is attempted only if DXGI advertises PRESENT support, and reported separately. Actual DXGI S_OK/readback is not scanout proof. An occluded/failed Present fails the run; no retry that double-presents. The harness detects no-progress timeout in its scheduler, but cannot interrupt a native API blocked inside the driver; use an external bounded watchdog.

Keep exact executable hash, adapter, argv, cwd, user/elevation, start/end, exit and stdout/stderr. Run verifier per log:
```powershell
python .\verify_d11_owned_log.py .\hardware-present.log --min-frames 1000 --expect-adapter RTX4080 --expect-mode both --require-present
```
For headless, omit --require-present. For WARP use --expect-adapter WARP. Save the JSON. Require the run exit 0, both D11_RESULT lines and the verifier, not just summary text. WARP and hardware remain separate verdicts.

Optional PresentMon: record exact binary version/hash/help and command/working directory/elevation, use a fresh uniquely named ETW session, no PID filter first, compare supported --output_stdout versus CSV output_file options, capture stdout/stderr and exit; record the standalone PID and identify its swapchain rows offline. Preserve existing PresentMon/HYDRA processes. PresentMon failure does not invalidate the resource test, but scanout/FPS/performance remain unavailable. The test itself has no PresentMon dependency.

## Further gates

- WARP GPU validity, RTX 4080 GPU validity, logical model, actual DXGI deferred output and actual HDR color-space support are separate results.
- Only after real D3D12 output passes, design a separate Streamline mode-off harness using pinned SDK/runtime, explicit token/marker/tag/consumption tracking. No native Present bypass. A mode-off pass does not prove FG consumption or generated display.
- Only after the synthetic GPU path passes and actual game command-list/source-version ownership is proven, consider FH2 snapshot-only in a later commit, preserve existing HDR/SR/HUD Delta/ReShade, keep original physical output and UAV guard. No extra game queue wait unless separately proven and authorized. No FG-on.
