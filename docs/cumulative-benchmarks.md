# Energetic Reasoning on CPU, NVIDIA and Metal

Measurements of the cumulative constraint with Energetic Reasoning (`cumulativeER`) on the RCPSP instances of
Figure 5 of the ER-GPU paper, in December 2026, on the `metal` branch.

## Machines

|          | M4                       | ben                      |
|----------|--------------------------|--------------------------|
| CPU      | Apple M4 (4P + 6E cores) | Threadripper PRO 9995WX  |
| GPU      | M4, 10 cores             | RTX PRO 6000 Blackwell   |
| OS       | macOS 27.2               | Ubuntu 24.04             |
| Compiler | Apple clang 21           | clang 20, CUDA 13.3      |
| Flags    | Release, default         | Release, `-march=native` |

Every version uses a single CPU core: the search is sequential, and only the propagation of the cumulative
constraint runs on the GPU.

On ben, the new sequential version and both NVIDIA versions are built with `-march=native`, which lets the
compiler use the processor's AVX-512 instructions (see "Compiler flags on ben"). The old sequential version on
ben, and every version on the M4, use the default flags.

## Versions

| Column    | `-a`      | Code                       |
|-----------|-----------|----------------------------|
| old       | `ER`      | `cumulative.cpp` (b1627f7) |
| new       | `ER`      | `cumulative.cpp` (17af3a7) |
| v1        | `ER-GPU`  | `cumulative_gpu.cu`        |
| v2        | `ER-GPU2` | `cumulative_gpu2.cu`       |
| Metal     | `ER-GPU`  | `cumulative_metal.mm`      |
| all-Metal | `ER-GPU`  | `cumulative_metal.mm`      |

- **old**: the sequential version before commit 17af3a7. It collects the relevant intervals in a vector, then
  checks each against every activity, reading the bounds from the variables.
- **new**: the sequential version since 17af3a7. Same algorithm and filtering, see "What changed in the
  sequential version".
- **v1** (NVIDIA): two kernels. The first writes the relevant intervals to a vector in GPU memory, the second
  reads and checks them.
- **v2** (NVIDIA): one kernel. Each thread computes the candidate intervals it checks, with no vector in between.
- **Metal**: one kernel, like v2. Large propagations run on the GPU, small ones on the CPU with the new
  sequential code.
- **all-Metal**: the same code with `MINICPP_METAL_THRESHOLD=0`: every propagation runs on the GPU, as on NVIDIA.

The two Metal columns are explained in "Metal and all-Metal" below.

On macOS, `ER-GPU` and `ER-GPU2` both select the Metal version.

## Results

Seconds to prove optimality; ">" means the run did not finish within the limit. Wherever two versions finished,
they explored the same tree (same nodes and failures). Bold marks the fastest time in each row.

Time limits: 60 s on the M4, 300 s on ben.

| Instance  | M4 old |    M4 new | M4 Metal | M4 all-Metal | ben old | ben new | ben v1 |    ben v2 |
|-----------|-------:|----------:|---------:|-------------:|--------:|--------:|-------:|----------:|
| Bl2005    |  22.45 |  **1.57** |     1.60 |        41.55 |    34.6 |    2.38 |   5.40 |      2.91 |
| Bl2007    |   1.84 |  **0.13** | **0.13** |         3.56 |    3.21 |    0.21 |   0.50 |      0.26 |
| Bl2012    |   1.75 |  **0.21** | **0.21** |         3.01 |    3.21 |    0.34 |   0.41 |      0.22 |
| Bl2016    |   3.52 |  **0.21** | **0.21** |         8.14 |    5.57 |    0.39 |   1.15 |      0.58 |
| Bl2501    |   6.36 |      0.45 |     0.45 |         6.04 |    9.34 |    0.67 |   0.79 |  **0.42** |
| Bl2502    |    >60 | **16.62** |    16.77 |          >60 |    >300 |    18.6 |   37.0 |      19.7 |
| Bl2507    |   1.56 |  **0.10** | **0.10** |         2.02 |    2.60 |    0.16 |   0.24 |      0.12 |
| Bl2508    |    >60 |      9.54 | **9.53** |          >60 |     277 |    11.4 |   25.4 |      14.4 |
| Bl2509    |  25.44 |      1.76 |     1.76 |        26.35 |    36.4 |    2.61 |   3.14 |  **1.72** |
| Bl2510    |  31.99 |      1.69 | **1.68** |        33.07 |    46.2 |    2.88 |   4.38 |      2.26 |
| Bl2511    |  12.65 |  **0.61** | **0.61** |        18.92 |    17.5 |    1.00 |   2.48 |      1.28 |
| Bl2512    |    >60 |      8.84 |     8.81 |          >60 |     158 |    11.1 |   14.2 |  **7.70** |
| Bl2514    |    >60 | **49.48** |    49.96 |          >60 |    >300 |    57.2 |    104 |      57.2 |
| Bl2515    |    >60 |  **5.23** |     5.24 |          >60 |     154 |    6.04 |   13.3 |      7.29 |
| Bl2518    |  15.02 |  **1.00** |     1.04 |        15.67 |    23.3 |    1.57 |   1.96 |      1.04 |
| Bl2520    |    >60 |      3.88 | **3.87** |          >60 |    95.7 |    4.96 |   8.46 |      4.51 |
| pack021   |    >60 |     14.43 |    14.40 |          >60 |     213 |    17.0 |   20.9 |  **11.5** |
| pack030   |  13.62 |  **1.09** | **1.09** |        32.32 |    19.5 |    1.40 |   4.02 |      2.08 |
| pack032   |    >60 | **21.43** |    21.44 |          >60 |    >300 |    23.4 |   77.8 |      42.1 |
| J30_43_1  |  47.83 |      2.92 |     2.90 |        37.84 |    72.3 |    3.44 |   4.51 |  **2.48** |
| J60_10_1  |   1.62 |      0.07 |     0.07 |         0.33 |    2.82 |   0.092 |  0.034 | **0.022** |
| J60_30_1  |  28.58 |      1.39 |     1.73 |         3.61 |    40.1 |    1.46 |   0.38 |  **0.28** |
| J90_10_1  |   9.67 |      0.40 |     0.34 |         0.96 |    12.9 |    0.33 |   0.14 | **0.075** |
| J120_10_1 |  15.21 |      0.43 |     0.33 |         0.80 |    20.5 |    0.46 |   0.13 | **0.067** |
| J120_43_1 |    >60 |     52.39 |    32.70 |          >60 |    >300 |    50.6 |   15.8 |  **7.30** |

