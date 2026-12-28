#include "../src/engine/prime_gap_opencl/kernels.cl"

__kernel void pgn_square_probe(__global const uint *input, __global uint *output) {
    const uint id = (uint)get_global_id(0);
    const __global uint *row = input + 7u * id;
    const PgnNumber a = pgn_radix_number(pgn_number(row[0], row[1], row[2]));
    const PgnNumber n = pgn_radix_number(pgn_number(row[3], row[4], row[5]));
    const PgnNumber square = pgn_square(a, n, row[6]);
    for (uint i = 0; i < 3; ++i)
        output[3u * id + i] = square.word[i];
}
