"""Compile assembly without an OpenCL driver and count each AMD kernel body."""

import argparse
from collections import Counter
from pathlib import Path
import re
import subprocess


ROOT = Path(__file__).resolve().parents[1]
KERNELS = 'src/engine/prime_gap_opencl/kernels.cl'
PROBES = 'tests/opencl_profile.cl'
SHIM = r'''
// Match the worker's one-dimensional launches with no global ID offset.
#define get_local_id(dim) ((size_t)__builtin_amdgcn_workitem_id_x())
#define get_group_id(dim) ((size_t)__builtin_amdgcn_workgroup_id_x())
#define get_local_size(dim) ((size_t)64)
#define get_global_id(dim) (get_group_id(dim) * get_local_size(dim) + get_local_id(dim))
#define clz(value) ((uint)__builtin_clzg(value, 32))
#define min(a, b) __builtin_elementwise_min(a, b)
#define mul_hi(a, b) ((uint)(((ulong)(a) * (ulong)(b)) >> 32u))
#define atomic_or(a, b) __atomic_fetch_or(a, b, __ATOMIC_RELAXED)
#define atomic_add(a, b) __atomic_fetch_add(a, b, __ATOMIC_RELAXED)
#define atomic_inc(a) atomic_add(a, 1u)
#define atomic_dec(a) __atomic_fetch_sub(a, 1u, __ATOMIC_RELAXED)
#define atomic_max(a, b) __atomic_fetch_max(a, b, __ATOMIC_RELAXED)
#define barrier(flags) do { \
    __builtin_amdgcn_fence(__ATOMIC_RELEASE, "workgroup"); \
    __builtin_amdgcn_s_barrier(); \
    __builtin_amdgcn_fence(__ATOMIC_ACQUIRE, "workgroup"); \
} while (0)
'''
KERNEL_NAMES = ('probe_euler', 'pgn_sieve', 'pgn_large', 'pgn_walk', 'pgn_walk_tail')
FULL_MULTIPLY = {'v_mul_lo_u32', 'v_mul_hi_u32', 'v_mul_hi_i32', 'v_mad_u64_u32',
                 'v_mad_i64_i32', 'v_mad_co_u64_u32', 'v_mad_co_i64_i32'}
NARROW_MULTIPLY = {'v_mul_u32_u24', 'v_mul_hi_u32_u24', 'v_mad_u32_u24',
                   'v_mul_i32_i24', 'v_mul_hi_i32_i24', 'v_mad_i32_i24'}
INSTRUCTION = re.compile(r'^\s+([a-z][a-z0-9_]+)\b')
BLOCK = re.compile(r'^(\.LBB\d+_\d+):|^; %bb\.(\d+):')


def get_source(revision):
    def read(path):
        if revision:
            return subprocess.check_output(['git', 'show', f'{revision}:{path}'], cwd=ROOT, text=True)
        return (ROOT / path).read_text(encoding='utf-8')

    kernels, probes = read(KERNELS), read(PROBES)
    return SHIM + '\n' + kernels + '\n' + probes.partition('\n')[2]


def compile_source(clang, chip, radix, source):
    result = subprocess.run(
        [clang, '--target=amdgcn-amd-amdhsa', f'-mcpu={chip}', '-mno-wavefrontsize64',
         '-nogpulib', '-x', 'cl', '-cl-std=CL1.2', f'-DPGN_RADIX={radix}', '-O3',
         '-S', '-o', '-', '-'], input=source, cwd=ROOT, text=True,
        stdout=subprocess.PIPE, timeout=30, check=True,
    )
    return result.stdout


def kernel_body(assembly, name):
    body = assembly.partition(f'\n{name}:')[2].partition('\n.Lfunc_end')[0]
    if not body:
        raise ValueError(f'Missing kernel: {name}')
    return body.splitlines()


def count_instructions(lines):
    instructions = Counter()
    for line in lines:
        match = INSTRUCTION.match(line)
        if match:
            opcode = re.sub(r'_e(32|64)$', '', match[1])
            instructions[opcode] += 1
    vector = sum(n for op, n in instructions.items() if op.startswith('v_'))
    full_mul = sum(instructions[op] for op in FULL_MULTIPLY)
    narrow_mul = sum(instructions[op] for op in NARROW_MULTIPLY)
    scalar = sum(n for op, n in instructions.items() if op.startswith('s_'))
    memory = sum(n for op, n in instructions.items() if op.startswith(
        ('ds_', 'flat_', 'global_', 'buffer_', 'scratch_')))
    calls = sum(n for op, n in instructions.items() if op.startswith(('s_call', 's_swappc')))
    return sum(instructions.values()), vector, full_mul, narrow_mul, scalar, memory, calls


def blocks(lines):
    name = None
    body = []
    for line in lines:
        match = BLOCK.match(line)
        if match:
            if name is not None:
                yield name, body
            name = match[1] or f'bb.{match[2]}'
            body = []
        body.append(line)
    if name is not None:
        yield name, body


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--clang', default='clang')
    parser.add_argument('--revision', help='Read the kernels and probe from this Git revision')
    parser.add_argument('--radix', type=int, choices=(24, 32), default=24)
    view = parser.add_mutually_exclusive_group()
    view.add_argument('--assembly', action='store_true', help='Print assembly instead of counts')
    view.add_argument('--blocks', choices=KERNEL_NAMES, action='append',
                      help='Count a kernel one basic block at a time (repeatable)')
    parser.add_argument('chips', nargs='+')
    args = parser.parse_args()
    source = get_source(args.revision)
    if not args.assembly:
        header = 'chip,kernel,block' if args.blocks else 'chip,kernel'
        print(f'{header},total,valu,wide_mul,narrow_mul,salu_or_smem,vmem_or_lds,calls')
    for chip in args.chips:
        assembly = compile_source(args.clang, chip, args.radix, source)
        if args.assembly:
            print(assembly)
        elif args.blocks:
            for kernel in args.blocks:
                for name, body in blocks(kernel_body(assembly, kernel)):
                    print(chip, kernel, name, *count_instructions(body), sep=',')
        else:
            for name in KERNEL_NAMES:
                print(chip, name, *count_instructions(kernel_body(assembly, name)), sep=',')


if __name__ == '__main__':
    main()
