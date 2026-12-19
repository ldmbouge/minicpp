# Metal launch latency on Apple M4: findings

Machine: MacBook Pro M4 (Mac16,1), GPU `gpu,t8132` = AGX G16G, 10 cores, macOS 27.2.1.
Clone: `minicpp-metal`, branch `metal-perf` (local, uncommitted), from `metal` at 756ca81.

## The question

`cumulativeER(..., CDevice::GPU)` on Metal is slower than the CPU on RCPSP, while the CUDA
version offloads with ~5 us latency. Why, and can the latency of one launch be reduced
(without batching or overlapping propagations)?

## Answer in one paragraph

Every Metal job goes through the macOS kernel driver and the GPU firmware (an ARM64 "ASC"
coprocessor running RTKit), both to start and to report completion. On the M4 that costs
~60-80 us per round trip at best, ~40 us of firmware work per command buffer for the whole
GPU (~25k command buffers/s, whatever the number of queues), and ~300-450 us more when the
GPU has been idle > ~2 ms (firmware power-off). The GPU clock is chosen by the firmware from
utilization over 8 ms windows: sparse small jobs run at P1 = 338 MHz (4.7x below the 1578 MHz
maximum). CUDA submits from user space (ring buffer + doorbell) and polls a fence in host
memory, with no kernel or firmware in the path. One thing does help without entitlements: a
command buffer submitted ahead of time behind an event, on a queue with the low-latency wait
(kernel queue flag bit 2), is handed to the firmware before the CPU signals it, so a launch then
takes ~38-41 us (start ~26 us). Metal 4 queues set that flag by default (public API); classic
queues need the private `enableLowLatencyWaitSharedEvent` (see "Hunt" below).

## Measurements (medians)

RCPSP (`rcpsp_cli`, solve time):

| instance | ER (CPU) | ER-GPU default threshold | ER-GPU threshold 0 |
|---|---|---|---|
| J60_10_1 | 0.069 s | 0.079 s | 0.26 s |
| J120_10_1 | 0.42 s | 0.35 s | 0.63 s |

J120, everything on GPU, per launch: 3896 launches, ~6 per fixpoint, 80% of them while
another cumulative was already queued. CPU does the median propagation in ~14 us.

One launch, tiny kernel (`split.mm`, GPU timestamps mapped to CLOCK_UPTIME_RAW):

| stage | idle GPU | GPU kept busy |
|---|---|---|
| CPU releases job -> dispatch starts | 58 us | 47 us |
| dispatch runs | 5 us | 1 us |
| dispatch ends -> CPU sees done event | 15 us | 12 us |

On-demand commit (`ktmark.mm`): commit -> GPU start ~109 us, end -> seen ~24 us.

Launch latency vs GPU idle time (`kick.mm`, `keepalive.mm`):

| idle before launch | no keep-alive | keep-alive every 1 ms | every 100 us |
|---|---|---|---|
| 20 us | 93 | 101 | 92 |
| 1 ms | 131 | 136 | 96 |
| 3 ms | 425 | 133 | 99 |
| 10 ms | 565 | 135 | 105 |

ER kernel (240 pairs) on the GPU: 227 us at P1 (cold), 50 us with the GPU kept busy (P15).

## What was tried

| idea | result |
|---|---|
| Metal 4 command queue | committed on demand: 86 us, same as Metal 3; re-committing a pre-encoded buffer asserts. Pre-submitted behind `waitForEvent:`: 38-39 us (see Hunt) |
| pre-submitted buffers gated by an event | 107-110 us vs 111 us on a default queue; 39 us with the low-latency wait (see Hunt) |
| persistent kernel polling a mailbox | CPU writes reach a running kernel after seconds (70 ms with volatile + coherent(device) + fence); no system-scope atomics in MSL |
| polling across dispatch / encoder boundaries | dispatch: never; encoder: 2.6-38 ms |
| chain of polling command buffers | ~42 us round trip, GPU and a CPU thread busy all the time |
| several queues of polling buffers | worse (54-72 us): firmware serializes command buffers |
| early "kick" (tiny job 0-50 us before) | at most ~20 us gained |
| keep-alive (tiny blit every 1 ms) | removes the 2 ms power-off penalty; no gain on J60/J120 (launches 0.16-0.44 ms apart) |
| busy load (looping fill, `MINICPP_METAL_BUSY_MB`) | 4 MB: J120 0.35 -> 0.30 s (P6-P10); 16 MB no gain; 64 MB 0.6 s |
| `newPerformanceStateAssertion:` (private) | refused: needs an Apple entitlement |
| `enableConsistentPerfState:` (private) | refused |
| `setGPUPriority:` (private) | 3 aborts, 4 accepted, no effect |
| `commitCommandBuffer:wake:` (private) | command buffer never scheduled |
| Game Mode (full-screen app, LSSupportsGameMode) | engaged (gamepolicyd: "Game mode enabled", DPS via CLPC = CPU only); GPU stays at P1, same latency |
| threshold sweep 30k-200k | 0.31-0.37 s, no trend |

## What the hardware exposes (no root needed)

