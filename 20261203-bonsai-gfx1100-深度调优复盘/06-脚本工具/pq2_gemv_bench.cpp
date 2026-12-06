// 精确复制 mul_mat_vec_q<PQ2_0> 在 decode 时的访存模式，但只读不算。
// 目的：判定 467 GB/s 是「34 字节 AoS 布局本身的上限」还是「kernel 内部依赖造成的」。
//
// 真实模式（nwarps=2, vdr=1, qi=4, QK=128, block=34B）：
//   CTA = 64 线程 = 2 warps，一次处理 1 行
//   blocks_per_row = 5120/128 = 40
//   blocks_per_iter = vdr*nwarps*32/qi = 16
//   kbx  起始 = tid/4，步长 16
//   每线程读 block 内 (tid%4)*8 起的 8 字节
#include <hip/hip_runtime.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <chrono>

#define CK(x) do { hipError_t e = (x); if (e != hipSuccess) { \
    printf("HIP err %s @%d\n", hipGetErrorString(e), __LINE__); exit(1); } } while (0)

static constexpr int QK = 128;
static constexpr int BLK = 34;      // 2 字节 scale + 32 字节 codes

// AoS: 块内混排（现状）
__global__ void __launch_bounds__(64, 1)
gemv_aos(const unsigned char * __restrict__ w, int nblocks_row, int nrows,
         unsigned int * __restrict__ sink) {
    const int row = blockIdx.x;
    if (row >= nrows) return;
    const int tid = threadIdx.x;
    const unsigned char * base = w + (size_t) row * nblocks_row * BLK;

    unsigned int acc = 0;
    for (int kbx = tid >> 2; kbx < nblocks_row; kbx += 16) {
        const unsigned int * p = (const unsigned int *) (base + (size_t) kbx * BLK + (tid & 3) * 8);
        acc += p[0] ^ p[1];
    }
    // 每 16 个线程写一次，避免被整体优化掉
    if ((tid & 15) == 0 && acc == 0xdeadbeefu) sink[row] = acc;
}

// SoA: 所有块的 codes 连续（32B 对齐），scale 单独一段 —— 模拟重排后的布局
__global__ void __launch_bounds__(64, 1)
gemv_soa(const unsigned char * __restrict__ w, int nblocks_row, int nrows,
         unsigned int * __restrict__ sink) {
    const int row = blockIdx.x;
    if (row >= nrows) return;
    const int tid = threadIdx.x;
    const unsigned char * base = w + (size_t) row * (size_t) nblocks_row * 32;

    unsigned int acc = 0;
    for (int kbx = tid >> 2; kbx < nblocks_row; kbx += 16) {
        const unsigned int * p = (const unsigned int *) (base + (size_t) kbx * 32 + (tid & 3) * 8);
        acc += p[0] ^ p[1];
    }
    if ((tid & 15) == 0 && acc == 0xdeadbeefu) sink[row] = acc;
}

template <typename F>
static double bench(F launch, size_t bytes_per_pass, int iters) {
    launch();
    CK(hipDeviceSynchronize());
    auto t0 = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < iters; ++i) launch();
    CK(hipDeviceSynchronize());
    auto t1 = std::chrono::high_resolution_clock::now();
    double s = std::chrono::duration<double>(t1 - t0).count();
    return bytes_per_pass * iters / s / 1e9;   // GB/s
}

int main() {
    const int nrows = 200000;   // 272 MB, 远超 96 MB L2 -> 全 miss, 才反映真实 DRAM
    const int nblocks = 40;
    const size_t bytes_aos = (size_t) nrows * nblocks * BLK;
    const size_t bytes_soa = (size_t) nrows * nblocks * 32;

    unsigned char * dw = nullptr;
    unsigned int  * dsink = nullptr;
    CK(hipMalloc(&dw, bytes_aos + 4096));
    CK(hipMalloc(&dsink, nrows * 4));
    std::vector<unsigned char> h(bytes_aos);
    for (size_t i = 0; i < h.size(); ++i) h[i] = (unsigned char) (i * 7 + 13);
    CK(hipMemcpy(dw, h.data(), bytes_aos, hipMemcpyHostToDevice));

    const int iters = 12;
    const int warm = 2;
    for (int i = 0; i < warm; ++i) {
        gemv_aos<<<nrows, 64>>>(dw, nblocks, nrows, dsink);
    }
    CK(hipDeviceSynchronize());

    double aos = bench([&] { gemv_aos<<<nrows, 64>>>(dw, nblocks, nrows, dsink); }, bytes_aos, iters);
    double soa = bench([&] { gemv_soa<<<nrows, 64>>>(dw, nblocks, nrows, dsink); }, bytes_soa, iters);

    printf("AoS 34B 块 (现状)      : %7.1f GB/s   每次 %.2f ms\n", aos, bytes_aos / aos / 1e6);
    printf("SoA 32B codes (重排后) : %7.1f GB/s   每次 %.2f ms\n", soa, bytes_soa / soa / 1e6);
    printf("提升                   : %+6.1f%%\n", 100.0 * (soa - aos) / aos);
    printf("\n对照: 真实 decode 的有效带宽是 467 GB/s\n");
    CK(hipFree(dw)); CK(hipFree(dsink));
    return 0;
}
