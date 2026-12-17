# Backends

`-DENABLE_GPU=ON` selects the backend from the platform, and cmake prints it (`GPU_BACKEND: ...`):

- **Metal** on macOS, where `ENABLE_GPU` is on by default. Only the cumulative constraint has a Metal version.
- **CUDA** elsewhere. `ENABLE_GPU` is off by default, and needs the NVIDIA toolkit.

The models do not change: `cumulativeER(..., CDevice::GPU)` uses the backend of the build.

# To run the GPU Demo (NVIDIA)

First, configure cmake with the GPU turned on.
Make sure the nvidia libraries and tools are available. cmake should find them

```
cmake -DCMAKE_BUILD_TYPE=Release -DENABLE_GPU=ON
```

Then compile

```
make -j10
```

And finally run rcpsp

```
./rcpsp ../data/rcpsp/J60_10_1.json
```

To see the effect (or lack thereof of the GPU, go in the model and edit the propagator creation to use the CPU
version rather than the GPU version.

That is:

```
emacs ../examples/gpu/rcpsp.cu
```
The extension (`cu`)  tells to invoke the C++ version that supports CUDA (line 68). That's a CPP file really. The matching
header  (if one existed) would be  in `../examples/gpu/rcpsp.cuh`. Note that this is the case for the propagator
source code (the `*_gpu.cu` and `*_gpu.cuh` files in `../src/constraints/`).

On a test machine at UConn, the difference is:

| Bench    | CPU  | GPU  |
|----------|------|------|
| j60_10_1 | 2.6s | 0.05 |
|          |      |      |

# Cumulative: GPU and GPU2

`cumulativeER` has two CUDA versions with the same propagation, selected by its last argument:

- `CDevice::GPU` (`src/constraints/cumulative_gpu.cu`): a kernel writes the relevant intervals to a vector, and a
  second one reads and checks them.
- `CDevice::GPU2` (`src/constraints/cumulative_gpu2.cu`): a single kernel computes and checks the intervals. It is
  up to twice as fast, and always does the same number of propagations.

Both are limited to 128 activities (`MaxActivities`) and abort with a message beyond that. On macOS both select the
Metal version, which has no such limit. `rcpsp_cli` runs them with `-a ER-GPU` and `-a ER-GPU2`.

# Bin Packing

`binpacking_gpu` solves Bin Packing instances (BPPLIB format, in `data/bpp/`) with the lower bounds of the
bin packing constraint computed on the GPU (`src/constraints/binpacking_gpu.cu`). `-a CPU` switches to the CPU
constraint with the same model and search, and `-s` prints the search statistics:

```
./binpacking_gpu -s -t 10 -i data/bpp/Scholl2/N3W2B1R1.BPP
./binpacking_gpu -s -t 10 -a CPU -i data/bpp/Scholl2/N3W2B1R1.BPP
```

The kernels use `__reduce_max_sync`, which needs a GPU of compute capability 8.0 (Ampere) or newer.
The CPU-only build has the same model as `binpacking` (`examples/basic/binpacking.cpp`).

# Metal (Apple GPUs)

`src/constraints/cumulative_metal.mm` is the Metal counterpart of `cumulative_gpu.cu`, and
`cumulative_metal.metal` its kernel. The build embeds the kernel in the library, and Metal compiles it at the
first use: the command line tools are enough, Xcode is not needed.

Launching a kernel takes about 0.1ms, whatever its size. Propagations too small to be worth it are computed by
the same algorithm on the CPU, with the same result. Two environment variables help to evaluate this:

- `MINICPP_METAL_THRESHOLD`: size up to which a propagation stays on the CPU (default 100000). 0 sends everything
  to the GPU, and a huge value nothing.
- `MINICPP_METAL_STATS`: when set, prints the number of propagations on each side, and their times. It slows the
  GPU launches down a little.

```
./rcpsp_cli -a ER-GPU -i data/rcpsp/psplib/J120_10_1.json
MINICPP_METAL_STATS=1 MINICPP_METAL_THRESHOLD=0 ./rcpsp_cli -a ER-GPU -i data/rcpsp/psplib/J120_10_1.json
```