- Device tree `sgx`: 16 perf states, 338-1578 MHz (`perf-states`), `gpu-power-sample-period` = 8 ms,
  no `gpu-idle-off-delay-ms` (firmware default; Asahi's driver uses 2 ms).
- `gfx-asc` (`iop,ascwrap-v6`), firmware "GFX" preloaded by iBoot, RTBuddy.
- `ioreg -c IOAccelerator`: AGXAcceleratorG16G 362.5.1, live `PerformanceStatistics`, `SchedulerState`.
- IOReport group "GPU Stats", subgroup "GPU Performance States", channel GPUPH: per-P-state
  residency without root (`gpustates.mm`, link with `-lIOReport`).

## Asahi Linux

drm/asahi submission: ring entry + `RunWorkQueueMsg` on a pipe channel + doorbell `0x83<<48 | pipe`
on endpoint 0x21; `kick_firmware` = doorbell 0x10 ("wake it up if asleep"), sent once per job.
Compute microsequence: StartCompute, [Timestamp], WaitForIdle, [Timestamp], FinalizeCompute,
RetireStamp. Completion: stamp in shared memory, event message + doorbell 0x42 on endpoint 0x20,
kernel scans and signals the fence. `idle_off_delay_ms` forced to 2 on every submit;
`KeepGpuPowered` debug flag makes it 5000. M1/M2 only; M3 GPU in progress; M4 GPU "TBA".

## Kernel trace of one launch (root, `ktrace artrace --type=full`)

`trace/launch.artrace` (250 MB, 300 launches of `bench/ktmark 300 20`), `trace/launch.csv`.
Export: `ktrace trace -R trace/launch.artrace -S --csv > all.csv`; analysis: `trace/phases.py`, `trace/chain.py`
(run in `trace/`; they cache the CSV as `rows.pkl`). The trace has GPU firmware events: class 0x85,
`cpuid` 29, firmware threads tid1 (host interface) and tid0 (GPU scheduling). The firmware's own
GPU timestamps (event 0x859000b0) match Metal's counter timestamps to the ns, so all clocks agree.

Median times after `commit` (us; tracing slows the firmware, untraced commit to start is ~105):

| t | where | what |
|---|---|---|
| 0 | app | `commit` (returns at 2.7: it only queues the buffer) |
| 0.6 | app | kevent wakes a Metal worker thread |
| 11 | worker | worker runs, IOKit submit call (`MSC_iokit_user_client`) |
| 22 | kernel | AGX driver rings the firmware doorbell (0x85930d38) |
| 36 / 42 | kernel / worker | driver done / worker done |
| 22-90 | firmware tid1 | still busy: previous launch's cleanup (0x85910428/042c/0434/0038/00a0), 0x85910404/0400/051c, four 0x85910448 records |
| 90 / 100 | firmware tid1 | picks up the compute job (0x85910444) / accepts it (0x85910424) |
| 112-124 | firmware tid1 | same for the second job: the `encodeSignalEvent` |
| 133-146 | firmware tid0 | 0x85910408, 0x85900150, 0x8590001c (starts the job) |
| 150 / 156 | GPU | kernel starts / ends (6 us) |
| 166 / 169 | firmware tid0 | reads the GPU timestamps (0x859000b0) / completes the job (0x85900020) |
| 182 / 185 | firmware tid0 | signals the event (0x8591050c, 0x8591049c) |
| 185.5 | app | spinning CPU sees the event (no interrupt, no thread wake) |

So the host side (Metal worker plus driver) costs ~22 us to the doorbell. About 75% of the launch is
the firmware working through its queue one step at a time: 2-10 us per traced step, the job waiting
behind earlier messages, two jobs per launch (compute plus signal event), and ~30 us after the GPU
ends before the event is written.

Without root (`bench/waitmode.mm`, `waitmode N gap_us mode counters csv`):
- Gap between launches 20 us to 1 ms: commit to start stays ~100-110 us (so it is not the previous
  launch's cleanup alone); 1.5 ms: 244 us (power-down).
- Waiting on `cb.status` instead of an event: GPU end to seen 65 us (interrupt plus kernel thread).
- Spinning on a flag the kernel writes in shared memory: 40-46 us (visible only after the firmware
  flushes caches). The shared event, at ~20 us, is the fastest notification.
- Without the signal event or the counter samples, commit to start does not drop.

### Pre-submitted, event-gated launches (`bench/ktpresub.mm`, traces `trace/presub20.*`, `trace/presub300.*`)

Three command buffers wait on a `go` event; the CPU signals `go` and spins on `done`.
Analysis: `trace/chain2.py <dir>` (phases per launch), `trace/tl.py <dir> <launch>` (one timeline);
`<dir>` holds `rows.pkl` and `launch.csv` as for `chain.py`.

- The buffer does not wait in the firmware. Setting `go.signaledValue` is a kernel call (2-6 us);
  the GPU driver keeps every buffer that waits on an event and submits it only once the event is
  signaled (doorbell at ~16 us after `go`). From there the firmware path is the same as a normal
  submit: pick up the compute job, then the signal-event job, start, ~6 us run, write the event.
  So pre-submitting saves only the Metal worker thread hop (doorbell at 16 us instead of 22).
- The firmware clock offset differs per trace: in `presub300` firmware events read ~17 us early
  (the firmware reports reading the GPU end timestamp before the GPU ends). Intervals between
  firmware events are reliable; firmware-to-CPU comparisons are good to a few us after correction.
- Doorbell to the firmware's 0x85910400 (first handling of new work): ~48 us in all three traces.
  With a 300 us gap the firmware logs nothing at all for ~32-49 us after the doorbell (asleep,
  then waking); with a 20 us gap it is awake but still finishing the previous launch.
- Untraced gap sweep, `go` to GPU start (median us): gap 10: 51, 20: 62-76, 40-600: 91-104.
  The firmware goes idle within ~40 us of finishing and waking it costs ~45 us; launches closer
  than that skip the wake-up but wait behind the previous launch's cleanup.

### Keep-alive (`bench/kaprobe.mm`, `kaprobe N gap_us kind period_us`)

A second thread on its own queue keeps one tiny command buffer in flight, at most one per period.
Medians of commit to seen (us), normal submit with a signal event:

| keep-alive | gap 300 us | gap 20 us |
|---|---|---|
| none | 122-135 (p90 150-500) | 108-121 |
| empty command buffer, as fast as possible (~100k/s) | 109 | 75-84 |
| 16-byte blit or 1-thread compute (~7k/s, ~140 us each) | 98-116 | 89-94 (p90 ~100) |
| CPU spin only, no Metal | 127-134 | 91 |

Empty command buffers complete at 100k/s, so they never reach the firmware, yet they help most: the
gain (~20 us) comes from keeping Metal's submit path (worker thread, driver) warm, not the firmware.
Real GPU keep-alives cannot run faster than ~7k/s; they steady the tail but queue work ahead of ours.

## Undocumented settings (survey of the M4 driver, macOS 27.2)

Sources: the kernel cache (`/System/Volumes/Preboot/*/boot/*/System/Library/Caches/com.apple.kernelcaches/kernelcache`,
IMG4 with an LZFSE payload: cut at `bvx2`, `compression_tool -decode -a lzfse`, then `strings`)
and the dyld shared cache (the user-space driver `AGXMetalG16G_B0` lives there).

- Same design as M1: the AGX kernel driver reads its tunables from the device tree, as Asahi does.
  Names include `gpu-idle-off-delay-ms` (Asahi's `idle_off_delay_ms`), `gpu-fw-early-wake-timeout-ms`,
  `gpu-keepalive-perf-mode-threshold`, `gpu-keepalive-off-mode-threshold`, `gpu-power-sample-period`,
  `gpu-perf-boost-*`. New since M1: `gpu-idleoff-*` (fn/fi hit and miss, min and high confidence,
  standby timer, initial probability), apparently a learned predictor for when to power down.
  The M4 device tree sets none of them (defaults are compiled in). The device tree is fixed by
  the boot loader, so none of these can be changed, even with root.
- IOGPUFamily boot arguments (`nvram boot-args`, need Permissive Security from recoveryOS):
  `spin_wait_for_gpu`, `iogpu_no_throttled_multi_kick`, `iogpu_no_prepare_avoid_throttling`,
  `iogpu_debug`, `wq_timeout_sec`, `panic_on_gpu_hang`, ... Not tried.
- sysctls: `iogpu.debug_flags`, `iogpu.wired_limit_mb`, `agx.quick_process_exit`, `debug.iogpu.*`. No latency knob.
- User-space env var `AGX_FORCE_GPU_PRIORITY` (0-5 tried): no effect on a customer build.
- Performance-state lock (`newPerformanceStateAssertion:error:`, private, no SDK header even in
  the 27.3 SDK): the kernel accepts `com.apple.private.agx.performance-spi` or the developer
  entitlement `com.apple.developer.metal.performance-state-assertion`. An ad-hoc signed binary with
  the developer entitlement is killed at launch (exit 137): it needs an Apple provisioning profile.
- Root alone unlocks none of these; each needs Apple (profile) or lowered boot security.

## Private and new Metal options (hunt, macOS 27.2, `hunt/`)

Tools in `hunt/`: `hook.c` (getenv interposer: `DYLD_INSERT_LIBRARIES=hunt/hook.dylib`), `xref.mm`
(finds code referencing a string in a loaded image), `dis.mm` + `show.py` (dumps a method, annotates
calls, strings and selectors, disassembles with `objdump`), `hunt.mm` (dumps every class, method,
property and ivar of Metal, IOGPU, MetalTools, AGX: `all_classes_macos27.2.txt`), `hits.txt`
(latency-related names), `feat.mm` (device feature flags).

### `AGX_FORCE_GPU_PRIORITY`
Read only in `-[AGXG16GFamilyCommandQueue(_mtlnext) resolveAndUpdateQueuePriority:]`, called by
`setGPUPriority:`. A one-time `isInternalInstall` check skips it on customer installs, so it can
never take effect here (the getenv hook confirms it is never read). Priority 0 means high.

### Private `MTLCommandQueueDescriptor` options (`bench/lowlat.mm`, `lowlat N gap_us mode opts`)
`commitSynchronously`, `enableLowLatencySignalSharedEvent`, `enableLowLatencyWaitSharedEvent`,
`disableAsyncCompletionDispatch`, `disableCrossQueueHazardTracking`, `disableIOFencing`,
`commitsWithQoS`/`qosLevel`, `commitQueue`, `completionQueue`, `maxCommandBufferCount`. Set them
with `objc_msgSend` on `[MTLCommandQueueDescriptor new]`, then `newCommandQueueWithDescriptor:`.

Medians, us (gap 300 unless noted):

| options | submit on demand: start / total | pre-submitted, gated by `go`: start / end->seen / total |
|---|---|---|
| none | 94-99 / 117-123 | 96-101 / 14-17 / 117-120 |
| `commitSynchronously` | 90-91 / 114 | hangs |
| `enableLowLatencySignalSharedEvent` | 95-99 / 116-122 | 92 / 17 / 116 |
| **`enableLowLatencyWaitSharedEvent`** | 95-99 / 117-122 | **26-27 / 11-12 / 39-41** (p90 49-52) |
| all but no-async | 87 / 110 | 26 / 11 / 39 |

Pre-submitted with the low-latency wait, by gap: 10 us: 68, 20 us: 62, 100 us-1 ms: 39-41,
3 ms: 48, 10 ms: 57 (vs 288 without it at 3 ms: the GPU no longer pays the power-up).
Short gaps are slower because the next buffer is still being committed when `go` arrives.
So with this option the waiting buffer is given to the firmware ahead of time (not held by the
driver, as the trace showed without it), and the CPU's signal releases it in ~26 us.

`disableAsyncCompletionDispatch`: completion notifications are no longer delivered by Metal; the
app must deliver them (`-[_MTLCommandQueue dispatchAvailableCompletionNotifications]`, not tried).
Without that, buffers are never recycled: after `maxCommandBufferCount` (64) the next
`commandBuffer` blocks forever on a semaphore (stack sampled).

### With Xcode: pinning the GPU clock through Instruments (`hunt/gpu_state_templates.py`)
Xcode's `DTServiceHub` (Instruments' recording service) holds `com.apple.private.agx.performance-spi`.
The Metal System Trace template has keys `gpuperformancestate`/`gpuperformancestateinternal`
(0 none, 1 minimum, 2 medium, 3 maximum); a copy with them set is applied while `xctrace` records:
`xcrun xctrace record --template mst_ps3.tracetemplate --no-prompt --target-stdout - --launch -- <cmd>`.

| induced state | tiny kernel run | commit to GPU start |
|---|---|---|
| none | 6.1 us | 107-118 us |
| 1 minimum | 6.1 | 118 |
| 2 medium | 2.1 | 118 |
| 3 maximum | 1.5 | 107 |

Pre-submitted with the low-latency wait: 44.6 us total under none, 44.9 under maximum (recording
adds ~5 us). J120_10_1 ER-GPU under recording: default threshold 0.44 s -> 0.31 s at maximum;
threshold 0: 1.02 s either way. So the clock speeds up kernels but not the submit path.

### More private calls tried (`bench/lowlat.mm`)
- `commitAndWaitUntilSubmitted`: 114 us vs 120-137 (commit on the caller's thread, like `commitSynchronously`).
- `disableAsyncCompletionDispatch` + `dispatchAvailableCompletionNotifications` after each launch: works, no gain.
- Deadlines: `newProfileWithExecutionSize:` returns nil; `commitWithDeadline:` (mach ticks or ns,
  with or without a profile) changes nothing.
- `IOGPUMetalDeviceAssertion` / `IOGPUDeviceCreateDeviceAssertion` (IOConnect selector 58, type,
  options): every type returns 0xe00002e2 (not permitted) - entitlement-gated (`hunt/devassert.mm`).
- `newLateEvalEvent` (an `AGXG16GFamilyLateEvalEvent`) as the `go` gate, opt `late`: 42.5 us total
  (start 27.7), with or without the low-latency wait: the same release path by another route.
- `encodeSignalEventScheduled:value:` for `done`, opt `sched`: signaled when the buffer is scheduled,
  before it runs (the "seen" time precedes the GPU end), so it cannot report completion.

### Kernel queue-creation flags
Both `-[IOGPUMetalCommandQueue initWithDevice:descriptor:args:argsSize:]` and the Metal 4
`-[IOGPUMetal4CommandQueue initIOGPUMTL4CommandQueue:descriptor:args:argsSize:]` pass a 1040-byte
`IOGPUDeviceNewCommandQueueArgs` to the kernel; the 32-bit word at +0x408 holds:

| bit | set by | effect measured |
|---|---|---|
| 0 | default on; cleared by `disableCrossQueueHazardTracking` | none |
| 1 | `disableIOFencing` | none |
| 2 | `enableLowLatencyWaitSharedEvent` | pre-submitted launch 120 -> 39 us |
| 3 | `lockParameterBufferSizeToMax` | not measured |

A classic queue's default word is 0x1; a Metal 4 queue's is 0x6 (bits 1 and 2). Swizzling the init
to OR bits in (`LOWLAT_QFLAGS=<hex>` in `lowlat.mm`, `M4_QFLAGS`/`M4_QCLEAR` in `m4gate.mm`): bit 2
alone equals `lwait`; bits 4-31 are accepted and change nothing.

The CPU's `go.signaledValue = v` takes ~2 us or ~5 us, varying between runs whatever the flags.

### The signal and completion path of the low-latency wait
- `go.signaledValue = v` (`-[IOSurfaceSharedEvent setSignaledValue:]`) is a kernel call: IOSurface
  external method 7 with the event's ID (at `self+8`). `signaledValue` only reads a mapped page
  (`*(self+0x10)`), mapped read-only (protection and maximum protection read): the CPU cannot
  signal by a plain store.
- The kernel's low-latency path uses a GPU shared-event table with a size limit ("request fallback
  - wait event sharedID exceeds table limit"). With 16000 shared events alive before `go`, the
  launch is still 39 us, so the limit is not reached in practice (the IOSurface ID is not the
  table index).
- `encodeSignalEvent:value:agentMask:` (opt `amask<hex>`, a different 32-byte kernel command) for
  `done`, masks 0-0xff: end->seen stays 11-12 us; masks 0 and 0xff are slower to start (35-40 us).
- Signaling thread at `QOS_CLASS_USER_INTERACTIVE` (opt `ui`): no change.
- `bench/ktpresub.mm` takes a 4th argument `lwait`, for a root `ktrace` of this path.

### Kernel trace of the low-latency wait (`trace/presubLL.*`, `bench/ktpresub 300 300 csv lwait`, root)
Analysis: `trace/llphases.py <dir>` (first time of each event per launch), `trace/tl.py <dir> <launch>`.
Tracing slows this path: GPU start 49 us median (p10 27, p90 70) instead of 26 untraced.

Fastest launch (GPU start 23 us), us after the CPU starts signaling `go`:

| us | where | event |
|---|---|---|
| 0.1-0.4 | CPU | IOSurface call (method 7), shared event signaled in the kernel |
| 1.5 | firmware t1 (host) | 0x859104f0 with the event's index: `go` seen |
| 2.4 | CPU | signal call returns |
| 9.0 | firmware t0 (scheduler) | 0x85910408 |
| 14.6 | firmware t0 | 0x85900150: work handed to the GPU |
| 21.3 | firmware t0 | 0x8590001c |
| ~23 | GPU | start; the kernel runs ~1-2 us |
| 31.8 | firmware t0 | 0x859000b0: GPU end (with its own timestamps) |
| 40.5 | firmware t0 | 0x8591050c: `done` written |
| 41.9 | CPU | `done` seen |

So even when nothing is in the way, the firmware takes ~21 us from seeing `go` to the GPU start,
and ~9 us from the GPU end to writing `done`.

The slower launches: with the low-latency wait, firmware thread t1 runs a loop all the time while a
gated buffer is pending, from the first pre-submission on, also during the 300 ms sleep: 0x859104f0 x2,
0x85910404, 0x85910400, 0x8591051c, then 0x85910448 x4 (~9 us), one round every ~23 us when idle,
~36 us during launches. Without the low-latency wait this loop runs only while launches happen
(`trace/presub300`: 927 rounds, 915 during launches). So the low-latency wait means the firmware
polls the event table itself instead of waiting for the kernel to tell it. A `go` that arrives
during a round waits for the round's end, and extra 0x85910424 rounds (other events) add more:

| between the signal and the GPU start | launches | GPU start (traced) median, p10-p90 |
|---|---|---|
| no 0x448 batch, one 0x424 | 58 | 27 (24-31) |
| 0x448 batch, one 0x424 | 81 | 45 (34-51) |
| no 0x448 batch, 3+ 0x424 | 30 | 47 (45-101) |
| both | 111 | 67 (58-73) |

Pre-submission depth (untraced, opt `depth<N>`): 2, 3 or 6 buffers give 38-42 us; 1 gives 47-52 us
(the next buffer is still being submitted). The polling round costs the same whatever the number
of waiting buffers. The firmware's poll period and the ~21 + ~9 us of firmware work are not
reachable from the host: ~35 us is the floor of any launch that goes through the GPU firmware.

### Metal 4: pre-submission behind a queue-level wait (`bench/m4gate.mm`, `m4gate N gap_us mode opts`)
Mode 1: `[q waitForEvent:go value:v]; [q commit:&cb count:1]; [q signalEvent:done value:v]`,
3 deep, then the CPU sets `go`. A committed `MTL4CommandBuffer` cannot be committed again
(`commitFillArgs` asserts `allocator && storage`), so each slot is re-encoded (allocator reset)
before its next commit, outside the timed part. Timestamps: `MTL4CounterHeap`, 24 MHz ticks.

| gap 300 us | start | end->seen | total (p90) |
|---|---|---|---|
| mode 0 (commit on demand) | 99 | 19 | 124 (217) |
| mode 1, default flags 0x6 | 26 | 12 | 38-39 (49-50) |
| mode 1, bit 2 cleared | 97-106 | 14-19 | 121-122 |
| mode 1, bit 1 cleared | 26 | 12 | 39-40 |

Mode 1 by gap: 10 us: 69, 20 us: 60, 100 us: 38, 1 ms: 42, 3 ms: 48, 10 ms: 59 - the same as the
classic queue with `lwait`. So the ~39 us path is reachable with public API only, on Metal 4.

### The low-latency wait also pins the GPU clock (`bench/gpustates`, IOReport GPU performance states)
While a buffer waits with the low-latency wait, the GPU stays at P15 (maximum), whatever the gap
between launches; without it, sparse launches leave it at P1 and power it off:

| run | GPU states (share of the run) |
|---|---|
| `lowlat 2000 300 1 none` | OFF 31%, P1 41%, P15 17%, the rest spread |
| `lowlat 2000 300 1 lwait` | OFF 10%, P15 89% |
| `lowlat 2000 3000 1 none` | OFF 46%, P1 53% |
| `lowlat 2000 3000 1 lwait` | OFF 2%, P15 98% |
| J120 ER-GPU default threshold | OFF 19%, P1 41%, P2 15%, P3 22% (0.37 s) |
| same, `MINICPP_METAL_PRESUBMIT=1` | OFF 21% (start and end of the process), P15 71% (0.20 s) |
| J120 ER-GPU threshold 0 | P15 77%, P1-P14 16% (0.67 s) |
| same, presubmit | OFF 12%, P15 88% (0.40 s) |

So pre-submission gets what Instruments' induced performance state 3 gave (kernels at full clock),
without Xcode, and also keeps the GPU powered (no ~300 us wake-up after 2 ms idle). The cost: the GPU
and its firmware stay at full power while a launch is pending, i.e. for the whole solve.

### Many launches in one command buffer (`bench/manywait.mm`, `manywait N K gap_us opts`)
A classic command buffer can hold K segments "`encodeWaitForEvent:go value:i`, dispatch,
`encodeSignalEvent:done value:i`", committed once (two buffers ahead, a new one every K launches).
The low-latency wait also applies to these waits inside a buffer:

| K launches per buffer (gap 300) | with `lwait`: start / end->seen / total | without: total |
|---|---|---|
| 1 | 23.0 / 11.7 / 35.9 | 111 |
| 10 | 26.8 / 10.9 / 39.2 | 128 |
| 100 | 28.3 / 10.9 / 40.2 | 121 |

No gain per launch: the firmware schedules each segment as it would a command buffer. It only
batches the CPU's encoding and commit (still one segment per launch), and it needs the classic
queue's private option (Metal 4 has only queue-level event waits). There is no "repeat this
dispatch" construct: an indirect command buffer saves the dispatch encoding, not the per-launch
command buffer or the firmware's scheduling.

### Waiting for completion (`bench/lowlat.mm` opts `wblock`, `wlisten`, `wwfe`; pre-submitted, `lwait`, gap 300)

| wait for `done` | end->seen | total |
|---|---|---|
| spin on `done.signaledValue` (a load from the event's mapped page, no syscall) | 11.7 | 39-40 |
| `ldaxr` on that page + `wfe` (core naps; ~37 wake-ups per wait, i.e. ~1 us event stream) | 11.7 | 39-40 |
| `[done waitUntilSignaledValue:timeoutMS:]` (blocks in the kernel) | 40.5-41 | 68-69 |
| `MTLSharedEventListener` block setting a flag | 46.5-47 | 74-75 |

The ~12 us is the firmware writing `done` after the GPU end (kernel trace: ~9 us); the CPU sees the
write at once. The spin is already the fastest; `wfe` gives the same latency with less CPU power.
Public-API variant (`wpwfe`: check `signaledValue`, `wfe` until the ~1 us event stream): +0.3-0.8 us.
`CumulativeMetal` waits this public way in both paths (`Device::waitDone`: `wfe` between checks of
`done.signaledValue`), not with the `ldaxr` variant, which needs the private ivar
`IOSurfaceSharedEvent._signaledValue`: 0.5 us is not worth it. J120: threshold 0: 0.64 s, presubmit
0.40-0.41 s; default threshold: 0.26-0.35 s, presubmit 0.195-0.20 s; same search.

### Shader side: memory scopes, fences, caches (Metal toolchain 27.1, `bench/sysscope.mm`, `bench/evict.mm`)
- The compiler defines `__METAL_MEMORY_SCOPE_THREAD__` 0, `THREADGROUP` 1, `DEVICE` 2, `SYSTEM` 3,
  `SIMDGROUP` 4, and `__METAL_MEMORY_FLAGS_ALL__` 31. MSL's `thread_scope` has no system value, but the
  builtins `__metal_atomic_fence(flags, order, scope)` and `__metal_atomic_{load,store}_explicit(p, ..,
  order, scope, flags)` accept 3; the AIR is `air.atomic.fence(i32 flags, i32 order, i32 3)`.
- AGX code (from a serialized `MTLBinaryArchive`, applegpu slice, `__compute` section; the toolchain's
  `air-objdump` knows agx1-3 but has no instruction printer): a device fence is `0704 5484 0a00`, a
  system fence the same with one more bit, `0704 5484 0e00`; flags ALL adds `0704 5450 0600`,
  `0704 54d0 0600`, `0704 5442 0700`.
- None of it makes a running kernel and the CPU see each other (`sysscope V`, V 0-4: device or system
  fence, device or system atomics, all flags): the heartbeat is not seen, or once after 150-260 ms.
- What does work, `evict K S [seq] [store]`: one SIMD group streaming stores through 4 MB of a private
  buffer between polls pushes the mailbox out of the GPU caches: round trip 55 us (poll 86 us);
  16 MB: 308 us; loads instead of stores, or K lines at a fixed stride (any K, S): no. So the GPU caches
  hold the data until the firmware's end-of-command flush, and evicting them costs far more than a launch.
- Hidden `MTLResourceOptions` (decoded in `-[IOGPUMetalResource initWithDevice:options:args:argsSize:]`):
  bits 0-3 CPU cache mode, 4-7 storage mode, Untracked sets kernel flag 0x1000; hidden bits 17 and 19
  set kernel flag 0x2000 (with private storage), bit 18 turns 0x400 into 0x10400 (refused for a buffer),
  bit 24 removes 0x20, 0x400 and 0x1 and keeps 0x10. They reach the driver (`unfilteredResourceOptions`;
  `resourceOptions` hides them; small buffers are suballocated and assert on mixed options, so use
  >= 16 MB). With bits 16, 17, 19, 20, 24 or 25 on the mailbox buffer: still not visible.
- `AGXCompilerCore.framework/ds/` holds the driver's own GPU programs (blits, fast clears, counters,
  mapping updates, late-latched VRR, compute control-flow predicate): none is about events or waits.

- Kernel resource flags directly (`bench/resflags.sh or_hex clear_hex`: lldb on `IOGPUResourceCreate`
  rewrites the flags word at `IOGPUNewResourceArgs`+0x14, 0x1470 for a 16 MB shared buffer): setting
  any of bits 0-31, or clearing 0x1000, 0x400, 0x40, 0x20 or 0x10, gives no working mailbox; 0x800 is
  refused. The rare one-off sightings (6-260 ms, any flags) follow other processes' GPU work: the
  end-of-command flush seems to cover the whole GPU, not one command.

### Pausing a running kernel (GPU firmware, `restore/Firmware/agx/armfw_g16g.im4p` on Preboot)
- The image (IM4P "gfxf", 2.6 MB) is not compressed or encrypted: an RTKit Mach-O at offset 105.
- The firmware can preempt compute: "CDM context store took too long" (CDM = the compute data master),
  per-priority in-flight counters, the kernel's `CtxSwitch Latency Histogram`, `ContextSwitchCount`,
  `canContextSwitch`, `handleContextSwitchInterruptStatus`, and the private
  `disableFineGrainedComputePreemption` on `_MTLCommandBufferDescriptor`.
- But no host command pauses or resumes a kernel: the firmware stores a compute context only when its
  scheduler runs higher-priority work, and restores it when it schedules the kernel again. A pause and
  a resume are two firmware scheduling decisions, each at least the ~21 us go-to-start seen above, so
  no cheaper than a launch; and MSL has no instruction to pause oneself (`yield_simdgroup` only yields
  inside the GPU). Nothing in the strings names a cache flush that the host can request alone.
- Buffers already persist between launches (nothing is re-uploaded), and with pre-submission nothing
  is re-encoded on the critical path: what a launch costs is the firmware noticing `go` and starting
  the kernel, then flushing and writing `done`, the same steps a resume would take.

### What Asahi documents of the firmware interface (`drivers/gpu/drm/asahi/fw/*.rs`, Mesa `src/asahi/genxml/cmdbuf.xml`)
- Host to firmware, all from the kernel driver over the RTKit mailbox (not reachable from user space on
  macOS): a doorbell per pipe (vertex, fragment, compute) to run a work queue; device control messages
  (GrowTVBAck, RecoverChannel, IdlePowerOff, DestroyContext, Initialize, about 20 unknown ones); a
  firmware control channel used to invalidate a context's caches and TLB.
- Work commands in a queue: RunVertex, RunFragment, RunBlitter, RunCompute, Barrier (wait for a stamp),
  InitBuffer; the firmware runs each as a microsequence (StartCompute, WaitForIdle, Timestamp,
  FinalizeCompute writing the stamp, RetireStamp). Four queue priorities.
- Preemption: RunCompute carries preemption buffers (the context store) and a `no_preemption` field.
  The firmware decides when to preempt; there is no pause or resume message.
- Below the firmware, the GPU's compute data master reads a control stream (`cdm_ctrl_stream_base`)
  with five commands: Launch, Barrier (bit 3 invalidates the shader core caches, about 20 unknown bits),
  Stream Link (a jump, or a call with return), Stream Return and Stream Terminate. There is no command
  to wait for a memory value. On macOS this stream is written by Metal's user-space driver in memory
  mapped in our process, so a stream ending in a link back to its start would relaunch the kernel on
  the GPU alone, with no firmware step per launch. Untried: whether a barrier bit makes GPU results
  visible to the CPU and CPU writes visible to the next launch, and how to stop such a loop (a CPU
  write to the stream must reach the stream fetcher; otherwise the loop runs until the firmware
  kills the command, which may reset the GPU).

### The GPU relaunching a kernel by itself: no firmware per launch (`bench/cdmfind.mm`, `bench/cdmva.mm`, `bench/cdmloop.mm`)
- Metal writes the compute stream (the CDM control stream of Asahi and Mesa) in 32 KB segments of our
  own memory (VM tag 100) while encoding. Per dispatch, on M4 (macOS 27.2): `00000000` or `00800000`,
  `01000040` (launch), the pipeline word, `40000001`, grid size in threads (x, y, z), threadgroup size
  (x, y, z), `60000160` (barrier, type 3; the same with or without `memoryBarrierWithScope:`). At
  commit Metal writes `40000000` (terminate) after the last barrier; a full segment ends with
  `20000000 | va >> 32, va & 0xffffffff` (link) to the next one.
- The driver keeps a record per segment: `cpu, 0x8000, 0x8000, flags, gpu va, 0x8000` (found by
  searching memory for the segment's CPU address).
- Patch: one dispatch, then, in place of the next dispatch's first word, a link back to the segment's
  start (`cdmloop loop LIMIT [stop_ms] [bar<hex>] [cpustop] [rtt<N>]`). The GPU then relaunches the
  kernel forever with no firmware step: 0.8-0.9 us per launch (Metal's own barrier), against 1.5 us
  per dispatch for 20000 plain dispatches in one encoder (`cdmloop seq K`).
- Stopping: the CPU turning the link's first word into a terminate (`40000000`, `cpustop`) ends the
  loop; the command completes ~130 us later. (Restoring the word Metal had there left the link's
  second word, an address, in place of the next launch word: in `cdmind` that gave a GPU address
  fault.) The kernel rewriting the link does not stop it (its write is not seen by the stream reader, nor by the
  CPU). If nothing stops it, exiting the process ends it (`_exit` after a 3 s watchdog; the GPU is
  free right after).
- Visibility, with Metal's barrier `60000160`: each launch sees the CPU's writes (the kernel saw the
  stop flag), but the CPU sees the kernel's writes only now and then (~10 times in 300 ms).
- Barrier bits (each added to `60000160`, 300 ms loops): bit 4 (`60000170`) writes the GPU caches back:
  the CPU sees the counter change at every poll (4516 in 300 ms), 1.0 us per launch; bit 3 (the
  shader core cache invalidate in Mesa) 1.18 us per launch; all other bits 0-26: no visibility, ~0.8-0.9 us.
- Round trip with barrier `60000170` (`cdmloop loop 100000000 100 bar60000170 cpustop rtt5000`, 3 runs):
  the CPU writes k to a shared buffer and spins until the looping kernel echoes it: median 1.17-1.42 us,
  p10 1.12-1.38, p99 1.42-1.58, max ~250 us (probably other GPU work preempting the loop), 0 lost
  in 15000. Through the firmware the same takes ~39 us at best.
- A check kernel sizing an indirect work dispatch (`cdmind G [rtt<N>] [iters<N>] [bar<hex>] [idle1] [dump]`):
  the loop is check (1 thread: on a new `go`, grid = G threadgroups, else 0) | work, indirect, 64
  threads per threadgroup | done (1 thread: `done = go`) | link back, each followed by barrier
  `60000170`. The indirect dispatch is the same layout with `08080000` as first word and, in place
  of the grid size, the argument buffer's GPU address (`00000100 00080100` for `0x100_00080100`).
  A grid of 0 is accepted: idle, one pass (check, empty work, done) takes 1.95 us and runs no
  work threadgroup. Round trips (CPU writes G and `go`, spins on `done`, checks 3 results), 2000 each,
  no loss, no wrong result, exactly G threadgroups per `go`:

| G (x64 threads) | median, p99 (us), no work | median, p99 (us), 1000 steps per thread |
|---|---|---|
| 1 | 3.62, 4.04 | 16.9, 17.6 |
| 16 | 3.75, 4.00 | 16.3, 21.5 |
| 64 | 3.21, 4.92 | 17.2, 20.0 |
| 256 | 6.58, 6.92 | 59.4, 79.5 |
| 1024 | 16.9, 17.4 | 197, 274 |

  So a launch costs ~3 us on top of the kernel's own time, against ~35-39 us through the firmware.
- Caveats: it patches a private, undocumented format (may change with the GPU or macOS); the GPU runs
  the loop at full speed the whole time; the patched launch has a fixed grid (an indirect dispatch,
  `CDM Mode` 1 or 2 in Mesa, would let the CPU set the grid per launch).

### Other names found (not tried unless noted)
- `_MTLCommandBuffer`: `commitAndWaitUntilSubmitted`, `commitWithDeadline:`, `deadlineProfile`,
  `encodeSignalEvent:value:agentMask:`; `_MTLCommandBufferDescriptor`: `deadlineProfile`,
  `disableFineGrainedComputePreemption`; AGX command buffer: `setDeadline:`.
- `_MTLCommandQueue`: `commitCommandBuffer:wake:` (hung earlier), `submitCommandBuffer:`,
  `_submitAvailableCommandBuffers`, `dispatchAvailableCompletionNotifications`, `setSubmissionQueue:`.
- `_MTLSharedEvent`: `_encodeIOGPUKernelSignalEventScheduledCommandArgs:value:`.
- AGX device: `getConsistentPerfStateInfoAndReset:`, `getConsistentPerfStateMappingTable`.
- Device flags on this M4: `supportsDeviceCoherency` 1, `supportsDeadlineProfile` 1,
  `supportPriorityBand` 1, `supportsAtomicWaitNotify` 0, `supportsPerformanceStateAssertion` 0.
- New public API in the 27.3 SDK: `optimizeForPersistentKernel`,
  `recommendedPersistentThreadgroupsPerGridForThreadsPerThreadgroup:`, `forwardProgressUsage`
  (Automatic, Weak, SIMDGroupParallel), `contentionRelief`; MSL `yield_simdgroup(uint)`,
  `atomic_wait_*_simdgroup`, `atomic_notify_*_simdgroup`, no system memory scope.
  On M4 (`bench/persist3.mm`): SIMDGroupParallel is refused ("unsupported shader stage and/or
  device"), and a spin loop makes Automatic pick it, so force Weak; `yield_simdgroup` also needs it;
  the recommended persistent threadgroup count is 0. A running kernel still does not see CPU
  writes (and the CPU does not see its writes) within 0.5 s, as before.

## The GPU loop (`MINICPP_METAL_LOOP=1`): what the code now does

The clone's code is the branch's (`metal` at 756ca81) plus this loop, opt-in: without
`MINICPP_METAL_LOOP=1` CumulativeMetal commits one command buffer per launch, as on the branch. The
earlier experiments (pre-submission, the pass chain, the delay step, keep-alive, traces, a CPU check
of every launch) are no longer in the code: `metal-latency/experiments.patch` is their whole diff
against 756ca81 (`git apply` it on a clean checkout of 756ca81). Changes:
`src/constraints/cumulative_metal.metal` (the old kernel's body becomes `checkPair`; new
`loopDone`) and `src/constraints/cumulative_metal.mm` (`ControlStream`, `findCallHigh`,
`Device::findCommands`, `startLoop`, `takeSlot`, `runLoop`, `stopLoop`, the residency set and
`encodeCommand` in `Buffers`, `post` encoding the command, a branch at the top of `runOnGPU`).

### Current code: the loop in an indirect command buffer, one work command re-encoded per launch

The loop described in the next sections (Metal's stream patched to link to a copy of its own
dispatches, a check kernel) was replaced by this one; its code is not in the repository. The code
now does:

- Startup (`Device::startLoop`): an indirect command buffer (ICB) of 3 compute commands, encoded with
  public API as the done kernel (`loopDone`: done = ticket); command 2 then gets the ER pipeline
  (`work`). Its memory comes from the driver's private getter `privateICBuffer` (`contents`, low GPU
  address); `findCommands` checks the header (count, offset, 48-byte commands), `ffffffff
  ffffffff`, the barrier slots and the final Return, or there is no loop. One command buffer:
  `executeCommandsInBuffer` on the ICB. The GPU address's high part comes from Metal's call to the
  ICB in that stream (`findCallHigh`: the word pair `30000000 | high, low`, read only). Then, before
  the commit, only control blocks are written: command 0 becomes a link to the loop; commands 1 and
  2 get a Stream Return in the barrier slots after them (callable alone, one word in); the loop
  buffer (two sections, one per parity of `go`, which only the CPU writes): conditional link to
  itself while `go` is the previous parity; conditional link to a Stream Return (back to Metal) if
  `stop`; barrier; call work; barrier; call done; barrier; and a link back at the end.
- Launch (`runOnGPU`, `Device::runLoop`): the CPU encodes the work command with public API, the
  constraint's 6 buffers (`setKernelBuffer`) and its number of pairs (`concurrentDispatchThreads`),
  writes the Return after it again (Metal rewrites that slot when it encodes), then the ticket, a
  fence, `go` = ticket parity; it waits for `done` = ticket. Nothing per constraint is kept: the
  constraint and `post` are as on the branch (constraints are never destroyed, the solver's pool).
  An earlier version kept one command per constraint (64 slots, encoded at post, chosen by a
  value `sel` through a chain of conditional links, least recently used slot re-encoded):
  `testCumulativeMetal` waited 0.385 s against 0.331 s now, each conditional link evaluated costing
  ~0.25 us (`bench/cdmicbloop.mm`).
- Stop (`~Device`): `stop`, then `go`: the loop returns to Metal's stream and the command buffer
  completes.
- Why `go` keeps a parity: the wait compares `go` with a constant in the loop, so without it the
  GPU would have to reset `go`, and its write could land after the CPU's next one (a lost launch).
- Barriers: Metal's `600201fe` (its barrier for ResourceAlias visibility) after the work and after
  done, and `600209fe` (the same plus bit 11) after go. With `600201fe` everywhere the test fails
  every time (a GPU bound differs from the CPU's); `600fffff` (Mesa) at any one of the three places,
  or bit 11 added at any one of them, makes it pass, and no other of Mesa's extra bits (0, 9, 10,
  12-16, 18, 19) does: something the GPU read for a command (its grid, set by the CPU with
  `concurrentDispatchThreads`, or its `constant Params`) stays as it was unless a barrier with bit 11
  comes between. No document names bit 11: Mesa's `cmdbuf.xml` calls it "Unk 11"; Mesa sets it in
  every VDM barrier (`agx_vdm_barrier`) and in its CDM barrier with all bits 0-19 (a comment there:
  the bits are not understood, and blits needed caches flushed and invalidated between
  dispatches), and leaves it commented out in its minimal CDM barrier; Metal sets it in
  `60000960`, after the helper dispatch that writes an indirect command buffer's arguments, so
  the rule followed is Metal's own: bit 11 between a change to a command and its run.

Nothing of Metal's stream is written, and nothing of the process is scanned for writing; the only
private parts are `privateICBuffer`, the ICB's layout (checked) and the control blocks.

`testCumulativeMetal` with `MINICPP_METAL_LOOP=1`: failures = 981, filtered = 932, unchanged = 8159
(as without the loop, and with `MINICPP_METAL_THRESHOLD=0`), 8009 GPU launches, wait 0.331 s (41 us
per launch, kernel included), against 2.63 s through the firmware.

### How the previous loop worked, in simple words (own stream, check kernel; replaced)

A Metal launch goes CPU -> kernel driver -> GPU firmware -> GPU, and the completion comes back the
same way: ~21 us from the CPU's go to the kernel's start, ~9 us from its end to the CPU seeing done,
plus encoding and commit. CUDA has no firmware in the path. The loop takes the firmware out of every
launch but the first: one command buffer is committed once, at the first use of the GPU, and never
ends. Its GPU program says "check the mailbox, run the work it asks for (possibly none), report done,
go back to the start". The CPU launches by writing into the mailbox; the GPU, which is already
running, picks it up within ~1-2 us.

The GPU part that reads the program is the compute data master (CDM). Its program, the "control
stream", is a list of commands (Mesa's `cmdbuf.xml`, see References): Launch (a dispatch), Barrier,
Stream Link (a jump, or a call), Stream Return, Stream Terminate. On macOS, Metal's user-space driver
writes this stream into memory of our own process while we encode, and the firmware only tells the
CDM where it starts. So we encode three ordinary dispatches with Metal's public API; before
`commit`, `makeLoop` copies them into a buffer of ours (`commands`, 256 bytes, in the loop's
residency set), writes the rest of the loop there in Mesa's format, and changes Metal's stream in one
place only:

| in `commands` (copied from Metal's stream) | what it does |
|---|---|
| `loopCheck`, 31 threads | thread 0: if `go != taken` then `indirect = {groups, 1, 1}`, `taken = go`, else `indirect = {0, 1, 1}` |
| barrier `600fffff` | Mesa's `agx_cdm_barrier` (Metal had `60000160`) |
| `energeticReasoningLoop`, indirect on `indirect`, threadgroups of `threadExecutionWidth` | the ER kernel on the constraint named in the launch buffer (0 threadgroups: nothing) |
| barrier `600fffff` | |
| `loopDone`, 30 threads | thread 0: `done = taken` |
| barrier `600fffff` | |
| Stream Link to the start of `commands` (`20000000 \| address >> 32`, `address`) | written by us |

In Metal's stream, the first two words of the first dispatch become a Stream Link to `commands`
(its address is `commands.gpuAddress`, public API). The thread counts 31 and 30 are just markers, to
find our dispatches in Metal's stream; the dispatches are copied word for word, because their
pipeline words point to state only Metal knows. The barrier is Mesa's: Mesa writes `600fffff` (bits
0-19) after every dispatch, and its Vulkan driver puts it before the write of any flag the CPU polls
while the commands still run (events, query availability: `hk_queue_write`, whose comment says the
flag must be "available system wide" and that without the barrier a dEQP query test flakes). That is
our `done`: with Metal's barrier the CPU sees nothing, with bit 4 alone (`60000170`, used before) it
sees `done` but now and then before the results (see "Results seen before they were all written").
A launch, on the CPU (`runOnGPU`):

1. write the launch buffer: the GPU addresses of the constraint's buffers, its params, the number
   of pairs; write `groups` = pairs / width rounded up;
2. a fence, then `go = v` (v = launch number);
3. wait until `done == v` (spin with `wfe`, which sleeps the core until the cache line changes or
   ~1 us; aborts if the loop's command buffer failed or after 10 s).

The kernel reaches the constraint's buffers through GPU addresses, not through `setBuffer`, so they
must be resident: every `Buffers` adds its buffers to the loop's residency set (on the classic
queue, whose residency changes apply to the running command buffer) and removes them when
destroyed. At exit (`~Device`) the CPU writes `40000000` (Stream Terminate) over the first word of
the link back, in `commands`: the GPU finishes the pass and the command buffer completes. One word,
because the GPU may read the link at any time: writing two words back gave a GPU page fault. If the
process dies, the system ends the command and the GPU is free.

What reads and writes what, following Mesa's rules (the barrier between two dispatches makes what
the first wrote visible to the second, and invalidates the GPU caches so that the second sees what
the CPU wrote before the barrier ran):

- the CPU writes the launch buffer and `groups`, then `go`; loopCheck reads only the mailbox (`go`
  and `groups` share its cache line), and the work, after a barrier, reads the launch: it always
  sees the launch of the `go` loopCheck took (a launch number checked in the work: 0 mismatches);
- loopDone writes `done` after a barrier that follows the work, so when the CPU sees `done` it also
  sees the results.

Details that matter:

- `energeticReasoningLoop` computes its index as threadgroup x size + lane. A kernel that uses only
  `thread_position_in_grid` makes Metal add a 96-thread helper dispatch before an indirect dispatch,
  to choose the threadgroup size (indirect mode 2): one more dispatch per pass, and a stream the
  patch does not expect.
- Metal's stream must start with our three dispatches, in a region of the process with VM tag 100
  (`findStream`). If anything does not match, `makeLoop` changes nothing, the command buffer is never
  committed, and CumulativeMetal says "Metal's compute stream is not as expected, no GPU loop" and
  commits per launch as on the branch.
- The loop never stops while the process lives: the GPU is busy (tools show 96-100% utilization,
  against 7-9% otherwise), and an idle pass costs ~2 us of GPU time. A delay step in idle passes
  does not lower the reported utilization (the firmware counts a running command as busy).
- Another process's GPU work preempts the loop now and then (round trips up to ~250 us).
- It reads and changes Metal's private stream (to find the three dispatches, and the one link); a
  macOS update or another GPU may change it (then it falls back). The loop itself is in our buffer,
  in the format Mesa documents.

### What a launch costs

Round trip of the current loop (CPU writes go, waits until done), with a small kernel: ~5-6 us
(`bench/cdmicbloop.mm`, 10 million round trips: 5.75-6.0 us median from go to done). On RCPSP
J120_43_1 with threshold 0: 437330 GPU launches, 14.2 s of wait in a 15.1 s solve, 32.5 us per
launch, of which ~27 us is the kernel. The previous loop: ~1.2-1.4 us with a 1-thread kernel, ~3-3.6
us with check + indirect work + done (bit 4 alone as barrier), ~1 us more with Mesa's barrier
(6.16 us against 5.15 us in `cdmlate`). Through the firmware the same launch takes ~39 us at best
(pre-submitted) and ~70-160 us committed per launch, as the branch does.

### Submitting without Metal (Mesa's macOS path): not an alternative to the loop

Mesa's Asahi driver once ran on macOS (`docs/drivers/asahi.rst`, "Wrap"; `src/asahi/lib/wrap.c`
still decodes Metal's submissions; Mesa 22.3 `src/asahi/lib/agx_device.c` submitted itself): a
command buffer built once in shared memory (`AGX_SELECTOR_CREATE_SHMEM`), then one
`IOConnectCallMethod(AGX_SELECTOR_SUBMIT_COMMAND_BUFFERS)` per launch naming it, and the completion
on an IOKit notification queue. That skips Metal's encoding and commit, but not the firmware, which
takes ~21 us from go to the kernel's start and ~9 us from its end to done whoever submits: ~30 us
at best, against ~39 us pre-submitted with Metal and ~3 us for the loop. Those selectors and
structures are from macOS 11-12 (Mesa dropped the path in 2023) and would have to be found again
on macOS 27.

### Waiting without a check kernel: what the documentation says, and a conditional link

What the documentation offers for the GPU waiting on the CPU:

- Metal: only events. `encodeWaitForEvent(_:value:)` "pauses the GPU from running the buffer's
  subsequent passes until the event equals or exceeds a value", between encoders only; the CPU
  signals with `MTLSharedEvent.signaledValue` (article "Synchronizing events between a GPU and the
  CPU", the same pattern inside one command buffer). Measured here (`bench/manywait.mm`, "Many
  launches in one command buffer"): 36-40 us per launch, the driver holding each segment until the
  event is signaled and the firmware scheduling it like a new command buffer.
- Asahi (`docs/hw/soc/agx.md`, `docs/sw/agx-driver-notes.md`, `fw/workqueue.rs`): a wait is a
  firmware work item, "Barrier (Wait for Stamp)" (stamp address, value, an event index that makes the
  firmware look again); Linux sync objects are waited for by the kernel before submission; Mesa's
  Vulkan `CmdWaitEvents` ends the command. Nothing waits inside the GPU's command stream.
- Mesa's AGX `cmdbuf.xml` only says, at the VDM Stream Link: "Conditional branching and function
  calls may be supported, see the STREAM_LINK0 struct in mesa/src/imagination/csbgen/rogue_vdm.xml".
  PowerVR's VDM Stream Link (now `src/imagination/csbgen/rogue/vdm.xml`) has `compare_present` (bit
  27), `compare_mode` (24-26), `compare_data` (8-23), and "words 2 & 3 are present. If condition
  passes, link is followed".

Tried on the M4's CDM (`bench/cdmcond.mm <flags> <value> [words]`: a link in our stream, dispatch A
after it, dispatch B at its target, which ran): with bit 27 the CDM Stream Link is 5 words,
`20000000 | 08000000 | condition << 25 | target hi`, `target lo`, `address lo`, `address hi`,
`value`; condition 0 never taken, 1 taken if the 32-bit word at the address equals `value`, 2 taken
if it differs, 3 always (bit 24 changes nothing; bit 9 set makes a taken link fault, so bits 8-23 are
not a compare value here). So the CDM can spin on memory by itself: a conditional link to itself.
`cdmlate ... cond` uses it instead of loopCheck: two sections, each "link to itself while `go` equals
my parity", barrier, work, barrier, done, barrier; the CPU writes the indirect arguments, the launch,
then flips `go` (alone in its buffer, never written by the GPU); done writes the launch's number.
No shader runs and no barrier is crossed while idle. First run: 20000 round trips, 0 wrong, 5.28 us
each (6.16 us with loopCheck). Not yet in CumulativeMetal.

### PowerVR as a guide to the CDM (what its documentation named, and what the M4 does)

AGX descends from PowerVR, whose command formats are open (Mesa `src/imagination/csbgen/rogue/*.xml`,
Linux `drivers/gpu/drm/imagination`); fields Mesa's AGX `cmdbuf.xml` leaves unknown are named there.

- Conditional link (PowerVR VDM `STREAM_LINK0`: `compare_present` bit 27, `compare_mode` bits 24-26):
  on the M4's CDM, 5 words, `20000000 | 08000000 | mode << 24 | target hi`, target lo, address lo,
  address hi, value; taken if `(32-bit word at address) OP value`, unsigned, OP in PowerVR's
  `CMPMODE` order (`rogue/ppp.xml`): 0 never, 1 less, 2 equal, 3 less or equal, 4 greater, 5 not
  equal, 6 greater or equal, 7 always (`bench/cdmcond.mm`, every mode checked with value 5 and words
  4, 5, 6; the word after the address is ignored).
- The link's target high part is 16 bits (bits 0-15), as in PowerVR's `volcanic/cdm.xml`; Metal's
  own links have high parts `0x100` and `0x10`.
- Link with return (bit 28) and Stream Return (`80000000`): a call. Metal uses it: for
  `executeCommandsInBuffer` it calls the indirect command buffer's commands, which end with a
  Return (`bench/cdmicb.mm` walks Metal's stream block by block; for a GPU-read range Metal also
  runs two helper dispatches, the second on arguments inside the ICB, after a barrier `60000960`).
- PowerVR's `CDM_USER_MODE_QUEUE` (registers `cdm_cb_queue`, `cdm_cb_base`, `cdm_cb`, a
  `stream_start_offset`): a CDM fed from a user-space ring. Asahi's AGX compute job has no such
  fields (the firmware writes `0x1a420` = stream base, preemption buffers, helper program,
  `0x1a440 = 0x24201`), and only the firmware programs them. PowerVR's waits are firmware commands too
  (`FENCE` on a sync value). So nothing found avoids the firmware; the loop is a software version of
  the user-mode queue.

The loop with a conditional link (`cdmlate ... cond`): no loopCheck, the CDM spins on `go`
(two sections, one per parity of `go`, which only the CPU writes; the CPU writes the indirect
arguments and the launch before flipping it). 30 million round trips: 0 wrong, 5.33 us each (5.04
us without the barrier after the link, also 0 wrong, but Mesa's rule wants it); with `call`, the
body once as a subroutine: 2 million, 0 wrong, 5.45 us. Idle (`bench/gpupower`, IOReport "GPU
Energy", no root): no loop 0.12 W (GPU off 91%), check-kernel loop 1.52 W, conditional link 1.30 W,
both at P15 100%: no shader runs while waiting (GPU SRAM 0.3 W -> 0), but the firmware keeps the
GPU at its top state while a command runs.

Metal's own barriers (`bench/m4ts.mm`, Metal 4 compute encoder, `VIS=<options> m4ts`): a barrier
with `MTL4VisibilityOptionNone` or `Device` is `60000160`; with `ResourceAlias` it is `600201fe`
(bits 1-8 and 17), for every pair of stages. With `600201fe` after every dispatch instead of Mesa's
`600fffff` (`cdmlate 11 32 18 rtt30000000 atoms16 vary cond bar600201fe`): two runs of 30 million
round trips, 0 wrong, 4.51 and 4.56 us each (5.33 us with `600fffff`). So Metal can write the loop's
barriers itself (a Metal 4 barrier with ResourceAlias visibility). A precise `writeTimestamp` is not a
stream write: Metal ends the segment there (`40000000 00000000`) and the firmware writes the
timestamp, so it cannot replace the done dispatch. The handle Metal gives for an indirect command
buffer (`gpuResourceID`, and the 8 bytes `setIndirectCommandBuffer` writes into an argument buffer)
is an index (1), not an address (`bench/icbaddr.mm`). But the driver's ICB object has a private
getter, `privateICBuffer` (class `IOGPUMetalIndirectCommandBuffer`; the same object as its ivar
`_buffer`), an `AGXG16GFamilyBuffer` whose `contents` is the ICB's memory and whose `gpuAddress` is
its low GPU address (0x18000 where Metal calls `0x10_00018068`): a header (word 6 = 0x68, the
commands' offset), `ffffffff ffffffff`, then the 12-word commands. So the ICB's memory is found
without scanning the process; only the high part of the GPU address (0x10) still comes from
Metal's call word.

The loop inside an indirect command buffer, Metal's stream untouched (`bench/cdmicbspin.mm`,
`bench/cdmicbcall.mm`): an ICB's commands are in a tag-100 region of the process (after `ffffffff
ffffffff`: 12 words per command, a barrier slot `60000000` (`60001560` with `setBarrier`), the
launch (`00000000 00000004 400006xx 40000000`, grid, threadgroup size), a barrier slot; a Return
after the last). Found:
- the ICB's first command rewritten into a wait (conditional link to itself) works, and so does a
  jump from it to a buffer of ours whose Stream Return goes back to Metal's stream after
  `executeCommandsInBuffer` (the call's return address is kept by the CDM): the command buffer then
  completes normally;
- an ICB launch copied into our buffer runs, and runs as an indirect dispatch (mode 1: word 0 bit
  27, the arguments' address instead of the grid);
- a Return in the two slots after command k makes it callable alone (called one word in, at its
  launch); "if sel != k jump over; call command k" for k = 1..K picks one by a value in memory
  (K = 4, 20, 64: only the chosen one runs);
- a command re-encoded with public API after the commit, while the GPU waits, runs with its new
  bindings (Metal rewrites the launch words, `400006xx` becomes a new argument-table entry, and
  leaves the slots alone).
So each constraint can encode, once at post, its own ICB command with public API (pipeline, its
buffers bound with `setKernelBuffer`), and a launch is then only data: the number of threadgroups,
`sel`, `go`. Not built yet.

### Porting it to another Mac (instructions for an agent)

Everything below runs as a normal user (no root, no SIP change). Paths are in the `minicpp-metal`
clone; the benchmarks build with
`clang++ -std=c++20 -O2 -fobjc-arc X.mm -framework Metal -framework Foundation -o X`. The code is
the one described in "Current code: the loop in an indirect command buffer" above.

1. Try it: build `testCumulativeMetal` and `rcpsp_cli`, run
   `MINICPP_METAL_LOOP=1 MINICPP_METAL_STATS=1 ./tests/testCumulativeMetal`. It must print the same
   `failures = ..., filtered = ..., unchanged = ...` line as without the variable, and no "no GPU
   loop" message. If so, go to step 6.
2. If it says "no GPU loop", one of three checks failed (add a print in `startLoop` to see which):
   - `privateICBuffer` is missing: list the ICB class's methods and ivars with `bench/icbclass.mm`
     (here: `IOGPUMetalIndirectCommandBuffer`, getter `privateICBuffer`, ivar `_buffer`); use the one
     that gives a buffer whose `contents` holds the commands.
   - The layout differs: `bench/icbmem.mm` prints the ICB's memory (3 dispatches of 135, 162, 189
     threads, threadgroup 27). Expected (M4, macOS 27.2): header word 1 = number of commands, words
     6 and 7 = offset (0x68) and size (48 bytes) of the commands; `ffffffff ffffffff`; per command
     a barrier slot `60000000`, the launch (10 words: `00000000 00000004 400006xx 40000000`, grid
     in threads x y z, threadgroup x y z), a barrier slot `60000000`; a Stream Return `80000000`
     after the last. Adapt `findCommands`, `command(k)` (called one word in, at the launch) and
     `setReturn` (the two slot words after the launch) to what it shows.
   - Metal's call to the ICB is not found (`findCallHigh`): `bench/cdmicb.mm 0` walks Metal's stream
     for `executeCommandsInBuffer` block by block; here the call is `30000010` then the commands' low
     address (`privateICBuffer`'s `gpuAddress` + the offset). The high part is the call's bits 0-15.
3. Control blocks (Mesa `cmdbuf.xml` and PowerVR, see "PowerVR as a guide to the CDM"; check them
   on the new GPU with the probes before the code): Stream Link `20000000 | high, low`; with return
   (a call) `30000000 | high, low`; Stream Return `80000000 80000000`; conditional link
   `28000000 | compare << 24 | high, low, address low, address high, value` (compare 2 equal, 5 not
   equal; `bench/cdmcond.mm` tests every mode); a call into an ICB command and the selection by a
   value in memory: `bench/cdmicbcall.mm <sel> [K] [late]` (late: re-encoded after the commit).
4. Barriers: `600201fe` (what Metal writes for a Metal 4 barrier with ResourceAlias visibility:
   `VIS=2 bench/m4ts`) after the work and after done, `600209fe` (the same plus bit 11, which Metal
   writes after its ICB helper, `60000960`: `bench/cdmicb.mm 1`) after go. On another GPU read
   Metal's own values with those two probes, and keep the rule: Metal's strongest barrier after
   each dispatch, plus Metal's bit for "a command changed" after go. If unsure, Mesa's `600fffff`
   (`libagx_dgc.h`, `agx_cdm_barrier`) everywhere is the safe choice (a little slower).
5. Check correctness with `testCumulativeMetal` (step 1), not only with a benchmark: `cdmlate`
   (30 million round trips) passes with `600201fe` everywhere, but the test fails every time with
   it, because only the solver changes a command (its grid) and its parameters between launches.
6. Stop: `stop` then `go`; the loop takes its Stream Return and the command buffer completes. While
   experimenting, keep a watchdog that `_exit`s the process if the loop does not stop (the GPU is
   free once the process ends), and never rewrite a block the GPU may be reading: write the loop
   before the commit, and after it only the work command (public API) and its Return, while the
   loop waits for `go`.
7. Validate: step 1 in all three modes (no variable, `MINICPP_METAL_LOOP=1`, and with
   `MINICPP_METAL_THRESHOLD=0`), then RCPSP: same nodes and makespan with `-a ER` and `-a ER-GPU`
   (`bench/rcpsp_bench.sh`, see the results below).

On other GPUs (M1-M3) the same CDM blocks exist (Mesa describes them for G13 and G14; the
conditional link and the call come from PowerVR), but the ICB's layout, the getter and the barrier
bits may differ: steps 2-4 find them. Older macOS versions may lack `MTLResidencySet` (macOS 15+).

### References

- Mesa, `src/asahi/genxml/cmdbuf.xml` (the CDM control stream: block types Launch 0, Stream Link 1,
  Stream Terminate 2, Barrier 3, Stream Return 4; the launch words, indirect modes, the barrier's bits
  with bit 3 the shader core cache invalidate, the link's address layout):
  https://gitlab.freedesktop.org/mesa/mesa/-/blob/main/src/asahi/genxml/cmdbuf.xml
  This is where the stream layout above comes from; the M4 words were then read from memory.
- Mesa, how to write the stream and sync with the CPU: `src/asahi/libagx/libagx_dgc.h`
  (`agx_cdm_launch`, and `agx_cdm_barrier`, the `600fffff` barrier after every dispatch);
  `src/asahi/vulkan/hk_query_pool.c` (`hk_queue_write`: the barrier before a flag the CPU polls);
  `src/asahi/vulkan/hk_cmd_dispatch.c` (`hk_cdm_cache_flush`); `src/gallium/drivers/asahi/agx_state.c`
  (`agx_batch_init_state`: the barrier at the start of a batch so the GPU sees what the CPU wrote).
  https://gitlab.freedesktop.org/mesa/mesa/-/tree/main/src/asahi
- Mesa on macOS: `docs/drivers/asahi.rst` ("Wrap"), `src/asahi/lib/wrap.c` (the IOKit selectors
  Metal uses to submit), Mesa 22.3 `src/asahi/lib/agx_device.c` (its own macOS submission).
- Asahi Linux kernel driver, the firmware interface (`fw/*.rs`: work queues, RunCompute, Barrier,
  microsequences, `cdm_ctrl_stream_base`, preemption buffers) and the submission path
  (`queue/compute.rs`, `gpu.rs`, `workqueue.rs`, `fw/channels.rs`):
  https://github.com/AsahiLinux/linux/tree/asahi/drivers/gpu/drm/asahi (and its `fw/` folder);
  user-space interface: https://github.com/AsahiLinux/linux/blob/asahi/include/uapi/drm/asahi_drm.h
- PowerVR (AGX's ancestor), Mesa `src/imagination/csbgen/rogue/vdm.xml`, `cdm.xml`, `ppp.xml` and
  `volcanic/cdm.xml` (STREAM_LINK0 with `compare_present`, `compare_mode`, `with_return`; CMPMODE):
  https://gitlab.freedesktop.org/mesa/mesa/-/tree/main/src/imagination/csbgen
- Apple, indirect command buffers: `MTLIndirectCommandBuffer`, `MTLIndirectComputeCommand`
  (`setKernelBuffer`, `concurrentDispatchThreads`), `executeCommandsInBuffer:withRange:`, and
  `MTL4ComputeCommandEncoder` barriers (`MTL4VisibilityOptions`), in the SDK headers
  (`Metal.framework/Headers/MTLIndirectCommandBuffer.h`, `MTLIndirectCommandEncoder.h`,
  `MTL4CommandEncoder.h`) and https://developer.apple.com/documentation/metal/indirect-command-encoding
- Asahi Linux, "Tales of the M1 GPU" (how the GPU, the firmware and the driver fit):
  https://asahilinux.org/2022/11/tales-of-the-m1-gpu/

### RCPSP results

Solve time in seconds of `rcpsp_cli` (search FF, the default), one run at a time on the M4, timeout
300 s (`>300`), from `bench/rcpsp_bench.sh`; raw data in `metal-latency/rcpsp_results.csv` (CPU and
branch) and `rcpsp_results_loop.csv`, `rcpsp_results_icb.csv` (the loop, current code).
Columns: ER on the CPU (`-a ER`); ER-GPU as on the branch, one command buffer per launch, with the
default threshold (100000 steps) and with threshold 0 (every propagation on the GPU); ER-GPU with the
GPU loop (`MINICPP_METAL_LOOP=1`, the current code), with both thresholds. Instances: the two of `docs/GPU.md` (3 runs each, min-max) and, one
run each, BL, Pack and PSPLib instances of Figure 5 of Tardivo et al., "Constraint Propagation on GPU:
A Case Study for the Cumulative Constraint" (https://par.nsf.gov/servlets/purl/10443267), chosen for
CPU times from ~1 s to ~2 min here (`rcpsp_cli` is 10-100x faster than the paper's MiniZinc runs).
Every completed run has the CPU's nodes and makespan.

| instance | activities | nodes | CPU ER | branch, default | branch, thr 0 | loop, default | loop, thr 0 | runs |
|---|---|---|---|---|---|---|---|---|
| Bl2520 | 25 | 44662 | 4.07 | 4.11 | 55.4 | 3.90 | 9.98 | 1 |
| Bl2512 | 25 | 78210 | 9.15 | 9.25 | 96.2 | 8.85 | 19.4 | 1 |
| Bl2502 | 25 | 188455 | 17.6 | 17.6 | 259 | 17.5 | 50.1 | 1 |
| Bl2514 | 25 | 479854 | 50.7 | 51.1 | >300 | 51.8 | 148 | 1 |
| pack030 | 21 | 19506 | 1.10 | 1.11 | 26.4 | 1.09 | 5.06 | 1 |
| pack021 | 23 | 118589 | 15.1 | 15.0 | 145 | 14.6 | 28.7 | 1 |
| pack032 | 18 | 589771 | 22.9 | 22.8 | >300 | 23.0 | 102 | 1 |
| pack026 | 24 | 1825253 | 100 | 100 | >300 | 99.2 | >300 | 1 |
| J30_43_1 | 30 | 16266 | 2.97 | 2.98 | 31.4 | 2.91 | 6.53 | 1 |
| J30_5_1 | 30 | 1387529 | 102 | 102 | >300 | 102 | 207 | 1 |
| J60_10_1 | 60 | 244 | 0.072-0.081 | 0.073-0.082 | 0.266-0.289 | 0.059-0.064 | 0.069-0.072 | 3 |
| J120_10_1 | 120 | 616 | 0.443-0.449 | 0.334-0.365 | 0.652-0.719 | 0.157-0.162 | 0.189-0.195 | 3 |
| J120_43_1 | 120 | 75357 | 53.8 | 41.8 | 61.1 | 17.4 | 14.9 | 1 |

- J120 is where the GPU pays: the loop solves J120_43_1 in 17.4 s (default threshold) and 14.9 s
  (everything on the GPU: 437330 launches, 32.5 us each, ~27 us of it the kernel) against 53.8 s on
  the CPU (3.1x and 3.6x) and 41.8 s for the branch at its best (2.8x); J120_10_1 2.8x faster than
  the CPU, J60_10_1 1.2x.
- BL, Pack and J30 (18-30 activities): at the default threshold no propagation reaches the GPU,
  so the three default columns are the CPU's. With every propagation on the GPU the loop is 5-6x
  faster than the branch (Bl2502: 50 s against 259 s; Bl2514 148 s, the branch over 300 s), but
  still 2-5x slower than the CPU: such a propagation takes the CPU a few us, less than one launch of
  the loop (~5-6 us plus the kernel).
- The default threshold, measured for the branch's ~100 us launches, is too high for the loop:
  J120_43_1 is faster at threshold 0 than at the default.

The loop columns again with the indirect-command-buffer loop (Metal's barriers, bit 11 after go): one
command per constraint (`slots`) and the current code, one work command
re-encoded per launch (`rcpsp_results_icb.csv`), against the previous loop after Mesa's barrier fix
(J30_5_1 thr0 not run) and the CPU; one run each, seconds (the raw data of the previous and slots
columns is not in the repository):

| instance | CPU | previous | previous thr0 | slots | slots thr0 | current | current thr0 | nodes (all) |
|---|---|---|---|---|---|---|---|---|
| J60_10_1 | | 0.062 | 0.072 | 0.060 | 0.081 | 0.064 | 0.069 | 244 |
| J120_10_1 | | 0.164 | 0.200 | 0.160 | 0.193 | 0.162 | 0.195 | 616 |
| J120_43_1 | | 16.699 | 15.676 | 16.817 | 15.118 | 17.407 | 14.942 | 75357 |
| pack032 | 22.873 | 23.172 | 107.974 | 22.800 | 102.124 | 22.992 | 101.541 | 589771 |
| J30_5_1 | 102.262 | 102.036 | | 103.483 | 208.819 | 102.107 | 207.421 | 1387529 |

Every run has the CPU's nodes and makespan. With threshold 0 the small instances (pack032: 18
activities, 2 resources; J30) send millions of propagations of a few us of CPU work each to the GPU,
each paying the round trip (~5 us plus the kernel): the default threshold keeps them on the CPU.

### Results seen before they were all written (solved: Mesa's barrier)

With bit 4 alone (`60000170`) after each dispatch, two loop runs at threshold 0 explored a different
tree: pack032 589773 nodes and J30_5_1 1387530, against 589771 and 1387529 everywhere else (same
makespans); re-running pack032 15 times gave 589771 in most runs, 589772 or 589768 in a few. What was
found:

- The GPU runs each launch exactly once (a counter in loopCheck equals the CPU's launches), and the
  work always saw its own launch's parameters (a launch number in `Launch`: 0 mismatches).
- Snapshotting the results at `done` and comparing them with the buffers just before the
  constraint's next launch: in some runs 1-2 launches in ~4.2 million had results that changed
  after `done` (a bound still at its input value, est 61, at `done`, 62 later). With the whole launch
  recomputed on the CPU a few us after `done`, 5 runs out of 5 were right.
- `bench/cdmlate.mm` reproduces it outside the solver (`cdmlate 11 32 18 rtt30000000 atoms16 vary`):
  4-5 launches in 30 million have their slots wrong at `done` and right 100 us later, although all
  their threadgroups had run. No CPU fence (`dmb ish`/`osh`/`sy`, `dsb sy`) changes it.
- The other direction (`gpureset`, `validate` in cdmlate): data the CPU wrote before `go` is seen
  stale by a dispatch that reads it in the same pass where it sees `go` (before any barrier), and
  fresh by the next dispatch. CumulativeMetal reads the launch only in the work, after a barrier.

The fix is the sync rule Mesa's driver follows (References): a full barrier, `agx_cdm_barrier`
(`600fffff`, bits 0-19), between the dispatch that writes the results and the one that writes the
flag the CPU polls (Mesa's `hk_queue_write`, for events and query availability, with a comment that
without it a dEQP query test flakes). With it: `cdmlate` 0 wrong in 30 million round trips (6.16 us
each, against 4 wrong at 5.15 us with `60000170` in the same run conditions), and CumulativeMetal now writes it after each of the
loop's dispatches. Write-combined buffers with `60000170` also gave 0 wrong in 30 million, but 9.3 us
per round trip, and nothing documents why.

The debug code used here (MINICPP_METAL_LATE, MINICPP_METAL_VERIFY, MINICPP_METAL_LOOP_BARRIER, the
run and launch-number counters) was in a patch against the previous loop (not in the repository)
(patched in place in Metal's stream, `experiments.patch` history); the code has only the loop.

## History of the code changes (no longer in the code; see `experiments.patch`)

Pre-submission, then the default (`MINICPP_METAL_PRESUBMIT=0` for the old commit per launch;
`cumulative_metal.mm`, `.metal`, `.hpp`): pre-submitted launches on a
Metal 4 queue (low-latency wait by default). The Device keeps 3 launches queued, each
`waitForEvent:go value:v`, an indirect dispatch of `energeticReasoningLaunch`, `signalEvent:done`;
the kernel reads the constraint's buffers (GPU addresses), params and thread count from a shared
launch buffer; every constraint's buffers are in the queue's residency set. `propagate` fills the
launch and indirect buffers, sets `go`, spins on `done`, then re-encodes the slot (~6 us CPU).
Errors abort from the commit feedback, or after 10 s without `done`; at exit the waiting launches
run with 0 threads. Same search as ER and the old path (J120: 616 nodes, makespan 111);
testCumulativeMetal passes in every mode.

| solve time, median of 3 | ER (CPU) | ER-GPU default | + presubmit | ER-GPU threshold 0 | + presubmit |
|---|---|---|---|---|---|
| J120_10_1 | 0.446 | 0.273 | 0.205 | 0.65-0.67 | 0.40-0.41 |
| J60_10_1 | 0.073 | 0.073-0.085 | 0.066 | 0.271 | 0.164 |

Per launch at threshold 0: 157-164 us -> 93-98 us: GPU start ~30-36 us after `go`, the real ER
kernel ~45 us (the classic `kernelStartTime`/`kernelEndTime`, ~7 us, are not reliable: they stay
~13 us when a test kernel's loop is 10x longer), completion seen ~13 us after.


GPU loop (`MINICPP_METAL_LOOP=1`, opt-in; falls back to pre-submission if the stream is not as
expected): one command buffer on the classic queue, committed once, whose compute stream is patched
(`makeLoop`) into loopCheck (31 threads) | Metal's helper that converts indirect arguments (96 threads;
Metal adds it for this pipeline, then uses indirect mode 2, first word `10880000`) |
energeticReasoningLaunch, indirect | loopDone (30 threads) | jump back, with barrier `60000170` after
each. A propagation fills the launch buffer and the threadgroup count, sets `go`, and waits (wfe) for
`done`; the constraints' buffers are in the queue's residency set (added while the loop runs: no
fault seen). At exit the jump becomes a terminate. testCumulativeMetal passes (same counts; 8009 GPU
launches at threshold 0: total wait 0.361 s, against 0.708 s pre-submitted). Same search everywhere.

| solve time (3 runs) | ER (CPU) | commit per launch | pre-submission | GPU loop |
|---|---|---|---|---|
| J120_10_1, default threshold | 0.424-0.434 | 0.342-0.382 | 0.195-0.201 | 0.157-0.165 |
| J120_10_1, threshold 0 | | 0.648-0.687 | 0.402-0.414 | 0.195-0.196 |
| J60_10_1, default threshold | 0.071 | 0.080-0.085 | 0.065-0.069 | 0.061 |
| J60_10_1, threshold 0 | | 0.268 | 0.169-0.170 | 0.070-0.071 |

At threshold 0 a J120 launch now takes 50 us end to end (3896 launches, 0.195 s of wait), most of it
the kernel itself (~45 us), against ~100 us pre-submitted and ~165 us committed.

Delay step (`MINICPP_METAL_LOOP_DELAY_US`, default 1, 0: none): loopDelay (28 threads) after loopDone
runs `delay` dependent steps on one thread in a pass that ran no launch, calibrated at the loop's
start (passes per second with no delay and with 4096 steps). In CumulativeMetal an idle pass takes
~8.6 us (with Metal's helper dispatch), 4096 steps ~47-60 us more, so 1 us is ~87 steps; but right
after the start the GPU is still slow (idle pass 48.8 us) and the calibration then gives 20 steps.
J120 threshold 0: 0.203 s (no delay), 0.205 s (1 us), 0.219 s (5 us). testCumulativeMetal passes.

GPU utilization as tools report it (`ioreg` IOAccelerator "Device Utilization %", what Activity
Monitor shows): 7-9% without the loop, 96-100% while `cdmind 4 hold6000` idles (no delay, no work
threadgroup run). The firmware counts the GPU busy while a command runs, and the loop is a command
that never ends, so a delay step lowers power at most, not the reported usage: only stopping the
loop when there is nothing to do brings it down.

Metal's helper dispatch (`bench/cdmhelper.mm <file.metal> <kernel> <tptg> [...]`): before an indirect
dispatch, Metal adds a 96-thread helper and uses indirect mode 2 (first word `10880000` or
`10080000`, reading the helper's buffer) whenever the kernel uses only `thread_position_in_grid`:
Metal then chooses the threadgroup size itself. With any threadgroup builtin
(`thread_index_in_threadgroup`, `threads_per_threadgroup`, `threadgroup_position_in_grid`) the size is
ours and the dispatch reads our arguments directly (mode 1, `08080000`), no helper. Threadgroup size,
tracking, `setBytes`, the pipeline's creation: no effect. `energeticReasoningLaunch` now computes its
index as group x size + lane: no helper in the loop; tests pass; J120 threshold 0 0.194-0.198 s,
default 0.155-0.156 s; J60 threshold 0 0.069 s, default 0.058 s (delay 0; with 1 us: same or +0.01 s).

### Public barriers in the compute stream (`bench/cdmbar.mm <variant>`, `bench/m4pass.mm K G [vis<N>] [iters<N>]`)
What each public call puts between two dispatches:

| call | stream |
|---|---|
| classic encoder: no barrier, or `memoryBarrierWithScope:` (buffers, textures, render targets, all), `memoryBarrierWithResources:` | `60000160` (Metal puts it after every dispatch of a serial encoder anyway) |
| classic concurrent encoder | nothing; with `memoryBarrierWithScope:` `60000160` (and a helper dispatch) |
| classic: another encoder | `60000160` |
| classic: fence, or `encodeSignalEvent:` between encoders | `60000160` then `40000000`: a separate stream, so a firmware step |
| Metal 4: no barrier | nothing |
| Metal 4: encoder barrier, `MTL4VisibilityOptionNone` or `Device` | `60000160` |
| Metal 4: encoder or queue barrier, `MTL4VisibilityOptionResourceAlias` (alone or with Device) | `600201fe`: bits 1-8 and 17, so bit 4 (the cache write-back) |
| Metal 4: producer barrier (`barrierAfterStages:`), any visibility | nothing |
| Metal 4: another encoder | `40000000`: a separate stream |

The SDK documents ResourceAlias as "may be the GPU+CPU (system) memory coherence point" on some
systems: on the M4 it is. So a public-API version of the GPU loop: one Metal 4 command buffer of K
passes (check | work, indirect | done, each followed by an encoder barrier with ResourceAlias), no
patching. `m4pass 20000 4` (ResourceAlias): 2.56 us per pass, 2007 round trips while it runs, none
wrong, median 4.21 us (p10 2.83, p90 14.5, p99 15.8, max 253); the patched loop (`cdmind 4`) 2.75-3.6 us
median, p90 ~3.8. With visibility None or Device the CPU sees nothing until the command buffer
completes. Encoding costs the CPU 0.41 us per pass (8.2 ms for 20000 passes, which the GPU runs in
51 ms); the first pass started 1.9 ms after the commit of this 20000-pass command buffer. A complete
version keeps the next command buffers encoded and queued, so that the GPU goes on to the next one.

Time between GPU launches (`MINICPP_METAL_STATS`, the CPU time from the end of a launch to the start
of the next, GPU loop):

| | launches | median | p90 | p99 | max | gaps over 1 ms / 5 ms |
|---|---|---|---|---|---|---|
| J120_10_1, threshold 0 | 3896 | 0.7 us | 1.1 us | 2.5 us | 41 us | 0 / 0 |
| J120_10_1, default threshold | 790 | 0.7 us | 343 us | 2.3 ms | 3.7 ms | 34 / 0 |
| J60_10_1, threshold 0 | 1730 | 0.5 us | 0.8 us | 2.2 us | 23.5 us | 0 / 0 |
| J60_10_1, default threshold | 78 | 0.5 us | 2.6 ms | 9.9 ms | 9.9 ms | 10 / 3 |

At threshold 0 the CPU does almost nothing between launches (J120: 616 nodes, ~6.3 launches and
~350 us per node, nearly all of it waiting for the GPU): the GPU is the bottleneck, and the launches
come back to back. At the default threshold the gaps are the CPU propagations in between, up to a
few ms. A loop that stops after ~10 ms without a launch would stay on for these whole solves.

The pass chain in CumulativeMetal (`MINICPP_METAL_CHAIN=1`; left unfinished, opt-in): Metal 4
command buffers of `MINICPP_METAL_CHAIN_PASSES` (default 2000) passes loopCheck | indirect
energeticReasoningChain | loopDone, each followed by a ResourceAlias encoder barrier; a feeder thread
keeps 3 encoded and committed while launches come and stops after `MINICPP_METAL_CHAIN_IDLE_MS`
(default 10) without one. testCumulativeMetal fails in two ways (`MINICPP_METAL_VERIFY=1` recomputes
each launch on the CPU and compares):

- A constraint created while chain command buffers are committed: its buffers, added to the queue's
  residency set and committed, are not usable by those command buffers. The GPU writes nothing for
  its launches (no fault, no error), until a command buffer committed afterwards runs.
  `MINICPP_METAL_CHAIN_DRAIN=1` waits for the committed ones to complete after each residency change,
  which fixes this. The classic queue (pre-submission, the loop) applies residency changes to work
  already queued or running.
- With the drain, some launches are seen done before their results: the GPU changed 0 bounds when
  done = v was seen, and the right ones 5 ms later. m4pass does not show it, with a different grid
  for each go, CPU-written input, or contended `atomic_fetch_max` on memory the CPU resets before
  each go (0 wrong). Likely residency again (`~Buffers` removes buffers and commits while command
  buffers run); not pursued, since the loop works.

A fix would sub-allocate every constraint's buffers from one buffer made resident once, so that the
residency set never changes while the chain runs.

Nothing private gives a public loop either. The device reports `supportsCommandBufferJump` 1,
`supportsVirtualSubstreams` 1 and `maximumComputeSubstreams` 2, but no call encodes a jump: the only
one is the indirect command buffer call (`executeCommandsInBuffer:`), which returns. The private
`-[_MTL4CommandBuffer encodeWaitForEvent:value:]`, `encodeWaitForEvent:value:timeout:` and
`encodeSignalEvent:value:` end the stream (`40000000`), so each is a firmware step, like a fence.

`src/constraints/cumulative_metal.mm`:

- `MINICPP_METAL_TRACE=<file>`: per-launch CSV (stages, CPU time of the same work, queued cumulatives per fixpoint).
- `MINICPP_METAL_KEEPALIVE_US=<us>`: tiny blit every <us> on another queue.
- `MINICPP_METAL_BUSY_MB=<MB>`: looping fill of <MB> on another queue, to raise the GPU clock.

## Files

- `experiments.patch`: the whole diff of the earlier experiments in CumulativeMetal against 756ca81
  (pre-submission, pass chain, delay step, keep-alive, traces, verify); the code now has only the loop.
- `bench/rcpsp_bench.sh`: the RCPSP runs of "RCPSP results".
- `bench/cdmlate.mm`: reproduces results seen after `done` in the GPU loop (`G T R [rtt<N>] [bar<hex>]
  [barwork<hex>] [atoms<N>] [vary] [gpureset] [devlaunch] [iters<N>] [gap<us>]`).
- `bench/`: the micro-benchmarks (build: `clang++ -std=c++20 -O2 -fobjc-arc X.mm -framework Metal -framework Foundation -o X`;
  `gpustates.mm` uses `-framework CoreFoundation -lIOReport` and runs a command: `./gpustates "<command>"`).
  Main ones: `launch.mm`, `presub.mm`, `split.mm`/`split2.mm`, `chain.mm`/`chainK.mm`, `kick.mm`,
  `keepalive.mm`, `erk*.mm` (real ER kernel), `levers.mm` (private APIs), `ktmark.mm` (kdebug markers, for `ktrace` with root), `waitmode.mm` (event, status or shared flag),
  `ktpresub.mm` (pre-submitted, event-gated, with markers; 4th argument `lwait`), `kaprobe.mm` (keep-alive kinds),
  `lowlat.mm` (private queue options), `m4gate.mm` (Metal 4, pre-submitted behind a queue-level wait),
  `persist3.mm` (macOS 27 persistent-kernel options), `manywait.mm` (many gated launches in one command buffer), `sysscope.mm` (hidden system memory scope,
  hidden resource options), `evict.mm` (mailbox through GPU cache eviction),
  `cdmfind.mm`/`cdmva.mm` (find Metal's compute stream and its GPU address), `cdmloop.mm` (the GPU relaunching a kernel by itself), `cdmind.mm` (a check kernel sizing an indirect work dispatch; `hold<ms>` idles first), `cdmhelper.mm` (when Metal adds its helper dispatch), `cdmbar.mm` (what public barriers encode), `m4pass.mm` (the GPU loop with public Metal 4 API).
- The indirect-command-buffer loop: `bench/cdmcond.mm` (conditional link, every compare mode),
  `bench/cdmicb.mm` (Metal's stream for `executeCommandsInBuffer`, block by block),
  `bench/cdmicbspin.mm` (a wait, a jump and an indirect launch inside an ICB),
  `bench/cdmicbcall.mm` (one ICB command chosen by a value in memory, `late` re-encoding),
  `bench/icbclass.mm` and `bench/icbmem.mm` (the driver's ICB class, and its memory through
  `privateICBuffer`), `bench/icbaddr.mm` (what public API gives for an ICB: an index),
  `bench/m4ts.mm` (Metal 4 timestamps and the barriers Metal writes per visibility option,
  `VIS=<n>`), `bench/gpupower.mm` (GPU power and states from IOReport, `-framework CoreFoundation
  -lIOReport`). `bench/cdmicbloop.mm` (the whole loop as a benchmark, written by a subagent whose
  run was stopped; not checked).
- `rcpsp_results.csv` (CPU and branch columns, all instances; its loop columns are the previous
  loop), `rcpsp_results_loop.csv` and `rcpsp_results_icb.csv` (the loop columns, current code): the
  RCPSP runs of "RCPSP results".
- `hunt/`: the private-API hunting tools and the full class dump.
- `gamemode/`: the full-screen test app (`main.mm`, Info.plist for game and non-game copies).

## Not done (needs root or Xcode)

- Instruments Metal System Trace timeline of a launch (Xcode is now installed; `xctrace` works).