BL instances have 20 or 25 activities, the Pack instances here 18 to 23, and the PSPLIB instances 30 (J30) to
120 (J120).

How the numbers were taken:

- Each value comes from one full run. ben's new, v1 and v2 columns were all run on the same day, one after the
  other, on an otherwise idle GPU.
- ben's old column was measured earlier with the default flags and not rerun: several of its runs take minutes.
- Repeated runs varied by a few percent on the GPU, and by up to about 25% for the sequential versions on ben.
- The other benchmarks in Figure 5 (pack001, pack022, pack026, pack052, J30_5_1, J30_6_1, J30_14_1, J30_30_1,
  J60_17_1) did not finish within the limits in most columns and are left out.

## Findings

1. **The new sequential version is 7 to 35 times faster than the old one** at the same flags: 8 to 35 times on
   the M4, 7 to 13 times on ben with the default flags. It explores the same tree and does the same number of
   propagations. On ben, `-march=native` makes it another 1.1 to 4.8 times faster.
2. **NVIDIA v2 is about twice as fast as v1** (1.3 to 2.2 times), with the same tree.
3. **On NVIDIA, the GPU's advantage depends on the size.** Against the new sequential version on ben:
   - from 60 activities up, v2 is 4.2 to 6.9 times faster, and v1 2.4 to 3.8 times;
   - on BL, Pack and J30, v2 ranges from 1.8 times slower (pack032) to 1.6 times faster (Bl2501), and the
     sequential version is faster on 9 of these 20 instances. v1 is slower than the sequential version on all 20.
4. **On the M4, Metal brings little.** all-Metal is slower than the new sequential version on every instance.
   Metal, which keeps the small propagations on the CPU, is 1.2 to 1.6 times faster than the sequential version
   at 90 to 120 activities, ties on BL, Pack and J30, and is slower on J60_30_1.
5. **Before these changes, the comparison favored the GPU.** On ben, v1 is 5 to 158 times faster than the old
   sequential version: these are the two versions the paper compares. v2 ranges from 1.8 times slower to 6.9 times
   faster than the new sequential version.

## What changed in the sequential version

The algorithm and its result are unchanged. Four changes speed it up:

1. **The bounds are copied once per propagation** into small arrays, instead of being read through the variables
   in the innermost loop. Alone, this gives 2.2 to 3.2 times on ben.
2. **The inner loops run only over the activities that use the resource** (duration and demand both positive).
   The others have no energy and cannot be filtered.
3. **Duplicate candidate intervals are skipped.** The candidates are built from the starts of i (est, lst)
   and the ends of j (ect, lct). A fixed activity has one start or end instead of two, so its pairs give
   fewer than 12 intervals, and none of them twice.
4. **The filtering loop is skipped when it cannot filter anything.** The first loop also computes the largest
   amount an activity could be pushed by; if the slack of the interval is at least that, the second loop is
   skipped.

The new version also needs no vector of intervals, so it allocates nothing during propagation. Changes 2 to 4
are in the NVIDIA v2 and Metal kernels too.

## Compiler flags on ben

With the default flags, the compiler on ben uses only the basic x86 vector instructions (4 integers at a time).
The 9995WX supports AVX-512 (16 at a time), which `-march=native` enables. The new sequential version on ben, in
seconds (median of 3, same trees):

| Instance  | default | `-mavx2` | `-march=native` |
|-----------|--------:|---------:|----------------:|
| Bl2501    |    1.36 |    0.749 |           0.677 |
| Bl2510    |    4.11 |     2.05 |            2.48 |
| pack030   |    2.39 |     1.71 |            1.65 |
| J30_43_1  |    7.31 |     4.23 |            3.28 |
| J60_10_1  |   0.273 |    0.117 |           0.092 |
| J90_10_1  |    1.58 |    0.595 |           0.332 |
| J120_10_1 |    1.74 |    0.713 |           0.456 |

