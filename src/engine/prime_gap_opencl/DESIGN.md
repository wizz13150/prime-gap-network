# SOL-39 — OpenCL prime-gap worker

## CUDA compatibility

The OpenCL worker returns the same kind of result as the CUDA auditor: a canonical list of verified gap pairs under the audit geometry and the base-2 Euler–Jacobi rule. Internally, either GPU can append raw records in atomic completion order. The worker sorts the pairs by their offsets within each descriptor and credits them in ascending descriptor order. Compare serialized canonical pairs with the same threshold and emission filter. [OpenCL worker](worker.cpp) · [CUDA walk](../prime_gap_native/candidate_walk.cuh)

- **Geometry.** The worker reuses CUDA's range plan. Each physical block covers 30 × 2^25 integers. Descriptors own consecutive blocks and may scan one block of right halo. The last descriptor follows the CUDA tail-clipping rule. The requested part is divided into consecutive class-30 slot slices in the same proportions as CUDA. A slice can find an upper endpoint past its own end. The lower endpoint determines ownership and both endpoints must lie in the requested range. Set `--audit-sm` to the CUDA auditor's actual SM count. It defaults to 82 for the RTX 3090 on GPU runs. Set `--descriptor-blocks` to the same descriptor size as the auditor. Its default is 64. [CUDA range plan](../prime_gap_native/memory_plan.h) · [OpenCL planner](worker.cpp)
- **Search.** Each slice starts with its first Euler–Jacobi-positive candidate. At anchor (a), the sieve walk looks backwards for the farthest positive candidate below (a+G). If none is found after (a), it scans forward from the threshold boundary. A positive point below the threshold is enough to authorize a jump. The search applies no further primality tests to anchors. [OpenCL walk](kernels.cl) · [CUDA walk](../prime_gap_native/candidate_walk.cuh)
- **Proof and refusal.** Before ownership, range clipping or the emission filter, the host checks all raw rows of a descriptor. It uses the native `prime12` endpoint verifier, which executes the 13-base screen. Each odd interior value surviving the same 3/5 checks must either fail Euler–Jacobi or have a compositeness witness from the native screen. Invalid rows, result capacity overruns and OpenCL errors abort the run. Completed dispatch timings feed the next batch size. [OpenCL proof](worker.cpp) · [Native primality helpers](../prime_gap_native/pgn_mr96.cuh) · [Deterministic bound for the first 12 bases](https://arxiv.org/abs/1509.00864)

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

The SOL-41 controller started each stage with one group, then targeted 12 ms for either sieve stage and 24 ms for the walk. On Iris Xe it capped the walk at 64 groups and budgeted 16.8 million class-30 slots. The last CUDA job can absorb a remainder above 8,192 slots. Its cursor and anchor persist across dispatches of at most 64 candidate tests on the original walk. On every path, timings come from completed events. [Worker profiling](worker.cpp) · [Khronos event profiling](https://registry.khronos.org/OpenCL/specs/unified/refpages/man/html/clGetEventProfilingInfo.html)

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

### Iris Xe measurements

The tested Iris Xe reports 80 compute units. WDDM attributed the OpenCL probe's activity to engine 0 and returned 1,250 MHz in all five samples during a sustained Euler–Jacobi sequence. This gives a reference capacity of 0.8 trillion lane-clocks/s. The initial benchmark requested 1,006,632,960 integers from 150034613206400186773, at threshold 960. Alignment and CUDA padding brought the physical sieve span to 2,013,266,220 integers. The local sieve, large sieve and walk used 272.782, 44.324 and 369.524 ms out of 803.950 ms wall. The wall rate was 1.252 billion requested integers/s and the local sieve handled 7.380 billion physical integers/s. The walk performed 2,832,998 tests at exactly 60 squares each. That is about 1,739 reference lane-clocks per square for the full walk. [WDDM engine frequency](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/ns-d3dkmthk-_d3dkmt_node_perfdata)

The original driver build reported SIMD32/32/16 for local sieve, large sieve and walk. The final Iris Xe build reported SIMD16/32/8, with SIMD8 for the resumed tail. All queried kernels reported zero spill bytes. A 16 KiB instrumented probe observed 40 simultaneously active groups. The allocation allows up to eight groups per 128 KiB Xe-LP dual subslice before other limits. The probe's residency does not establish production residency. [Intel thread mapping](https://www.intel.com/content/www/us/en/docs/oneapi/optimization-guide-gpu/2024-1/thread-mapping.html) · [Intel shared local memory](https://www.intel.com/content/www/us/en/docs/oneapi/optimization-guide-gpu/2024-2/shared-local-memory.html) · [IGC compiler diagnostics](https://github.com/intel/intel-graphics-compiler/blob/master/documentation/shader_dumps_instruction.md) · [Intel OpenCL spill query](https://registry.khronos.org/OpenCL/extensions/intel/cl_intel_required_subgroup_size.html) · [AMD occupancy](https://gpuopen.com/learn/occupancy-explained/)

The right column uses the extra device time from 96 to 384 groups, multiplied by the reference capacity and divided by the extra operations. The two samples bracket the observed repeat variation. At 384 groups, the earlier 24-bit and 32-bit probes achieved 3.42 and 3.46 billion squares/s. [GPU probes](../../../tests/test_opencl_profile.py)

| Isolated operation | Original issue model, lane-clocks | Effective lane-clocks, 32-bit probe |
|---|---:|---:|
| Montgomery square | 128–158 | 118–129 |
| Random Euler–Jacobi test | 7,680–9,638 for its 60–61 squares, plus initialization and doubling | 11,635–12,671 |
| Prime root reduction | 40 | 32–39 |
| Local atomic, contiguous or strided distinct words | 12 for the whole mark | about 22 |
| Local atomics, one shared word | no contention term | 141–156 |
| Candidate bitmap lookup | no separate term | 146–161 |

The first full tile contains 117,105 local marks at cutoff 20,000, including 2,473 by prime 53. A CPU replay assigned 2,832 to 5,255 marks per lane, with 68.6% active mark slots in SIMD32. Its 16-bank address model reported 51.5% excess same-bank requests and 2.6% excess same-word requests. These are replay counts. The hardware probe with disjoint words had similar timings for both tested strides. It slowed by more than sixfold on a single shared word. The Iris Xe build shares the four densest marking loops over 420-aligned slices, preserving the union of bits, and selects SIMD8 for the walk without changing logical jobs. Other devices use their original subgroup selection and marking schedule. The host dispatch controller applies to every device.

The final release worker on the initial range used 228.251 ms for the local sieve, 46.838 ms for the large sieve, and 255.315 ms for the walk, with 697.988 ms wall and 8.262 ms as the longest of 121 dispatches. The wall rate rose from 1.252 to 1.442 billion requested integers/s (+15.2%). The full walk fell to about 1,202 reference lane-clocks per square. Its 2,832,998 tests and 1,142,636 jumps remained identical, and it returned the 1,220 gap from 150034613206400187773 to 150034613206400188993. Before the tail was made resumable, a single work-group could still exceed 50 ms because the last logical job covered 73,728 class-30 slots. Dividing the remaining physical group count could not shorten that job.

On an 8,000,000,000-integer request from the same start, the release worker finished in 4.441 s including startup (4,343.943 ms worker wall, 1.842 billion requested integers/s). The longest of 377 dispatches was 22.905 ms. The local and large sieves peaked at 8.682 and 2.219 ms respectively. The worker returned the same gap and reported 20,483,798 tests and 8,786,016 jumps. With the same final dispatch policy, the instrumented sweep across 1.007, 2.013, 4.026, 6.040 and 8.000 billion requested integers measured at most 23.185 ms. Earlier experimental schedules reached 74.723, 54.792 and 50.165 ms. Each affected measurement series stopped.

### SOL-44 dispatch measurements

At 8 billion requested integers, the 20-group cap admitted at most 640 lanes per walk dispatch. Dispatches with 1–20 groups each took roughly 20–23 ms. A separate real-walk sweep used 8,192 identical logical jobs on an 8-million-integer clipped range at threshold 300. For 1, 8, 32, 64, 128 and 256 groups of 32 lanes, the walk achieved 0.222, 1.224, 3.555, 5.787, 8.118 and 9.121 million tests/s. Each run performed 98,705 tests, 33,901 jumps and emitted the same 201 gaps. Throughput was still improving at 256 groups. These counts describe dispatched lanes. Peak hardware residency was not measured.

With the original workload cap, the calibrated four-deep in-order queue cut the device interval between dispatches from 99.237 to 62.262 ms on the 8-billion range. With a one-deep queue, the same range took 4,372.110 ms. The walk took 3,036.649 ms, the local sieve 898.631 ms and the large-prime sieve 173.301 ms. Each stage's event timestamps exclude transfers. The time between events can include transfers and device scheduling as well as host submission.

Iris Xe now uses 114,660-integer local tiles with 3,276 bytes of local memory. The physical sieve chunks and large-prime segments retain their alignment. The local cutoff remains 20,000. Walk jobs above 8,192 class-30 slots save their original state and resume in steps of at most 32 candidate tests per lane, with up to 512 groups. Shorter walk jobs keep the original logical walk and use a wider dispatch budget. Iris Xe uses four queued commands once a batch has calibrated. Other devices follow the [discrete-card schedule](#discrete-card-schedule-measured-on-an-rtx-3090).

The three final warm runs had worker wall times of 1,475.331, 1,479.461 and 1,489.014 ms. The median run spent 461.853 ms in the local sieve, 172.951 ms in the large-prime sieve and 622.771 ms in the walk. Both workers sieved 8,053,064,040 physical integers and produced the same 1,220 gap, 20,483,798 tests and 8,786,016 jumps. The median rate rose from 1.830 to 5.407 billion requested integers/s, or from 437 to 148 reference lane-clocks per integer at 0.8 T lane-clocks/s. The final sieve used roughly 63.5 reference lane-clocks per integer and the walk used 62.3. The 80-cycle goal was not reached. These phase timings quantify the current implementation's costs. An absolute hardware limit remains unmeasured. [Before trace](../../../tests/opencl_sol44_before.txt) · [After trace](../../../tests/opencl_sol44_after.txt)

The 8-billion trace counted 22,858,004 candidate bitmap loads, or 1.116 words per test. In the short A/B test a private word cache reduced the count from 1.116 to 0.567 without a repeatable reduction in walk time. The active CUDA walk reads 64-bit global words directly and stores its eight classes in shared memory. The CUDA sieve uses masks through 53, half-warps for 59–4093 and local atomics for larger primes. It carries mark positions and phases across tiles and overlaps the next sieve with the current walk. The OpenCL sieve computes roots per tile or segment and uses global atomics above its local cutoff. [CUDA walk](../prime_gap_native/candidate_walk.cuh) · [CUDA sieve](../prime_gap_native/segmented_sieve.cuh) · [CUDA dispatch](../prime_gap_native/search_worker.cu)

### Ticket projections from the 8-billion measurement

The model transfers the 5.407 billion integers/s median rate using each card's nominal lane-clock capacity divided by the Iris Xe reference of 0.8 T lane-clocks/s. The Radeon figures use 64 lanes per CU and game clocks. The model assumes equal useful work per lane-clock. Driver code, actual clocks, memory and the scheduler can change the rate. Only Iris Xe was measured here. [AMD RDNA performance guide](https://gpuopen.com/learn/rdna-performance-guide/)

| Card | Billion integers/s | Minutes per ticket |
|---|---:|---:|
| Iris Xe, 80 EU, measured 8B rate | 5.41 | 770.6 |
| RX 6700 XT | 41.94 | 99.3 |
| RX 6800 XT | 62.76 | 66.4 |
| RX 7800 XT | 55.13 | 75.6 |
| RX 7900 XTX | 95.52 | 43.6 |
| RX 9060 XT | 35.02 | 119.0 |
| RX 9070 XT | 66.45 | 62.7 |
| Arc A770 | 58.13 | 71.7 |
| Arc B580 | 46.23 | 90.1 |

All OpenCL rows exceed the 30-minute threshold in this model. The supplied RTX 3090 CUDA reference is 4 minutes 30 seconds with a clock of 1,500 MHz.

## SOL-46 arithmetic, dispatch and Radeon issue model

At the reference origin, the old radix-32 test performs 94 preparatory doubles before its 60 squares. Radix 24 performs 70 preparatory doubles. The new seed advances by at most 14 bits per step. A float estimates the quotient and the integer carry chain determines the residue. Over the admitted range the absolute quotient error from rounding and the omitted low limb is less than one for a 14-bit step. The signed difference therefore lies in `[-n, 2n)`. An add on a negative difference or a conditional subtract on a nonnegative difference yields the canonical residue. The Jacobi sign still comes from the low three bits. [OpenCL C floating-point accuracy](https://registry.khronos.org/OpenCL/specs/3.0-unified/html/OpenCL_C.html#relative-error-as-ulps)

Radix 32 groups two exponent bits into two Montgomery squares and one shift by the two-bit digit. For `R = 2^96`, `n < 2^71` and `a < 16n`, the unnormalized square is below `n + a²/R < 2n`. The shift is at most three bits, keeping the value below `16n`. Subtracting `8n`, `4n`, `2n` and `n` conditionally at the end recovers the canonical residue. Radix 24 uses canonical per-square reduction and the short seed because `R = 2^72` gives a tighter bound near the top of the range.

The wheel tables now replace the binary search for the first candidate slot. The pair of boundaries at `last` and `last+1` differs by one slot exactly when `last` is a wheel residue. In the sieve, `B = 2^32 mod p` is obtained from the existing reciprocal. Reducing the radix-32 limbs with `B` replaces seven serial reductions with four. The prime depth of 80,000 bounds the final intermediate to less than `2^33`, so its single carry contributes one more `B`. The five small-prime phases advance across each three-word wheel cycle. The total sieve depth is fixed so the worker preserves CUDA's composite-anchor behavior.

The old 8-billion trace had 52 resumed-walk dispatches with a test in every submitted lane in every one of 32 rounds. Those dispatches account for 13,440,000 of 20,483,798 tests. The 524,288-test dispatch was one of them. `--trace-lanes` counts `SIMD width × max(tests per lane)` using the Intel subgroup reduction. At both the 20,000 and 80,000 local cutoffs, it measured 20,483,798 useful tests out of 22,797,352 slots, or 89.85%. The counter measures test issue slots. Masking inside a test, divergence on accepted candidates and memory stalls occur inside those slots. [Intel subgroup extension](https://registry.khronos.org/OpenCL/extensions/intel/cl_intel_subgroups.html)

The isolated 384-group probes reported 2.462 ms for 196,608 Euler tests and 0.555 ms for 393,216 seed evaluations, at SIMD8. At the previous 0.8 T lane-clocks/s reference these are about 10,020 and 1,130 lane-clocks per operation. In independent probes a canonical square took 159, a canonical double 34, the Jacobi comparison with input feed 70, and final normalization plus comparison with input feed 148. First-mark setup with table loads took 209–252. Those probes have different dependency chains and occupancy. The sieve I/O probes wrote 314,496 words in 25.4 µs with simple local initialization and 46.5 µs with the pattern. Setting the local cutoff to 47 isolated pattern generation and bitmap writing in the worker at 8.15 ms over 8 billion. The 20,000 split in the same sweep spent 452.63 ms in the local stage and 171.31 ms in the large-prime stage. The dense marking and its setup dominate the local stage.

The local cutoffs 8,000, 20,000, 32,000, 47,000, 80,000 preserve the same gap and counters on the 8-billion fixture. In the interleaved three-run comparison, 20,000, 32,000 and 80,000 had wall medians of 1,373.8, 1,275.2 and 1,268.5 ms. Iris Xe uses 80,000 by default, eliminating the separate large-prime stage. The other devices keep the 20,000 split. The wider sieve chunk trial increased inter-dispatch gaps and was discarded.

Three interleaved 8-billion runs per default configuration measured 1,501.236, 1,543.073 and 1,559.359 ms for SOL-44 and 1,315.387, 1,881.399 and 1,262.466 ms for SOL-46. Median wall throughput increased from 5.184 to 6.082 G integers/s, or from 154.3 to 131.5 reference lane-clocks per integer. Median walk GPU time was 619.97 → 381.14 ms. Median sieve GPU time was 629.79 → 629.28 ms. Every run returned gap 1,220, 20,483,798 tests and 8,786,016 jumps. The longest event in the comparison was 13.541 ms, on SOL-44. The longest SOL-46 event was 8.125 ms. The high SOL-46 wall sample still spent 383.11 ms in the walk and 629.28 ms in the sieve. The wall change has more variance than the two kernel totals.

When a descriptor has a successor, the next local sieve prefix is issued on the compute queue after the last walk event retires. The independent read queue only touches the completed counters and rows. The next descriptor waits for and accounts for that prefix before completing its sieve. The 8.15-billion two-descriptor fixture returned the same gap and both counters as the baseline. Its one prefetched prefix had zero measured timestamp intersection with the reads on Iris Xe at both local sieve cutoffs, 20,000 and 80,000. The separate queues permit overlap, while the implementation's scheduler decides actual concurrency. [OpenCL queues and event timestamps](https://registry.khronos.org/OpenCL/specs/unified/html/OpenCL_API.html)

### Radeon projection from compiled assembly

Clang 22.1.8 emitted Wave32 assembly for each RDNA target with a test shim for OpenCL geometry, memory and synchronization builtins. The standalone Euler test, both sieve kernels and both walk kernels contain zero machine calls. The table counts static instructions in the final code. Static counts alone do not measure throughput because each kernel contains loops and masked branches.

| Targets | Euler | Local sieve | Global sieve | Walk | Resumed tail |
|---|---:|---:|---:|---:|---:|
| `gfx1030` / `gfx1031` | 336 | 373 | 125 | 1,454 | 1,116 |
| `gfx1100` / `gfx1101` | 427 | 423 | 153 | 1,691 | 1,294 |
| `gfx1200` / `gfx1201` | 469 | 479 | 162 | 1,902 | 1,436 |

The dynamic estimate counts issued vector slots, using one unit for ordinary instructions and four for wide integer multiplication and multiply-add following the LLVM cost model. It counts 60 square iterations per test and charges 26 conditional double blocks per wave in the central scenario. Over the exact 8-billion interval nine such blocks are mandatory and up to 43 can be issued in any one wave. The assumed Euler fill is 85.62% from the CPU scheduling fixture. The sieve replay counts the maximum mark count per 32-lane prime batch across the physical interval, yielding 2,710,036,768 issued mark slots and 1,884,950,037 useful marks. It also charges root setup, pattern and store loops. The model omits scalar issue, wait states, atomics, memory and walk control outside Euler. [RDNA 2 ISA](https://gpuopen.com/download/rdna2-shader-instruction-set-architecture.pdf) · [RDNA 3 ISA](https://gpuopen.com/download/rdna3-shader-instruction-set-architecture-feb-2023.pdf) · [RDNA 4 ISA](https://gpuopen.com/download/rdna4-instruction-set-architecture.pdf) · [LLVM AMDGPU cost model](https://github.com/llvm/llvm-project/blob/llvmorg-22.1.8/llvm/lib/Target/AMDGPU/AMDGPUTargetTransformInfo.cpp)

| Radeon | Issue units per integer, before → after | Ideal issue minutes | Required game-clock peak for 15 / 30 min |
|---|---:|---:|---:|
| RX 6700 XT | 36.14 → 33.98 | 22.8 | 152% / 76% |
| RX 6800 XT | 36.14 → 33.98 | 15.2 | 102% / 51% |
| RX 7800 XT | 36.49 → 33.88 | 17.3 | 115% / 58% |
| RX 7900 XTX | 36.49 → 33.88 | 10.0 | 67% / 33% |
| RX 9060 XT | 36.15 → 33.55 | 27.0 | 180% / 90% |
| RX 9070 XT | 36.15 → 33.55 | 14.2 | 95% / 47% |

The required percentages divide the ideal issue time by the ticket target. The remaining real costs require hardware measurements of the whole worker on Radeon. The 7800 XT budget at its published game clock is 58.72 lane-clocks per integer for a 30-minute ticket. The 9070 XT budget is 70.78 and the 7900 XTX budget is 50.87 for 15 minutes. [Radeon 6000 clocks](https://www.amd.com/de/products/graphics/desktops/radeon/6000-series.html) · [Radeon 7000 clocks](https://www.amd.com/en/products/graphics/desktops/radeon/7000-series.html) · [Radeon 9000 specifications](https://www.amd.com/en/partner/browse-by-product/radeon-resources.html)

```powershell
python tests/opencl_sol46_amd.py gfx1030 gfx1031 gfx1100 gfx1101 gfx1200 gfx1201
python tests/opencl_sol46_amd.py --revision 6ee38b94 --blocks probe_euler gfx1100
python tests/opencl_sol46_amd.py --blocks probe_euler --blocks pgn_sieve --blocks pgn_large gfx1100
```

The CPU self-test, 21 oracle fixtures per radix and the native CUDA parity fixture passed. The arithmetic oracle covered 703 moduli, 7,030 squares, 35,150 shifts and 1,406 Euler comparisons. At the final Iris Xe default, the ten 1,048,576-integer device fixtures returned all 257 gaps in the same order as the CPU. The known-gap and resumed-tail fixtures passed. `tests/test_opencl_dispatch.py --steady --steady-length 8150000000 --descriptor-blocks 8` selects the two-descriptor reproduction. The release compiler and direct Clang syntax checks stayed in the worktree. The external `verif.sh` was skipped because its absolute `/tmp` output would leave the permitted paths.

## SOL-47 — Iris Xe sieve

The SOL-46 control on 8 billion requested integers sieves 8,053,064,040 physical integers. The exact CPU replay counts 551,344,730 first positions and 1,884,950,037 marks. The Iris Xe probe uses the SOL-46 kernel at SIMD16 and 384 groups. The table scales the difference of the median probe times by the 70,235 production tiles. The isolated bands have different occupancy and contention. Their times are estimates for the production intervals.

| Prime range | First positions | Marks | First-position estimate | Marking estimate |
|---|---:|---:|---:|---:|
| 53–255 | 4,705,725 | 592,692,052 | 2.5 ms | 153.2 ms |
| 256–4,095 | 35,819,850 | 733,349,572 | 10.7 ms | 146.4 ms |
| 4,096–19,999 | 119,259,030 | 318,233,357 | 38.8 ms | 72.3 ms |
| 20,000–80,000 | 391,560,125 | 240,675,056 | 121.7 ms | 72.8 ms |

The control estimates 8.8 ms for the patterns and store and scales the complete probe to 599.6 ms. Sixteen extra local fences add 1.08 ms after scaling. This measures the extra barrier instructions with nearly even arrivals. The CPU replay finds 72.86% useful mark slots in 257 sampled tiles and 1,119,632 additional lane slots between the first and last subgroup arrivals in its equal-cost model. Iris Xe driver 32.0.101.7088 exposes command timestamps and no kernel clock extension. Production barrier waiting remains an estimate from lane skew. [OpenCL probe](../../../tests/opencl_sol47_probe.cl) · [CPU replay](../../../tests/opencl_sol47_replay.py) · [Khronos command profiling](https://registry.khronos.org/OpenCL/specs/unified/html/OpenCL_API.html#clGetEventProfilingInfo) · [Khronos kernel clocks](https://registry.khronos.org/OpenCL/specs/unified/html/OpenCL_C.html)

The CUDA reference owns 32 consecutive tiles per CTA. A warp claims two medium primes. Each half-warp produces three hits per lane per wheel cycle and leaves the exact first unmarked position and phase for the next tile. Larger primes use local atomic OR and preserve their next position and phase as well. The OpenCL worker amortizes absolute setup by seeding one array of residues per descriptor and 32-bit offset bank. Each tile independently reduces its low offset and adds the seeded residue. For an offset `D = 2^32 h + d`, the seed is `(origin + 2^32 h) mod p` and the tile remainder is `(seed + d mod p) mod p`. The queue uploads the next descriptor's seeds before its sieve prefix. [CUDA tile ownership](../prime_gap_native/search_pipeline.cuh) · [CUDA marking](../prime_gap_native/segmented_sieve.cuh)

Iris Xe uses 573,300 integers, 64 work-items and SIMD8 for the local sieve when the cutoff is at least 257. Twenty additional pair patterns replace the marks through 257. The host generates each table by marking the wheel positions of the pair's multiples. For primes below 4,096 the mark loop advances directly in bitmap slots. With `p = 210q + r`, each step advances `48q*d + correction(r, phase)`, where `d` is the next multiplier step. The 48-by-48 packed table stores `d` and the remaining slot displacement. The work-group shares a 16 KiB allocation. Larger SLM allocations change both resident groups and throughput. [Intel Xe-LP implementation](https://www.intel.com/content/www/us/en/docs/oneapi/optimization-guide-gpu/2023-2/intel-xe-gpu-architecture.html) · [Intel thread mapping](https://www.intel.com/content/www/us/en/docs/oneapi/optimization-guide-gpu/2025-2/thread-mapping-and-gpu-occupancy.html) · [AMD compute shaders](https://gpuopen.com/learn/rdna-performance-guide/#compute-shaders)

| Discarded setting | Result in the Iris Xe comparison |
|---|---|
| Bitmap slot recurrence alone on the 114,660-integer tile | 83.8 ms versus 81.1 ms for one physical block. |
| Larger tile alone, 573,300 / 64 or 1,146,600 / 128 | 90.9 and 121.3 ms for one physical block. |
| Isolated bank seeding or eight additional pairs on the original tile | 80.0 and 72.7 ms for one physical block. Together they gave 75.4 ms. |
| Intermediate tiles or eight additional pairs in the full composition | A 191,100-integer tile with SIMD8 and eight pairs gave 61.0 ms for one block. The 81,900-integer tile with bank seeding and eight pairs gave 81.1 ms. The full composition with twenty pairs gave 52.7 ms. |
| Sixteen-way medium-prime phase sharing | 69.8 ms for one block. The expanded patterns cover that dense band at lower cost in the final composition. |
| Exclusive word owners for the first 16 primes | 83.5 ms versus 81.1 ms with atomics and the original patterns. |
| Buckets for primes above 52,416 | 78.5 ms alone and 84.2 ms with expanded patterns and SIMD8 for one block. The padded producer carries exact positions across eight tiles. Its dispatch and list traffic outweighed the work it saved in the faster composition. |
| Slot recurrence through 80,000 | 56.2 ms versus 55.1 ms for the same one-block run with the recurrence through 4,093. |
| Expanded bitmap of 1,146,600 integers, 128 lanes and packed first phase | 422.3 ms sieve time on 8 billion and 1,036.0 ms total. |
| Packed first phase alone or transposed pattern planes alone at 573,300 | 60.7 and 56.3 ms for one block. |
| Transposed pattern planes, packed phase and unrolled mark loop | 457.0 ms sieve time on 8 billion. Unrolling alone gave 485.8 ms. |
| Double-sized sieve window | 472.5 ms sieve time and 1,061.0 ms wall on 8 billion despite 55 fewer sends. |
| Local cutoffs 20,000 / 32,000 / 52,000 with the expanded sieve | 553.0 / 449.4 / 494.6 ms combined sieve time on 8 billion, compared with 410.1 ms at 80,000 in the same sweep. |

Three interleaved runs per release worker measured **633.350 → 428.128 ms median sieve time** and **1,240.304 → 1,038.459 ms median wall time**. The requested rate increased from **6.450 to 7.704 G integers/s**. The walk stayed near 381 ms. All six runs produced the same 1,220 gap, 20,483,798 tests and 8,786,016 jumps. The longest event in the final runs was 6.945 ms. The final sieve times were 508.126, 425.705 and 428.128 ms. The target of half the reference sieve time would require another 111.5 ms from the final median. Phase sharing and the sparse buckets added little after composition. More local memory, a longer dispatch and moving the large-prime range to global memory did not establish the needed gain. This is a result for the tested constructions on this device.

The final CPU worker passed 21 exact fixtures per radix, the CUDA parity fixture and 1,120 residue comparisons across all 16 banks. The cutoffs 47, 256, 257 and 80,000 produced identical bitmaps, pairs and walk counters on the 4,097-integer CPU fixture. Iris Xe reproduced 257 ordered gaps and all walk counters on ten clipped ranges. Its cutoff switch at 256 and 257 reproduced 23 ordered gaps, 12,526 tests and 4,405 jumps on the same range. The 8.15-billion run with two descriptors matched the control's 1,220 gap, 21,443,641 tests and 9,117,665 jumps. It completed one prefetched prefix. Direct Clang syntax checking covered the C++ worker and both the Iris Xe and AMD OpenCL configurations. The external checker redirects its output outside the permitted worktree paths.

Offline Clang 22.1.8 produced identical instruction bodies for Euler, both sieve kernels and both walk kernels on the six Radeon targets. The local and global sieve counts before and after are 373/125 on RDNA 2, 423/153 on RDNA 3 and 479/162 on RDNA 4. The Radeon runtime requests 16 KiB of dynamic LDS for the local sieve against the shared 64 KiB limit per work-group. The SOL-46 model of the six Radeon cards remains the applicable calculation. Runtime timing on Radeon requires a measurement on each card. [RDNA 2 ISA](https://gpuopen.com/download/rdna2-shader-instruction-set-architecture.pdf#page=17) · [RDNA 3 ISA](https://gpuopen.com/download/rdna3-shader-instruction-set-architecture-feb-2023.pdf#page=28) · [RDNA 4 ISA](https://gpuopen.com/download/rdna4-instruction-set-architecture.pdf#page=30) · [OpenCL local-memory query](https://registry.khronos.org/OpenCL/specs/unified/html/OpenCL_API.html#clGetKernelWorkGroupInfo)

The probe and the lane replay can be run separately.

```sh
python -B tests/test_opencl_profile.py --iris-xe --sieve-bands --max-groups 384
python -B tests/opencl_sol47_replay.py
```

## Discrete-card schedule, measured on an RTX 3090

All cards other than Iris Xe now share one schedule. The sieve submits up to 2,048 tiles, the walk is always resumable with up to 2,048 groups and 512 candidate tests per dispatch, and the expanded sieve marks every prime through 80,000 in local tiles by groups of 256 lanes. Their marks step through bitmap slots directly instead of converting each multiple. The measured time still bounds each dispatch, with a 12 ms target.

The former limits left the card idle. A walk group owned a whole slice, so one group alone exceeded the 24 ms target in the 16- to 64-block profiles and the batch never grew. The sieve sent 128 tiles, about 1 ms of work.

The measurements used the OpenCL driver 610.88 at 1,500/5,001 MHz, threshold 976 and 64-block descriptors. The first two rows cover 257,698,037,760 integers, with the same 647,682,081 tests, 280,094,722 jumps and two gaps in every sieve variant.

| Schedule | Sieve | Walk | Worker wall time | Longest dispatch |
|---|---:|---:|---:|---:|
| Wide dispatches, local cutoff 20,000, 64 lanes | 3,404.9 ms | 468.2 ms | 4,500.0 ms | 11.5 ms |
| Expanded sieve through 80,000, 128 lanes | 968.7 ms | 468.1 ms | 1,926.8 ms | 11.5 ms |
| Direct slots, 256 lanes, 257,698,037,760 integers | | | 1,652.5 ms | 11.5 ms |
| Expanded sieve, 128 lanes, 1,500,000,000,000 integers | 5,637.7 ms | 2,518.7 ms | 8,912.4 ms | 11.5 ms |
| Direct slots, 256 lanes, 1,500,000,000,000 integers | 3,966.6 ms | 2,519.3 ms | 7,240.2 ms | 11.5 ms |
| The same with a double tile, 9,953,586,708,480 integers | 26,296.6 ms | 16,442.3 ms | 45,342.7 ms | 11.5 ms |

The former schedule needed 35 seconds for 64,424,509,440 integers. The last row is 219.5 billion integers per second, or 19.0 minutes for a 250-trillion-integer ticket, and it reproduced all 36 reference gaps of that range. A tile of 1,146,600 integers saved nothing on 1,500 billion integers (7,237.6 ms), so the tile keeps its 16 KiB. With 64 lanes the same work took 11,337.1 ms. With the cutoff at 20,000 the worker matched all 37 reference gaps in the 8- and 64-block profiles. Direct slots change nothing measurable on Iris Xe, which therefore shares them. No Radeon, Arc or Pascal card has run this schedule.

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

The arithmetic oracle checked 7,000 squares and 1,400 Euler–Jacobi evaluations over 700 moduli in both radices. The Python oracle passed 21 worker fixtures per radix. The C++ worker passed Clang syntax checking with warnings treated as errors, and both OpenCL radices plus the Iris Xe variant passed offline syntax checking. The external `verif.sh` redirects output to `/tmp`, which maps into AppData on this machine. The checks used the standalone target and direct compiler invocations inside the permitted worktree.

On the authorized Iris Xe, `tests/test_opencl_device.py` stages two small cases before comparing ten complete ordered gap lists against the CPU. The SOL-41 release build matched 257 gaps over those ten 1,048,576-integer ranges. `--known-gap` adds the full physical sieve for a 4,097-integer request containing the gap of 1,220. A separate range exercises the resumed tail and matches 23 ordered gaps and both walk counters. The harness stops the series after a reported 50 ms event or a process timeout, and pauses for two seconds after each GPU process. Its optional `--cache-dir` points the Intel compiler cache at an existing worktree directory. [Device parity test](../../../tests/test_opencl_device.py) · [Intel compiler cache](https://github.com/intel/compute-runtime/blob/master/programmers-guide/COMPILER_CACHE.md)

SOL-44 passed the 21 CPU fixtures per radix, the arithmetic oracle and the CUDA parity fixtures. With `--known-gap`, the Iris Xe parity suite matched the CPU in both its default mode and with `--walk-parts` forced. The ten full-size cases contained 257 gaps in each mode. The known-gap and resumed-tail fixtures passed in each mode. The respective peak dispatches were 9.823 and 4.230 ms.

`tests/test_opencl_dispatch.py` runs the real 1-to-256-group sweep. Add `--steady` for the separate 8-billion range and `--raw` for per-dispatch groups, lanes, duration, idle interval and test counts. The worker's `--count-bitmap` adds candidate bitmap load counts. `--guard-dispatch` checks a completed event against 50 ms and stops new submissions after a breach. A queued command can already be in flight when the guard detects it. [Dispatch test](../../../tests/test_opencl_dispatch.py)

Replay the square compilation offline with Clang 22.1.8. Vary `gfx1030`, `gfx1100`, `gfx1201` and `PGN_RADIX=24` or `32` to reproduce the comparison.

```sh
clang --target=amdgcn-amd-amdhsa -mcpu=gfx1030 -nogpulib -x cl -cl-std=CL1.2 -Xclang -finclude-default-header -DPGN_RADIX=24 -O3 -S tests/opencl_square_probe.cl -o -
```

On an authorized target board, the benchmark below prints timings and the canonical `GAP` pairs. Set the two audit geometry flags to the CUDA reference configuration. Sweep the physical sieve split with `--sieve-local-limit` on the same interval and compare total time. SOL-41 adds Iris Xe hardware measurements. The Radeon and Arc rows still require target-card measurements. [OpenCL profiling semantics](https://registry.khronos.org/OpenCL/specs/unified/html/OpenCL_API.html)

```sh
tests/opencl_build/prime-gap-worker-opencl --device "AMD Radeon RX 7900 XTX" --audit-sm 82 --descriptor-blocks 64 --range 150034613206400186773 2006550000 --gap-min 960 --time
```
