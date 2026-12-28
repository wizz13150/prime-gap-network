#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>

// Host parsing support for candidate_walk.cuh. The device sieve is not run.
#define __host__
#define __device__
#define __global__ [[maybe_unused]]
#define __constant__
#define __shared__
#define __forceinline__ inline

struct CudaIndex { unsigned x, y; };
inline CudaIndex blockIdx{}, threadIdx{}, blockDim{}, gridDim{};

inline uint64_t __umul64hi(uint64_t a, uint64_t b) {
    return uint64_t((static_cast<unsigned __int128>(a) * b) >> 64);
}
inline int __ffsll(long long value) { return __builtin_ffsll(value); }
inline int __clzll(long long value) { return __builtin_clzll(static_cast<unsigned long long>(value)); }
inline unsigned __popc(unsigned value) { return unsigned(__builtin_popcount(value)); }

template <typename T> inline T atomicAdd(T *target, T value) {
    const T previous = *target;
    *target += value;
    return previous;
}

template <typename T> inline void atomicOr(T *target, T value) { *target |= value; }
template <typename T> inline T __ldg(const T *source) { return *source; }

[[noreturn]] inline void __trap() { std::abort(); }
[[noreturn]] inline void __syncthreads() { std::abort(); }
[[noreturn]] inline void __syncwarp(unsigned) { std::abort(); }
[[noreturn]] inline unsigned __ballot_sync(unsigned, bool) { std::abort(); }
[[noreturn]] inline unsigned __shfl_sync(unsigned, unsigned, int, int = 32) { std::abort(); }

using cudaError_t = int;
constexpr cudaError_t cudaSuccess = 0;
constexpr int cudaMemcpyHostToDevice = 1;

[[noreturn]] inline cudaError_t cudaMalloc(uint32_t **, std::size_t) { std::abort(); }
[[noreturn]] inline cudaError_t cudaMemcpy(void *, const void *, std::size_t, int) { std::abort(); }
template <typename T>
[[noreturn]] inline cudaError_t cudaMemcpyToSymbol(const T &, const void *, std::size_t) {
    std::abort();
}
