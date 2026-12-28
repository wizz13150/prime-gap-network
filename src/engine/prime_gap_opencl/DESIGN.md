# SOL-39 — OpenCL prime-gap worker

## CUDA compatibility

The OpenCL worker returns the same kind of result as the CUDA auditor: a canonical list of verified gap pairs under the audit geometry and the base-2 Euler–Jacobi rule. Internally, either GPU can append raw records in atomic completion order. The worker sorts the pairs by their offsets within each descriptor and credits them in ascending descriptor order. Compare serialized canonical pairs with the same threshold and emission filter. [OpenCL worker](worker.cpp) · [CUDA walk](../prime_gap_native/candidate_walk.cuh)

- **Geometry.** The worker reuses CUDA's range plan. Each physical block covers 30 × 2^25 integers. Descriptors own consecutive blocks and may scan one block of right halo. The last descriptor follows the CUDA tail-clipping rule. The requested part is divided into consecutive class-30 slot slices in the same proportions as CUDA. A slice can find an upper endpoint past its own end. The lower endpoint determines ownership and both endpoints must lie in the requested range. Set `--audit-sm` to the CUDA auditor's actual SM count. It defaults to 82 for the RTX 3090 on GPU runs. Set `--descriptor-blocks` to the same descriptor size as the auditor. Its default is 64. [CUDA range plan](../prime_gap_native/memory_plan.h) · [OpenCL planner](worker.cpp)
- **Search.** Each slice starts with its first Euler–Jacobi-positive candidate. At anchor (a), the sieve walk looks backwards for the farthest positive candidate below (a+G). If none is found after (a), it scans forward from the threshold boundary. A positive point below the threshold is enough to authorize a jump. The search applies no further primality tests to anchors. [OpenCL walk](kernels.cl) · [CUDA walk](../prime_gap_native/candidate_walk.cuh)
- **Proof and refusal.** Before ownership, range clipping or the emission filter, the host checks all raw rows of a descriptor. It uses the native `prime12` endpoint verifier, which executes the 13-base screen. Each odd interior value surviving the same 3/5 checks must either fail Euler–Jacobi or have a compositeness witness from the native screen. The worker exits with an error before publishing gaps if a row fails. An error in the host buffer capacity or a timed dispatch at or above 100 ms also aborts the run. [OpenCL proof](worker.cpp) · [Native primality helpers](../prime_gap_native/pgn_mr96.cuh) · [Deterministic bound for the first 12 bases](https://arxiv.org/abs/1509.00864)

### Known split and ticket frequency

The composite 160696461657079906273 passes the base-2 Euler–Jacobi test. It divides the true gap of 956 into 410 and 546. At thresholds 900 and 954 the CUDA and OpenCL CPU walks both returned zero raw gaps for the fixture. At 546 both produced a raw row and refused the descriptor at proof. The harness directly executes the CUDA C++ walk and proof on CPU and compares it with the OpenCL logic. It checked the result with 1, 32, 64 and 1,024 modeled slice lanes. It also checked a 1,220 gap exactly at its threshold, ownership across a descriptor halo and the difference between physical and clipped tails. [Native incident fixture](../../../tests/test_incident_20261208_APS.py) · [Direct CUDA/OpenCL fixture](../../../tests/test_opencl_cuda_parity.cpp)

The private fresh Gold geometry starts at 150,000,000,000,000,000,000 and divides the range below 2^68 into **580,591 complete nonoverlapping tickets** of 250,000,000,000,000 integers. This particular number lies in ticket **42,785** with zero-based numbering. In a uniform choice over those complete tickets its incidence is **1/580,591 per ticket**, approximately 1.72 × 10^-6. This is the geometry for one known number. The total rate of such splits and the distribution of issued tickets are unmeasured. [Gold lease geometry](../gold/lease_epoch.py#L129-L132)

## One worker with compile-time Montgomery arithmetic

The worker builds the same OpenCL source once per chosen device. AMD builds `PGN_RADIX=24`. Intel and other OpenCL vendors build `PGN_RADIX=32`. The unchosen arithmetic is excluded by preprocessing. CPU fixtures instantiate both versions. The 24-bit version squares six distinct limb pairs and doubles the off-diagonal products. It adds nine reduction products in unnormalized columns below 2^51, propagating the carry only when a limb is cancelled or stored. The 32-bit version interleaves the product and reduction rows with 64-bit intermediates. Each limb sum fits because (2^32 − 1)^2 + 2(2^32 − 1) = 2^64 − 1. Both versions return the canonical residue. [Montgomery square and dispatch](kernels.cl) · [Build options](worker.cpp)

The exponent for an odd candidate (n) is n >> 1. Its longest leading window (k) with (2^k<n) requires zero Montgomery squares. The worker initializes 2^k × R mod n by shifts and conditional subtractions, then uses one square per remaining exponent bit and a modular doubling when that bit is set. The test compares the result with the Montgomery representation of the Jacobi sign. The initialization and doublings still cost integer operations. No table of powers is used. [Euler–Jacobi implementation](kernels.cl)

### AMD RDNA 2, 3 and 4

The AMD instruction references define full-width low and high products as separate `V_MUL_LO_U32` and `V_MUL_HI_U32` instructions. `V_MAD_U64_U32` (named `V_MAD_CO_U64_U32` on RDNA 4) preserves the 64-bit sum and carry. LLVM associates all three with `WriteIntMul`, and its historical throughput guidance assigns them one quarter of the ordinary vector rate. The LLVM model gives the class 8 cycles of dependency latency versus 5 for ordinary integer vectors on GFX10–12. `V_MUL_U32_U24` and `V_MUL_HI_U32_U24` take two 24-bit operands and return bits 0–31 and 32–47 respectively. `V_MAD_U32_U24` returns the low 32 bits of the sum. The ISA compares the narrow low product and MAD cost with simple FP32. The narrow high product is cheaper than the full-width high product, with ordinary vector scheduling in LLVM. The table assumes simple-issue cost for it. Sustained hardware rates remain unmeasured. [RDNA Performance Guide](https://gpuopen.com/learn/rdna-performance-guide/) · [RDNA 2 ISA](https://gpuopen.com/download/rdna2-shader-instruction-set-architecture.pdf) · [RDNA 3 ISA](https://gpuopen.com/download/rdna3-shader-instruction-set-architecture-feb-2023.pdf) · [RDNA 4 ISA](https://gpuopen.com/download/rdna4-instruction-set-architecture.pdf) · [LLVM VOP2](https://github.com/llvm/llvm-project/blob/main/llvm/lib/Target/AMDGPU/VOP2Instructions.td) · [LLVM VOP3](https://github.com/llvm/llvm-project/blob/main/llvm/lib/Target/AMDGPU/VOP3Instructions.td) · [LLVM scheduling](https://github.com/llvm/llvm-project/blob/main/llvm/lib/Target/AMDGPU/SISchedule.td) · [LLVM throughput review](https://reviews.llvm.org/D113986)

Clang 22.1.8 emitted the following for the standalone square probe. Counts include the wrapper's vector address and packing operations. The issue model charges one lane-clock to the other vector instructions and four to each full-width low multiply and wide MAD. Under that charge the 24-bit columns save 27–28 lane-clocks per square. Register allocation, dependencies, memory, scalar instructions, divergence and the production OpenCL driver's compiled code can change actual throughput. [Probe source](../../../tests/opencl_square_probe.cl)

| LLVM target | Radix | Vector instructions | Wide MAD | Full-width low multiply | Modeled issue cost per square |
|---|---:|---:|---:|---:|---:|
| gfx1030 | 24 | 81 | 10 | 4 | 123 |
| gfx1030 | 32 | 85 | 18 | 4 | 151 |
| gfx1100 and gfx1201 | 24 | 77 | 10 | 4 | 119 |
| gfx1100 and gfx1201 | 32 | 80 | 18 | 4 | 146 |

### Intel Xe-HPG and Xe2

IGC expands full 32-bit multiply to `MUL` plus `MACL` for the low half and `MUL` plus `MACH` for the high half. Used together, the halves can take three instructions with a shared multiply and a move from the accumulator. Separate lowering can take four before data placement. The physical integer `MAD` case in IGC accepts a 16-bit multiplicand, so a 24×24 product still needs the general route. The 32-bit radix leaves the most significant limb below 128 in the supported range and avoids the 24-bit packing and carry normalization. [Intel IGC capabilities](https://github.com/intel/intel-graphics-compiler/blob/master/visa/HWCaps.inc#L338-L355) · [MUL and MACH expansion](https://github.com/intel/intel-graphics-compiler/blob/master/visa/HWConformity.cpp#L2506-L2587) · [MAD constraints](https://github.com/intel/intel-graphics-compiler/blob/master/visa/HWConformity.cpp#L4187-L4202) · [MADW expansion](https://github.com/intel/intel-graphics-compiler/blob/master/visa/HWConformity.cpp#L9383-L9399)

By source structure the 32-bit integrated square has 18 product sites, of which six are distinct in the symmetric square part and nine in the reduction, plus three low products for the inverse. The source has 36 double-word add sites before constant elimination and the short final reduction. In the 24-bit column version there are 15 wide products, three low products, three double-word doublings, 14 column additions, five carry shifts and five masks, plus the final reduction. The representative specialized issue estimates were 128–158 lane-clocks per square for 32-bit and 128–163 for 24-bit. The 32-bit estimate assumes simplified carries, including elimination of low cancellation work, and can undercount the portable compiled kernel. The ranges overlap. The Intel build uses 32-bit arithmetic to avoid repacking, without a measured claim that it wins. Intel reports 4,096 INT32 ADD results per cycle on full Xe-HPG. The Xe2 B580 has 160 native SIMD16 vector engines. The product clocks give ADD-scale rates of 8.60 T and 6.84 T lane-clocks/s respectively. These rates are an issue scale. Actual integer multiply throughput, latency hiding and emitted OpenCL ISA remain unmeasured. [Xe-HPG architecture](https://www.intel.com/content/www/us/en/developer/articles/technical/introduction-to-the-xe-hpg-architecture.html) · [Xe2 vector engine](https://download.intel.com/newsroom/2024/client-computing/Intel-Arc-B580-B570-Media-Deck.pdf#page=14) · [A770 specifications](https://www.intel.com/content/www/us/en/products/sku/229151/intel-arc-a770-graphics-16gb/specifications.html) · [B580 specifications](https://www.intel.com/content/www/us/en/products/sku/241598/intel-arc-b580-graphics/specifications.html) · [IGC scheduling model](https://github.com/intel/intel-graphics-compiler/blob/master/visa/LocalScheduler/LatencyTable.cpp#L382-L413)

## Sieve, dispatch and lane fill

The CUDA host table ends at **80,000**. OpenCL uses the same logical cutoff. A shallower screen could admit extra composite anchors before proof, even when it preserves every prime. OpenCL's bitmap stores only the 48 residues coprime to 210 and uses five periodic masks for primes 11–47. Primes above 47 up to `--sieve-local-limit` mark the 573,300-integer local tile. The remaining primes through 80,000 mark 860,160-integer global segments. The root reduction processes 15-bit steps so that the 32-bit dividend remains in range above prime 65,521. Changing the local split keeps the survivor set fixed. [CUDA host primes](../prime_gap_native/search_worker.cu#L745-L775) · [OpenCL sieve](kernels.cl)

For a prime (p), moving its marks from global to local changes estimated work per integer by
(r_L/573300-r_G/860160+(48/210)(c_L-c_G)/p), where (r) is root setup and (c) the effective cost per mark. With 40 lane-clocks per root and a two-lane-clock global premium per mark, the crossover is near 19,646. The initial local default is 20,000. Estimated marks from primes above 47 are 0.23407 per integer through 80,000, including the 0.00408 added beyond 65,521. Cache transactions and atomic contention need GPU timings to establish the physical optimum.

The sieve bitmap stays on the device for a descriptor. Each work-group owns up to four unchanged logical jobs per lane. When a lane finishes a job, it claims the next unstarted one from the work-group's local counter. It does not merge or subdivide CUDA's logical slices. In a CPU scheduling replay using the candidate-test counts from a 16-million-integer CUDA fixture, static lane fill rose from **68.204% to 85.620%** at width 32 and from **64.541% to 84.977%** at width 64. This is the fraction of occupied candidate-test slots. It models neither hardware occupancy nor contention for the local counter. The OpenCL work-group size is 32 for Intel and 64 elsewhere. [CPU scheduling fixture](../../../tests/test_opencl_cuda_parity.cpp) · [OpenCL queue](kernels.cl)

The host times device dispatches and adjusts the number of walk groups per dispatch. It downloads counters and result pairs, verifies them before output, and records host and device stage timings. Only external runs on the target boards can validate throughput, lane refill benefit, register pressure and the 100 ms dispatch condition. [Worker profiling](worker.cpp)

## Operation counts and card projections

On 1,000,000 integers from 150034613206400186773, with threshold 960 and the CPU fixture geometry, the 24-bit path made **2,757 Euler tests**, **165,420 Montgomery squares**, **zero extra-base walk tests** and found one gap. Each local cutoff below gave the same counters and result. The estimate uses 12 and 14 issue slots per local and global mark and 40 per root, with the respective spans normalized to a full tile or segment. This CPU fixture checks the mark counts. The cost includes neither measured device contention nor measured cache traffic.

| Local cutoff | Local marks | Global marks | Estimated marking and root slots per integer |
|---:|---:|---:|---:|
| 8,191 | 182,740 | 51,352 | 3.2991 |
| 16,000 | 199,155 | 34,937 | 3.2857 |
| **20,000** | **204,231** | **29,861** | **3.2849** |
| 32,000 | 214,786 | 19,306 | 3.2910 |
| 65,521 | 230,032 | 4,060 | 3.3328 |
| 80,000 | 234,092 | 0 | 3.3549 |

The 250-trillion-integer ticket needs 277.78 G integers/s for 15 minutes or 138.89 G integers/s for 30 minutes. Use vector lane-clocks and sustained integer-kernel assumptions in the projections. The published FP32 dual-issue or INT8 matrix headline rates do not describe this carry-heavy calculation. [RX 6700 XT](https://www.amd.com/en/products/graphics/desktops/radeon/6000-series/amd-radeon-rx-6700-xt.html) · [RX 6800 XT](https://www.amd.com/en/products/graphics/desktops/radeon/6000-series/amd-radeon-rx-6800-xt.html) · [RX 7800 XT](https://www.amd.com/en/products/graphics/desktops/radeon/7000-series/amd-radeon-rx-7800-xt.html) · [RX 7900 XTX](https://www.amd.com/en/products/graphics/desktops/radeon/7000-series/amd-radeon-rx-7900xtx.html) · [RX 9060 XT](https://www.amd.com/en/products/graphics/desktops/radeon/9000-series/amd-radeon-rx-9060xt.html?specs=1) · [RX 9070 XT](https://www.amd.com/en/products/graphics/desktops/radeon/9000-series/amd-radeon-rx-9070XT.html)

Each scenario divides sustained lane-clocks per second by `squares per integer × slots per square + other slots per integer`. From low to high the square densities are 0.20, 0.18 and 0.165, and the allowances for the sieve, walk outside the square, setup, transfers and proof are 8, 5 and 3 equivalent slots per integer. These are aggregate assumptions. Radeon uses 64 lanes per CU, clocks at 85% of game, game and boost, and utilization of 40%, 65% and 85%. The square costs are 136/123/115 on RDNA 2 and 132/119/111 on RDNA 3/4. Intel uses its ADD-scale rates above, utilization of 25%, 45% and 65%, and square costs of 160/144/128. Driver compilation, hardware scheduling, launch behavior and memory traffic can put measured results outside these scenarios.

| Card | CU or vector engines | Game/base and boost GHz used for the scale | Low | Central | High | Central minutes |
|---|---:|---:|---:|---:|---:|---:|
| RX 6700 XT | 40 | 2.424 / 2.581 | 60 | 149 | 256 | 28.0 |
| RX 6800 XT | 72 | 2.015 / 2.250 | 90 | 222 | 401 | 18.7 |
| RX 7800 XT | 60 | 2.124 / 2.430 | 81 | 201 | 372 | 20.8 |
| RX 7900 XTX | 96 | 2.300 / 2.500 | 140 | 348 | 612 | 12.0 |
| RX 9060 XT | 32 | 2.530 / 3.130 | 51 | 127 | 256 | 32.7 |
| RX 9070 XT | 64 | 2.400 / 2.970 | 97 | 242 | 485 | 17.2 |
| Arc A770 | 512 | 2.100 | 54 | 125 | 232 | 33.3 |
| Arc B580 | 160 | 2.670 | 43 | 100 | 184 | 41.9 |

Rates are in billions of integers per second. Only the RX 7900 XTX is inside 15 minutes centrally. The RX 6700 XT, 6800 XT, 7800 XT and 9070 XT take 15–30 minutes centrally. The RX 9060 XT and the two Arc cards take more than 30 minutes centrally and cross that threshold only in the high scenario. The RX 6700 XT, RX 9060 XT and both Arc cards miss 15 minutes in all three scenarios. Every card is inside 30 minutes in the high scenario.

## Reproduction

Build the standalone target and run the processor tests from the repository root. The Python oracle checks sieve and exact-primality bitmaps, ordered pairs, range and tile edges, and values on both sides of 2^68, 2^69 and 2^70, for each radix.

```sh
cmake -S src/engine/prime_gap_opencl -B tests/opencl_build -DCMAKE_BUILD_TYPE=Release
cmake --build tests/opencl_build --config Release --target prime-gap-worker-opencl --parallel 1
tests/opencl_build/prime-gap-worker-opencl --self-test
python tests/test_opencl_exact.py tests/opencl_build/prime-gap-worker-opencl
clang++ -std=c++17 -O2 tests/test_opencl_arithmetic.cpp -o tests/opencl_build/opencl_arithmetic
tests/opencl_build/opencl_arithmetic
clang++ -std=c++17 -O2 -Itests/opencl_cuda_compat tests/test_opencl_cuda_parity.cpp -o tests/opencl_build/opencl_cuda_parity
tests/opencl_build/opencl_cuda_parity
```

The arithmetic oracle checked 7,000 squares and 1,400 Euler–Jacobi evaluations over 700 moduli in both radices. The Python oracle passed 21 worker fixtures per radix. The C++ worker passed Clang syntax checking with warnings treated as errors, and both OpenCL variants passed offline syntax checking. The external `verif.sh` redirects output to `/tmp`, which maps into AppData on this machine. The checks here used the standalone target and direct compiler invocations inside the permitted worktree.

Replay the square compilation offline with Clang 22.1.8. Vary `gfx1030`, `gfx1100`, `gfx1201` and `PGN_RADIX=24` or `32` to reproduce the comparison.

```sh
clang --target=amdgcn-amd-amdhsa -mcpu=gfx1030 -nogpulib -x cl -cl-std=CL1.2 -Xclang -finclude-default-header -DPGN_RADIX=24 -O3 -S tests/opencl_square_probe.cl -o -
```

On an authorized target board, the benchmark below prints timings and the canonical `GAP` pairs. Set the two audit geometry flags to the CUDA reference configuration. Sweep the physical sieve split with `--sieve-local-limit` on the same interval and compare total time. The SOL-39 checks executed CPU logic and offline compilation only. They did not launch a kernel on the Intel Iris Xe or establish target-card speed. [OpenCL profiling semantics](https://registry.khronos.org/OpenCL/specs/unified/html/OpenCL_API.html)

```sh
tests/opencl_build/prime-gap-worker-opencl --device "AMD Radeon RX 7900 XTX" --audit-sm 82 --descriptor-blocks 64 --range 150034613206400186773 2006550000 --gap-min 960 --time
```