The flag barely changes the NVIDIA versions, whose CPU part is small: v1 and v2 took the same time with and
without it, within a few percent.

The build now passes this flag by default (cmake option `NATIVE_ARCH`, on unless set to `OFF`). A program
built with it may not run on another processor: configure with `-DNATIVE_ARCH=OFF` to build binaries for other
machines. On the M4 the flag changes nothing: J120_10_1 and J30_43_1 took the same time with and without it.

## Metal and all-Metal

Both columns run the same Metal code; the only difference is where each propagation runs.

- **Metal** (the default) decides for each propagation. It counts the steps the propagation needs: the pairs of
  activities to examine (those where at least one activity changed) times the activities that use the resource.
  Above 100,000 steps, the propagation goes to the GPU; at or below, it runs on the CPU, with the same code as the
  new sequential version. The threshold is where a GPU launch starts paying off on this M4.
- **all-Metal** sets the threshold to 0 (`MINICPP_METAL_THRESHOLD=0`), so every propagation goes to the GPU, however
  small. This is what NVIDIA v1 and v2 do on ben, so it is the column to compare with them.

Both give the same filtering, hence the same tree; only the time differs. With 25 activities, a propagation has at
most 625 pairs × 25 activities = 15,625 steps, far below the threshold. So on BL, Pack and J30, Metal never uses
the GPU: it is the new sequential version, and its times match that column. The GPU is used only from 60
activities up, and even there only for the larger propagations, after many activities changed. On J120_10_1,
Metal sent 790 propagations to the GPU and kept 3,106 on the CPU:

| J120_10_1 (M4) | GPU | CPU   | Time   |
|----------------|----:|------:|-------:|
| new            |   0 |   all | 0.43 s |
| Metal          | 790 | 3,106 | 0.33 s |
| all-Metal      | all |     0 | 0.80 s |

all-Metal is slow because each propagation, even a tiny one, pays a launch latency of 70 to 110 µs (next
section), which is more than the CPU needs to compute it. Metal avoids most of these launches, so it is never much
slower than the sequential version, but it is faster only where large propagations are frequent. On J60_30_1 it is
slower (1.73 s against 1.39 s): 3,282 propagations go to the GPU and wait 0.96 s in total, while the CPU would have
computed them faster. The threshold suits J90 and J120 better than J60.

On NVIDIA, a launch costs 4 to 8 µs, and sending everything to the GPU was the best choice: a threshold made v1
slower on ben (Bl2501: from 0.77 s to 1.2 to 1.4 s).

## Why Metal brings little on the M4

A propagation on the GPU costs a fixed launch latency on top of the computation:

| Tiny kernel, launch to result | Time         |
|-------------------------------|--------------|
| NVIDIA (ben)                  | 4 to 8 µs    |
| Metal (M4)                    | 70 to 110 µs |

On the M4, most of that time is spent before the GPU starts: about 16 µs for the driver to schedule the work, then
50 to 70 µs before the GPU begins executing it. The following did not reduce it measurably: a completion event
polled by the CPU instead of waiting (already used, saves 30 to 50 µs), the Metal 4 API, preparing launches in
advance and double buffering. Keeping the GPU busy with a background kernel shortens the launches and makes the
solver 20 to 25% faster on large instances, at the cost of a GPU that never idles; it is not in the code.

On J120_10_1, Metal made 790 launches and waited 0.245 s for them, of which the GPU computed for 0.123 s. Without
the latency, Metal would take about 0.2 s, twice as fast as the sequential version. The rest of the gap comes from
the hardware: the M4 has a small GPU and fast CPU cores, while ben has a GPU with about 24,000 cores. On one
core, the new sequential version runs about as fast on both machines (J120_10_1: 0.43 s on the M4, 0.46 s on ben).

The threshold of 100,000 steps was measured on this M4 and may not suit other Macs. `MINICPP_METAL_THRESHOLD`
changes it, and `MINICPP_METAL_STATS=1` prints how many propagations went to each side.

## Reproducing

From `build/`, configured with `-DENABLE_GPU=ON`. On ben, also with

```
-DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CUDA_HOST_COMPILER=clang++-20
```

`-march=native` comes from the `NATIVE_ARCH` option, on by default.

Then:

```
./examples/rcpsp_cli -a ER -i ../data/rcpsp/psplib/J120_10_1.json
./examples/rcpsp_cli -a ER-GPU -i ../data/rcpsp/psplib/J120_10_1.json
./examples/rcpsp_cli -a ER-GPU2 -i ../data/rcpsp/psplib/J120_10_1.json
MINICPP_METAL_THRESHOLD=0 ./examples/rcpsp_cli -a ER-GPU -i ../data/rcpsp/psplib/J120_10_1.json
```

`-t` sets the time limit in seconds. The instances are in `data/rcpsp/bl`, `data/rcpsp/pack` and
`data/rcpsp/psplib`. The old sequential version is in commit b1627f7.
