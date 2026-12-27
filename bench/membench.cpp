// VRAM benchmark for GDDR6 timing A/B. Headless (ROCm HIP).
//   lat   : single pointer chase over a full random cycle (ns per hop)
//   rnd   : massively parallel random 64-byte reads (G reads/s) - limited by row activates
//   wr    : massively parallel random 4-byte writes (G writes/s)
//   read  : sequential read bandwidth (GB/s)
//   copy  : device-to-device copy bandwidth (GB/s)
//   verify: pattern write + read back, counts wrong words
// usage: membench <test|all> [reps] [MiB]     prints: "<test> <value>" per rep
#include <hip/hip_runtime.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <random>
#include <vector>
#define CK(x) do { hipError_t e = (x); if (e != hipSuccess) { fprintf(stderr, "%s: %s\n", #x, hipGetErrorString(e)); exit(1); } } while (0)
using u32 = uint32_t; using u64 = uint64_t;

__global__ void k_chase(const u32 *p, u32 hops, u32 start, u32 *out) {
  u32 i = start;
  for (u32 h = 0; h < hops; h++) i = p[(size_t)i * 32];      // one element per 128 bytes
  *out = i;
}
__global__ void k_rnd(const u32 *p, u32 mask, u32 n, u32 seed, u32 *out) {
  u32 x = (blockIdx.x * blockDim.x + threadIdx.x) * 2654435761u ^ seed, s = 0;
  x |= 1;
  for (u32 i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; s += p[(size_t)(x & mask) * 16]; }
  if (s == 0x12345678) *out = s;
}
__global__ void k_wr(u32 *p, u32 mask, u32 n, u32 seed) {
  u32 x = (blockIdx.x * blockDim.x + threadIdx.x) * 2654435761u ^ seed; x |= 1;
  for (u32 i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; p[(size_t)(x & mask) * 16] = x; }
}
__global__ void k_read(const uint4 *p, size_t n, u32 *out) {
  u32 s = 0; size_t st = (size_t)gridDim.x * blockDim.x;
  for (size_t i = blockIdx.x * blockDim.x + threadIdx.x; i < n; i += st) { uint4 v = p[i]; s ^= v.x ^ v.y ^ v.z ^ v.w; }
  if (s == 0x12345678) *out = s;
}
static __device__ __host__ inline u32 pat(size_t i, u32 k) { u32 x = (u32)i * 2654435761u + k; x ^= x >> 15; x *= 0x85ebca6bu; return x ^ x >> 13; }
__global__ void k_fill(u32 *p, size_t n, u32 k) {
  size_t st = (size_t)gridDim.x * blockDim.x;
  for (size_t i = blockIdx.x * blockDim.x + threadIdx.x; i < n; i += st) p[i] = pat(i, k);
}
__global__ void k_check(const u32 *p, size_t n, u32 k, u32 *err) {
  size_t st = (size_t)gridDim.x * blockDim.x; u32 e = 0;
  for (size_t i = blockIdx.x * blockDim.x + threadIdx.x; i < n; i += st) e += p[i] != pat(i, k);
  if (e) atomicAdd(err, e);
}
template <class F> static double secs(F f) {
  auto a = std::chrono::steady_clock::now(); f(); CK(hipDeviceSynchronize());
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count();
}
int main(int c, char **v) {
  const char *t = c > 1 ? v[1] : "all"; int reps = c > 2 ? atoi(v[2]) : 5; size_t mib = c > 3 ? atoi(v[3]) : 2048;
  bool all = !strcmp(t, "all"); auto want = [&](const char *n) { return all || !strcmp(t, n); };
  size_t bytes = mib << 20; u32 *buf, *out;
  CK(hipMalloc(&buf, bytes)); CK(hipMalloc(&out, 4096)); CK(hipMemset(out, 0, 4096)); CK(hipMemset(buf, 0, bytes));
  const dim3 G(256), B(256);
  if (want("lat")) {
    u32 n = bytes / 128; std::vector<u32> perm(n), h((size_t)n * 32, 0); std::iota(perm.begin(), perm.end(), 0u);
    std::mt19937_64 r(1); for (u32 i = n - 1; i > 0; i--) std::swap(perm[i], perm[r() % i]);   // Sattolo: one cycle
    for (u32 i = 0; i < n; i++) h[(size_t)i * 32] = perm[i];
    CK(hipMemcpy(buf, h.data(), bytes, hipMemcpyHostToDevice));
    const u32 hops = 1u << 20; secs([&] { k_chase<<<1, 1>>>(buf, hops, 0, out); });
    for (int i = 0; i < reps; i++) { u32 s = r() % n; printf("lat %.3f\n", secs([&] { k_chase<<<1, 1>>>(buf, hops, s, out); }) * 1e9 / hops); }
  }
  if (want("rnd")) {
    u32 mask = (u32)(bytes / 64) - 1, n = 20000; secs([&] { k_rnd<<<G, B>>>(buf, mask, n, 7, out); });
    for (int i = 0; i < reps; i++) printf("rnd %.5f\n", 65536.0 * n / secs([&] { k_rnd<<<G, B>>>(buf, mask, n, 99 + i, out); }) / 1e9);
  }
  if (want("wr")) {
    u32 mask = (u32)(bytes / 64) - 1, n = 10000; secs([&] { k_wr<<<G, B>>>(buf, mask, n, 7); });
    for (int i = 0; i < reps; i++) printf("wr %.5f\n", 65536.0 * n / secs([&] { k_wr<<<G, B>>>(buf, mask, n, 99 + i); }) / 1e9);
  }
  if (want("read")) {
    size_t n = bytes / 16; const int k = 40; auto f = [&] { for (int j = 0; j < k; j++) k_read<<<dim3(1024), B>>>((uint4 *)buf, n, out); }; secs(f);
    for (int i = 0; i < reps; i++) printf("read %.3f\n", (double)bytes * k / secs(f) / 1e9);
  }
  if (want("copy")) {
    size_t h = bytes / 2; const int k = 40; auto f = [&] { for (int j = 0; j < k; j++) CK(hipMemcpyDtoDAsync((hipDeviceptr_t)((char *)buf + h), (hipDeviceptr_t)buf, h, 0)); }; secs(f);
    for (int i = 0; i < reps; i++) printf("copy %.3f\n", 2.0 * h * k / secs(f) / 1e9);
  }
  if (want("verify")) for (int i = 0; i < reps; i++) {
    CK(hipMemset(out, 0, 4)); k_fill<<<dim3(1024), B>>>(buf, bytes / 4, i * 77 + 1); CK(hipDeviceSynchronize());
    for (int j = 0; j < 8; j++) k_check<<<dim3(1024), B>>>(buf, bytes / 4, i * 77 + 1, out);
    u32 e; CK(hipMemcpy(&e, out, 4, hipMemcpyDeviceToHost)); printf("verify %u\n", e);
  }
  fflush(stdout); return 0;
}
