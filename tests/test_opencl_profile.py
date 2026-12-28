"""Profile isolated OpenCL operations on the authorized Intel test GPU."""

import argparse
from bisect import bisect_left
import ctypes as cl
from math import gcd, prod
import os
import random
from statistics import mean, median
import subprocess
import time
from pathlib import Path

from opencl_frequency import FrequencySampler, active_node_deltas


def sieve_inputs():
    composites = bytearray(80_001)
    primes = []
    for p in range(2, len(composites)):
        if composites[p]:
            continue
        if p > 47:
            primes.append(p)
        for n in range(p * p, len(composites), p):
            composites[n] = 1

    wheel = [n for n in range(210) if gcd(n, 210) == 1]
    ranks = {n: i for i, n in enumerate(wheel)}
    patterns = []
    for members in ((11, 13, 17), (19, 23), (29, 31), (37, 41), (43, 47)):
        period = prod(members)
        words = [0] * (3 * period)
        for p in members:
            for block in range(0, 420 * period // p, 210):
                for residue in wheel:
                    cycle, tail = divmod((block + residue) * p, 210)
                    word, bit = divmod(48 * cycle + ranks[tail], 32)
                    words[word] |= 1 << bit
        patterns.extend(words)
    return primes, patterns


def profile(radix, max_groups, iris_xe, frequency, pieces, sieve_bands=False):
    os.environ['NEO_CACHE_PERSISTENT'] = '0'
    handle, uint, size = cl.c_void_p, cl.c_uint, cl.c_size_t
    u64, pointer = cl.c_uint64, cl.byref
    library = cl.WinDLL(str(Path(os.environ['SystemRoot']) / 'System32/OpenCL.dll'))

    def api(name, *types):
        function = getattr(library, name)
        function.argtypes = types
        function.restype = cl.c_int

        def call(*args, optional=False):
            code = function(*args)
            if code and not optional:
                raise RuntimeError(f'{name} failed ({code})')
            return code == 0

        return call

    def create(name, *types):
        function = getattr(library, name)
        function.argtypes = (*types, handle)
        function.restype = handle

        def call(*args):
            status = cl.c_int()
            result = function(*args, pointer(status))
            if status.value or not result:
                raise RuntimeError(f'{name} failed ({status.value})')
            return result

        return call

    def ids(name, types, args):
        get = api(name, *types, uint, handle, handle)
        length = uint()
        if not get(*args, 0, None, pointer(length), optional=True):
            return []
        values = (handle * length.value)()
        get(*args, len(values), values, None)
        return values

    info = api('clGetDeviceInfo', handle, uint, size, handle, handle)
    def device_info(device, key, output):
        info(device, key, cl.sizeof(output), pointer(output), None)
        return output.value

    devices = [d for p in ids('clGetPlatformIDs', (), ())
               for d in ids('clGetDeviceIDs', (handle, u64), (p, 4))]
    selected = [d for d in devices if b'Iris(R) Xe Graphics' in
                device_info(d, 0x102B, cl.create_string_buffer(1024))]
    if len(selected) != 1:
        raise RuntimeError('Expected exactly one Intel Iris Xe Graphics GPU')
    device = handle(selected[0])
    print('GPU:', device_info(device, 0x102B, cl.create_string_buffer(1024)).decode(),
          'driver:', device_info(device, 0x102D, cl.create_string_buffer(1024)).decode(),
          'compute units:', device_info(device, 0x1002, uint()),
          'configured max MHz:', device_info(device, 0x100C, uint()), flush=True)
    context = create('clCreateContext', handle, uint, handle, handle, handle)(
        None, 1, pointer(device), None, None)
    queue = create('clCreateCommandQueue', handle, handle, u64)(context, device, 2)

    here = Path(__file__).resolve().parent
    if sieve_bands:
        baseline = subprocess.check_output(
            ['git', 'show', 'a68dd85f:src/engine/prime_gap_opencl/kernels.cl'], cwd=here.parent,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        source = baseline.split(b'#undef PGN_PHASE', 1)[0] + (
            here / 'opencl_sol47_probe.cl').read_bytes()
    else:
        source = (here.parent / 'src/engine/prime_gap_opencl/kernels.cl').read_bytes() + b'\n' + (
            here / 'opencl_profile.cl').read_bytes().split(b'\n', 1)[1]
    text = cl.c_char_p(source)
    program = create('clCreateProgramWithSource', handle, uint, handle, handle)(
        context, 1, pointer(text), None)
    options = f'-cl-std=CL1.2 -DPGN_RADIX={radix}'
    if iris_xe:
        options += ' -DPGN_IRIS_XE=1'
    if sieve_bands or (pieces and iris_xe):
        options += ' -DPGN_TILE_DIVISOR=5'
    if pieces and iris_xe:
        options += ' -DPGN_PIECES=1'
    try:
        api('clBuildProgram', handle, uint, handle, cl.c_char_p, handle, handle)(
            program, 1, pointer(device), options.encode(), None, None)
    except RuntimeError:
        log = cl.create_string_buffer(32768)
        api('clGetProgramBuildInfo', handle, handle, uint, size, handle, handle)(
            program, device, 0x1183, cl.sizeof(log), log, None)
        print(log.value.decode(errors='replace'), flush=True)
        raise

    make_buffer = create('clCreateBuffer', handle, u64, size, handle)
    make_kernel = create('clCreateKernel', handle, cl.c_char_p)
    set_arg = api('clSetKernelArg', handle, uint, size, handle)
    enqueue = api('clEnqueueNDRangeKernel', handle, handle, uint, handle, handle, handle,
                  uint, handle, handle)
    wait = api('clWaitForEvents', uint, handle)
    event_info = api('clGetEventProfilingInfo', handle, uint, size, handle, handle)
    release_event = api('clReleaseEvent', handle)
    work_info = api('clGetKernelWorkGroupInfo', handle, handle, uint, size, handle, handle)
    subgroup_info = api('clGetKernelSubGroupInfo', handle, handle, uint, size, handle,
                        size, handle, handle)
    local = size(32)

    def dispatch(kernel, groups):
        if frequency and frequency.driver_error:
            raise RuntimeError(frequency.diagnostic)
        global_size = size(groups * local.value)
        event = handle()
        enqueue(queue, kernel, 1, None, pointer(global_size), pointer(local), 0, None, pointer(event))
        wait(1, pointer(event))
        start, end = u64(), u64()
        for key, stamp in ((0x1282, start), (0x1283, end)):
            event_info(event, key, cl.sizeof(stamp), pointer(stamp), None)
        release_event(event)
        ms = (end.value - start.value) / 1e6
        if not 0 <= ms < 50:
            raise RuntimeError(f'Probe exceeded its dispatch budget ({ms:.3f} ms)')
        return ms

    def report(kernel, name, work_group=32):
        width, scratch, requested = size(), u64(), size(work_group)
        subgroup_info(kernel, device, 0x2033, cl.sizeof(requested), pointer(requested),
                      cl.sizeof(width), pointer(width), None, optional=True)
        spills = work_info(kernel, device, 0x4109, cl.sizeof(scratch), pointer(scratch),
                           None, optional=True)
        print(f'{name}: SIMD {width.value or "unknown"}, spill bytes '
              f'{scratch.value if spills else "unknown"}', flush=True)

    tile_words = 819 if iris_xe else 4095
    output_words = max_groups * (tile_words if pieces or sieve_bands else local.value)
    output = handle(make_buffer(context, 1, 4 * output_words, None))
    primes = [n for n in range(53, 2000) if all(n % d for d in range(2, int(n ** 0.5) + 1))][:256]

    def input_buffer(values, flags=4):
        return handle(make_buffer(context, flags | 32, cl.sizeof(values), values))

    if sieve_bands:
        primes, patterns = sieve_inputs()
        rows = (uint * (3 * len(primes)))(*(a for p in primes for a in
                                          (p, (1 << 32) // p, pow(p, -1, 210))))
        prime_buffer = input_buffer(rows)
        pattern_buffer = input_buffer((uint * len(patterns))(*patterns))
        roots = handle(make_buffer(context, 1, 4 * max_groups * local.value, None))
        origin = 150034613206400186773 // 420 * 420
        words = [uint((origin >> shift) & 0xFFFFFFFF) for shift in (0, 32, 64)]
        tile_bytes = tile_words * cl.sizeof(uint)
        original = make_kernel(program, b'pgn_sieve')
        bands = make_kernel(program, b'probe_sieve_band')
        report(original, 'production local sieve')
        report(bands, 'instrumented bands')

        def bind(kernel, values):
            for index, value in enumerate(values):
                set_arg(kernel, index, tile_bytes if value is None else cl.sizeof(value),
                        None if value is None else pointer(value))

        bounds = (53, 256, 4096, 20000, 80001)
        cases = [('pattern+store', 0, 0, 1, 0), ('pattern+store+16barriers', 0, 0, 1, 16)]
        for low, high in zip(bounds, bounds[1:]):
            begin, end = bisect_left(primes, low), bisect_left(primes, high)
            cases.extend((f'{low}-{high - 1}:{mode}', begin, end, mark, 0)
                         for mark, mode in enumerate(('roots', 'roots+marks')))
        cases.append(('all:production', 0, len(primes), 1, 0))
        sizes = sorted({min(n, max_groups) for n in (1, 16, 96, max_groups)})
        for name, begin, end, mark, extra in cases:
            kernel = original if name == 'all:production' else bands
            for index, groups in enumerate(sizes):
                if kernel == original:
                    bind(kernel, [*words, uint(groups * 114660), prime_buffer, uint(end),
                                  pattern_buffer, output, u64(0), None])
                else:
                    bind(kernel, [output, *words, prime_buffer, pattern_buffer, uint(begin),
                                  uint(end), uint(mark), uint(extra), roots, None])
                dispatch(kernel, groups)
                samples = [dispatch(kernel, groups) for _ in range(5)]
                print(f'{name} groups={groups} mean_us_per_tile={mean(samples) * 1000 / groups:.5f} '
                      f'median_us_per_tile={median(samples) * 1000 / groups:.5f} '
                      f'gpu_ms={sum(samples):.5f} max_ms={max(samples):.5f}', flush=True)
                if index + 1 < len(sizes) and max(samples) * sizes[index + 1] / groups >= 35:
                    break
        for kernel in (original, bands):
            api('clReleaseKernel', handle)(kernel)
        for memory in (output, prime_buffer, pattern_buffer, roots):
            api('clReleaseMemObject', handle)(memory)
        api('clReleaseProgram', handle)(program)
        api('clReleaseCommandQueue', handle)(queue)
        api('clReleaseContext', handle)(context)
        return

    counts = None
    if pieces:
        rows = (uint * (3 * len(primes)))(*(a for p in primes for a in
                                          (p, (1 << 32) // p, pow(p, -1, 210))))
        bits = random.Random(46)
        patterns = input_buffer((uint * 21915)(*(bits.getrandbits(32) for _ in range(21915))))
        cases = [('square', 64, []), ('euler', 16, []), ('seed', 32, []), ('shift', 64, []),
                 ('finish:0', 64, [uint(0)]), ('finish:1', 64, [uint(1)]),
                 ('first_mark', 64, [input_buffer(rows)]),
                 ('sieve_io:0', 1, [uint(0), patterns, None]),
                 ('sieve_io:1', 1, [uint(1), patterns, None])]
    else:
        prime_rows = (uint * (2 * len(primes)))(*(a for p in primes for a in (p, (1 << 32) // p)))
        bits = random.Random(41)
        bitmap = (uint * 65536)(*(bits.getrandbits(32) | bits.getrandbits(32) |
                                  bits.getrandbits(32) for _ in range(65536)))
        counts = input_buffer((uint * 2)(), 1)
        cases = [('square', 64, []), ('euler', 2, []), ('roots', 64, [input_buffer(prime_rows)]),
                 *[(f'atomics:{mode}', 128, [uint(mode), None]) for mode in range(3)],
                 ('bitmap', 64, [input_buffer(bitmap)]), ('residency', 384, [counts, None])]
    for name in ('pgn_sieve', 'pgn_large', 'pgn_walk', 'pgn_walk_tail'):
        kernel = make_kernel(program, name.encode())
        report(kernel, name, 1 if name == 'pgn_walk_tail' else local.value)
        api('clReleaseKernel', handle)(kernel)
    before = frequency.process_node_times() if frequency and frequency.engine_kind is None else None
    begin = time.perf_counter()
    for name, rounds, extra in cases:
        kernel = make_kernel(program, ('probe_' + name.split(':')[0]).encode())
        for i, value in enumerate([output, uint(rounds), *extra]):
            local_bytes = 16384 if name == 'residency' else 2048
            if name.startswith('sieve_io:'):
                local_bytes = tile_words * cl.sizeof(uint)
            set_arg(kernel, i, local_bytes if value is None else cl.sizeof(value),
                    None if value is None else pointer(value))
        report(kernel, name)
        for groups in sorted({min(n, max_groups) for n in (1, 16, 96, max_groups)}):
            ms = dispatch(kernel, groups)
            items = tile_words if name.startswith('sieve_io:') else local.value
            print(f'{name} groups={groups} ops={groups * items * rounds} ms={ms:.6f}', flush=True)
            if ms * 16 >= 35:
                break
        if name == 'euler' and frequency and frequency.engine_kind is not None:
            load = uint(8)
            set_arg(kernel, 1, cl.sizeof(load), pointer(load))
            clock_start = time.perf_counter()
            longest = max(dispatch(kernel, groups) for _ in range(32))
            print(f'Sustained Euler dispatches: max {longest:.3f} ms, '
                  f'actual MHz {frequency.summary(clock_start, time.perf_counter())}', flush=True)
        api('clReleaseKernel', handle)(kernel)
    if counts:
        peak = (uint * 2)()
        api('clEnqueueReadBuffer', handle, handle, uint, size, size, handle, uint, handle, handle)(
            queue, counts, 1, 0, cl.sizeof(peak), peak, 0, None, None)
        print(f'Observed overlapping groups in the 16 KiB instrumented probe: {peak[1]}', flush=True)
    if frequency:
        print('Actual MHz near dispatches:', frequency.summary(begin, time.perf_counter())
              or frequency.diagnostic or 'no samples during dispatches', flush=True)
        print('Frequency engine:', frequency.engine_kind, frequency.engine_ordinal,
              frequency.node_diagnostic, flush=True)
        if frequency.engine_kind is None:
            print('WDDM activity:', active_node_deltas(before, frequency.process_node_times()),
                  frequency.process_diagnostic, flush=True)
    api('clReleaseMemObject', handle)(output)
    for allocation in {value.value for _, _, extra in cases for value in extra if isinstance(value, handle)}:
        api('clReleaseMemObject', handle)(handle(allocation))
    api('clReleaseProgram', handle)(program)
    api('clReleaseCommandQueue', handle)(queue)
    api('clReleaseContext', handle)(context)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--radix', type=int, choices=(24, 32), default=32)
    parser.add_argument('--max-groups', type=int, choices=(1, 16, 96, 384), default=1)
    parser.add_argument('--iris-xe', action='store_true', help='Build the production Iris Xe kernels')
    parser.add_argument('--frequency', action='store_true')
    parser.add_argument('--pieces', action='store_true', help='Measure arithmetic and first-mark components')
    parser.add_argument('--sieve-bands', action='store_true', help='Profile SOL-46 sieve bands on Iris Xe')
    parser.add_argument('--node', type=int, help='WDDM ordinal identified by process activity')
    args = parser.parse_args()
    if args.iris_xe and args.radix != 32:
        parser.error('The production Iris Xe kernels use radix 32')
    if args.sieve_bands and (not args.iris_xe or args.pieces or args.frequency):
        parser.error('--sieve-bands requires --iris-xe and runs without the other probes')
    if args.frequency:
        with FrequencySampler(engine_ordinal=args.node) as sampler:
            if sampler.driver_error:
                raise RuntimeError(sampler.diagnostic)
            profile(args.radix, args.max_groups, args.iris_xe, sampler, args.pieces)
        if sampler.driver_error:
            raise RuntimeError(sampler.diagnostic)
        print('Frequency status:', sampler.diagnostic or 'available', flush=True)
    else:
        profile(args.radix, args.max_groups, args.iris_xe, None, args.pieces, args.sieve_bands)
