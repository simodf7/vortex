#include "hal.h"
#include <stdint.h>
#include <stddef.h>

#include <vortex.h>
#include <VX_types.h>
#include "common.h"
#include "comparator.h"

#define KERNEL_NAME "sgemm2"

#define SIZE     ((uint32_t)MATRIX_SIZE)
#define TILE     ((uint32_t)TILE_SIZE)
#define SIZE_SQ  (SIZE * SIZE)
#define BUF_SIZE ((uint32_t)(SIZE_SQ * sizeof(TYPE)))
#define ROW_SIZE ((uint32_t)(SIZE * sizeof(TYPE)))

#ifdef CHUNKING
#define CHUNK_ELEMS (((CHUNKING) < SIZE_SQ) ? (CHUNKING) : SIZE_SQ)
#else
#define CHUNK_ELEMS SIZE_SQ
#endif

#ifdef TEST
#define PRINT(...) ((void)0)
#else
#define PRINT(...) do { hal_printf(__VA_ARGS__); hal_printf("\n"); } while (0)
#endif

#define RT_CHECK(_expr)                                              \
   do {                                                              \
     int _ret = _expr;                                               \
     if (0 == _ret)                                                  \
       break;                                                        \
     hal_printf("Error: '%s' returned %d!\n", #_expr, (int)_ret);    \
     goto cleanup;                                                   \
   } while (0)

/* the Linux test checks this at run time */
_Static_assert(SIZE % TILE == 0,                       "matrix size must be a multiple of the tile size");
_Static_assert(ROW_SIZE % 8 == 0,                      "matrix row must be a multiple of 8 bytes");
_Static_assert((CHUNK_ELEMS * sizeof(TYPE)) % 8 == 0,  "chunk size must be a multiple of 8 bytes");
_Static_assert(sizeof(kernel_arg_t) % 8 == 0,          "kernel_arg_t size must be a multiple of 8 bytes");

extern const uint8_t _vxbin_start[];
extern const uint8_t _vxbin_end[];

///////////////////////////////////////////////////////////////////////////////

/* upload/download chunks */
static TYPE h_A[CHUNK_ELEMS];
static TYPE h_B[CHUNK_ELEMS];

/* verification: one row of A, B, C and of the reference */
static TYPE row_A[MATRIX_SIZE];
static TYPE row_B[MATRIX_SIZE];
static TYPE row_C[MATRIX_SIZE];
static TYPE row_ref[MATRIX_SIZE];

/* next cnt values of the sequence, A/B alternated as in the Linux test */
static void gen_chunk(uint32_t cnt) {
  for (uint32_t i = 0; i < cnt; ++i) {
    h_A[i] = gen_value();
    h_B[i] = gen_value();
  }
}

/* elements in the chunk starting at off (the last one may be shorter) */
static inline uint32_t chunk_len(uint32_t off) {
  uint32_t left = SIZE_SQ - off;
  return (left < CHUNK_ELEMS) ? left : CHUNK_ELEMS;
}

/* expected values of one row of C: ref[col] = sum over e of A[row][e] * B[e][col]
   (same order of summation as matmul_cpu() of the Linux test) */
static int compute_expected(TYPE *ref, vx_buffer_h A_buffer, vx_buffer_h B_buffer, uint32_t row)
{
    int ret = vx_copy_from_dev(row_A, A_buffer, (uint64_t)row * ROW_SIZE, ROW_SIZE);
    if (ret) return ret;

    for (uint32_t col = 0; col < SIZE; ++col)
        ref[col] = 0;

    for (uint32_t e = 0; e < SIZE; ++e) {
        ret = vx_copy_from_dev(row_B, B_buffer, (uint64_t)e * ROW_SIZE, ROW_SIZE);
        if (ret) return ret;
        for (uint32_t col = 0; col < SIZE; ++col)
            ref[col] += row_A[e] * row_B[col];
    }
    return 0;
}


int main(void)
{
    hal_init();

    int ret = -1;
    uint32_t errors = 0;
    uint64_t cycles_up = 0;
    uint64_t cycles_down = 0;
    uint64_t c0;

    vx_device_h device = NULL;

    uint64_t A_offs = 0, B_offs = 0, C_offs = 0, krnl_offs = 0, args_offs = 0;
    vx_buffer_h A_buffer    = &A_offs;
    vx_buffer_h B_buffer    = &B_offs;
    vx_buffer_h C_buffer    = &C_offs;
    vx_buffer_h krnl_buffer = &krnl_offs;
    vx_buffer_h args_buffer = &args_offs;

    kernel_arg_t kernel_arg = {0};

    /* open device */
    PRINT("open device connection");
    RT_CHECK(vx_dev_open(&device));

    PRINT("matrix size: %ux%u, tile size: %ux%u, local memory: %u bytes",
          (unsigned)SIZE, (unsigned)SIZE, (unsigned)TILE, (unsigned)TILE,
          (unsigned)(2 * TILE * TILE * sizeof(TYPE)));

    kernel_arg.grid_dim[0]  = SIZE / TILE;
    kernel_arg.grid_dim[1]  = SIZE / TILE;
    kernel_arg.block_dim[0] = TILE;
    kernel_arg.block_dim[1] = TILE;
    kernel_arg.size         = SIZE;
    kernel_arg.tile_size    = TILE;

    /* allocate device memory */
    PRINT("allocate device memory");
    RT_CHECK(vx_mem_alloc(device, BUF_SIZE, VX_MEM_READ,  &A_buffer));
    RT_CHECK(vx_mem_address(A_buffer, &kernel_arg.A_addr));
    RT_CHECK(vx_mem_alloc(device, BUF_SIZE, VX_MEM_READ,  &B_buffer));
    RT_CHECK(vx_mem_address(B_buffer, &kernel_arg.B_addr));
    RT_CHECK(vx_mem_alloc(device, BUF_SIZE, VX_MEM_WRITE, &C_buffer));
    RT_CHECK(vx_mem_address(C_buffer, &kernel_arg.C_addr));

    /* generate + upload A and B (only the copies are timed) */
    PRINT("upload matrix A and B buffers");
    glibc_srand(50);
    for (uint32_t off = 0; off < SIZE_SQ; off += CHUNK_ELEMS) {
        uint32_t cnt       = chunk_len(off);
        uint64_t bytes     = (uint64_t)cnt * sizeof(TYPE);
        uint64_t buff_offs = (uint64_t)off * sizeof(TYPE);
        gen_chunk(cnt);

        c0 = hal_get_cycles();
        RT_CHECK(vx_copy_to_dev(A_buffer, h_A, buff_offs, bytes));
        RT_CHECK(vx_copy_to_dev(B_buffer, h_B, buff_offs, bytes));
        cycles_up += hal_get_cycles() - c0;
    }

    /* upload kernel binary */
    PRINT("upload kernel binary");
    RT_CHECK(vx_upload_kernel_bytes(device, _vxbin_start,
                                    (uint64_t)(_vxbin_end - _vxbin_start), &krnl_buffer));

    /* upload kernel arguments */
    PRINT("upload kernel argument");
    RT_CHECK(vx_upload_bytes(device, &kernel_arg, sizeof(kernel_arg_t), &args_buffer));

    /* start and wait */
    PRINT("start device");
    RT_CHECK(vx_start(device, krnl_buffer, args_buffer));

    PRINT("wait for completion");
    RT_CHECK(vx_ready_wait(device, VX_MAX_TIMEOUT));

    /* download C (timed), as the Linux test: one copy of the whole buffer,
       in chunks if the host memory is small. The data are checked below. */
    PRINT("download destination buffer");
    for (uint32_t off = 0; off < SIZE_SQ; off += CHUNK_ELEMS) {
        uint32_t cnt       = chunk_len(off);
        uint64_t bytes     = (uint64_t)cnt * sizeof(TYPE);
        uint64_t buff_offs = (uint64_t)off * sizeof(TYPE);

        c0 = hal_get_cycles();
        RT_CHECK(vx_copy_from_dev(h_A, C_buffer, buff_offs, bytes));
        cycles_down += hal_get_cycles() - c0;
    }

    /* verify: row by row, reading A, B, C from the device memory */
    PRINT("verify result");
    for (uint32_t row = 0; row < SIZE; ++row) {
        RT_CHECK(compute_expected(row_ref, A_buffer, B_buffer, row));
        RT_CHECK(vx_copy_from_dev(row_C, C_buffer, (uint64_t)row * ROW_SIZE, ROW_SIZE));
        verify_chunk(row_C, row_ref, SIZE, row * SIZE, &errors);
    }

    if (errors != 0) {
        /* always printed (also with -DTEST): replaces the non-zero exit code */
        hal_printf("%s,FAILED,%u\n", KERNEL_NAME, (unsigned)errors);
        goto cleanup;
    }
    PRINT("PASSED");

#ifdef TEST
    {
        uint64_t mcycles = 0, minstret = 0;
        uint64_t gmem_tot_pending_req = 0, gmem_num_reads = 0, gmem_num_writes = 0;
        uint64_t dcache_miss_r = 0, dcache_num_reads = 0;

        RT_CHECK(vx_mpm_query(device, VX_CSR_MCYCLE,            0, &mcycles));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MINSTRET,          0, &minstret));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_DCACHE_READS,  0, &dcache_num_reads));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_DCACHE_MISS_R, 0, &dcache_miss_r));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_MEM_READS,     0, &gmem_num_reads));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_MEM_WRITES,    0, &gmem_num_writes));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_MEM_LT,        0, &gmem_tot_pending_req));

        /* host times in microseconds, as in the Linux version */
        uint64_t hz = hal_get_cycles_hz();
        uint64_t t_upload   = cycles_up   * 1000000ULL / hz;
        uint64_t t_download = cycles_down * 1000000ULL / hz;

        /* same columns as the Linux version */
        hal_printf("%s,%u,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu\n",
                   KERNEL_NAME, (unsigned)SIZE,
                   (unsigned long)mcycles, (unsigned long)minstret,
                   (unsigned long)gmem_num_reads, (unsigned long)gmem_num_writes,
                   (unsigned long)gmem_tot_pending_req,
                   (unsigned long)dcache_miss_r, (unsigned long)dcache_num_reads,
                   (unsigned long)t_upload, (unsigned long)t_download);
    }
#endif

    ret = 0;

cleanup:
    vx_mem_free(A_buffer);            /* bare allocator: releases the whole pool */
    if (device) vx_dev_close(device);
    return ret;
}
