#include "hal.h"
#include <stdint.h>
#include <stddef.h>

#include <vortex.h>
#include <VX_types.h>
#include "common.h"
#include "comparator.h"

#define KERNEL_NAME "conv3"

#define SIZE      ((uint32_t)CONV_SIZE)
#define PADDED    (SIZE + 2)                 /* input with a border of zeros */
#define I_POINTS  (PADDED * PADDED)
#define O_POINTS  (SIZE * SIZE)
#define W_POINTS  9

/* the driver copies multiples of 8 bytes: the 9 weights are padded to 10
   (the extra weight is 0, never read by the kernel) */
#define W_ELEMS   10

#define I_NBYTES  ((uint32_t)(I_POINTS * sizeof(TYPE)))
#define W_NBYTES  ((uint32_t)(W_ELEMS  * sizeof(TYPE)))
#define O_NBYTES  ((uint32_t)(O_POINTS * sizeof(TYPE)))
#define I_ROW     ((uint32_t)(PADDED * sizeof(TYPE)))
#define O_ROW     ((uint32_t)(SIZE   * sizeof(TYPE)))

/* the buffers are moved in chunks of whole rows */
#ifdef CHUNKING
#define CHUNK_ROWS (((CHUNKING) / PADDED) < 1 ? 1 : (((CHUNKING) / PADDED) < PADDED ? ((CHUNKING) / PADDED) : PADDED))
#else
#define CHUNK_ROWS PADDED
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

_Static_assert(I_ROW % 8 == 0,                "input row must be a multiple of 8 bytes (even size)");
_Static_assert(O_ROW % 8 == 0,                "output row must be a multiple of 8 bytes (even size)");
_Static_assert(sizeof(kernel_arg_t) % 8 == 0, "kernel_arg_t size must be a multiple of 8 bytes");

extern const uint8_t _vxbin_start[];
extern const uint8_t _vxbin_end[];

///////////////////////////////////////////////////////////////////////////////

static TYPE h_chunk[CHUNK_ROWS * PADDED];    /* upload of I, download of O */
static TYPE h_W[W_ELEMS];

/* verification: the 3 input rows around one output row, one row of O and of the reference */
static TYPE rows_I[3 * PADDED];
static TYPE row_O[CONV_SIZE];
static TYPE row_ref[CONV_SIZE];

/* rows in the chunk starting at row off, for a buffer of total rows */
static inline uint32_t chunk_rows(uint32_t off, uint32_t total) {
  uint32_t left = total - off;
  return (left < CHUNK_ROWS) ? left : CHUNK_ROWS;
}

/* next rows of the padded input, same sequence as the Linux test:
   random values inside, 0 on the border */
static void gen_input_rows(uint32_t first_row, uint32_t rows) {
  for (uint32_t r = 0; r < rows; ++r) {
    uint32_t py = first_row + r;
    for (uint32_t px = 0; px < PADDED; ++px) {
      int inside = (py >= 1 && py <= SIZE && px >= 1 && px <= SIZE);
      h_chunk[r * PADDED + px] = inside ? gen_value() : (TYPE)0;
    }
  }
}

/* expected values of output row y (same order of summation as
   convolution_cpu() of the Linux test). rows_I holds padded rows y, y+1, y+2. */
static int compute_expected(TYPE *ref, vx_buffer_h I_buffer, uint32_t y)
{
    int ret = vx_copy_from_dev(rows_I, I_buffer, (uint64_t)y * I_ROW, 3 * I_ROW);
    if (ret) return ret;

    for (uint32_t x = 0; x < SIZE; ++x) {
        TYPE sum = 0;
        for (uint32_t ky = 0; ky < 3; ++ky) {
            for (uint32_t kx = 0; kx < 3; ++kx) {
                TYPE value  = rows_I[ky * PADDED + (x + kx)];
                TYPE weight = h_W[ky * 3 + kx];
                sum += value * weight;
            }
        }
        ref[x] = sum;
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

    uint64_t I_offs = 0, W_offs = 0, O_offs = 0, krnl_offs = 0, args_offs = 0;
    vx_buffer_h I_buffer    = &I_offs;
    vx_buffer_h W_buffer    = &W_offs;
    vx_buffer_h O_buffer    = &O_offs;
    vx_buffer_h krnl_buffer = &krnl_offs;
    vx_buffer_h args_buffer = &args_offs;

    kernel_arg_t kernel_arg = {0};

    /* open device */
    PRINT("open device connection");
    RT_CHECK(vx_dev_open(&device));

    PRINT("matrix size: %ux%u, local memory: %s", (unsigned)SIZE, (unsigned)SIZE,
          USE_LMEM ? "yes" : "no");

    kernel_arg.grid_dim[0] = SIZE;
    kernel_arg.grid_dim[1] = SIZE;
    kernel_arg.width       = SIZE;
    kernel_arg.use_lmem    = USE_LMEM;

    /* allocate device memory */
    PRINT("allocate device memory");
    RT_CHECK(vx_mem_alloc(device, I_NBYTES, VX_MEM_READ,  &I_buffer));
    RT_CHECK(vx_mem_address(I_buffer, &kernel_arg.I_addr));
    RT_CHECK(vx_mem_alloc(device, W_NBYTES, VX_MEM_READ,  &W_buffer));
    RT_CHECK(vx_mem_address(W_buffer, &kernel_arg.W_addr));
    RT_CHECK(vx_mem_alloc(device, O_NBYTES, VX_MEM_WRITE, &O_buffer));
    RT_CHECK(vx_mem_address(O_buffer, &kernel_arg.O_addr));

    if (USE_LMEM) {
        uint64_t dev_local_mem_size = 0;
        RT_CHECK(vx_dev_caps(device, VX_CAPS_LOCAL_MEM_SIZE, &dev_local_mem_size));
        if (W_POINTS * sizeof(TYPE) > dev_local_mem_size) {
            hal_printf("Error: not enough local memory: needed=%u, available=%lu\n",
                       (unsigned)(W_POINTS * sizeof(TYPE)), (unsigned long)dev_local_mem_size);
            goto cleanup;
        }
    }

    /* generate + upload input and weights (only the copies are timed) */
    glibc_srand(50);

    PRINT("upload source buffer");
    for (uint32_t row = 0; row < PADDED; row += CHUNK_ROWS) {
        uint32_t rows = chunk_rows(row, PADDED);
        gen_input_rows(row, rows);

        c0 = hal_get_cycles();
        RT_CHECK(vx_copy_to_dev(I_buffer, h_chunk, (uint64_t)row * I_ROW, (uint64_t)rows * I_ROW));
        cycles_up += hal_get_cycles() - c0;
    }

    PRINT("upload weight buffer");
    for (uint32_t i = 0; i < W_POINTS; ++i)
        h_W[i] = gen_value();
    h_W[W_POINTS] = 0;                                   /* padding */

    c0 = hal_get_cycles();
    RT_CHECK(vx_copy_to_dev(W_buffer, h_W, 0, W_NBYTES));
    cycles_up += hal_get_cycles() - c0;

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

    /* download O (timed), as the Linux test: one copy of the whole buffer,
       in chunks if the host memory is small. The data are checked below. */
    PRINT("download destination buffer");
    for (uint32_t row = 0; row < SIZE; row += CHUNK_ROWS) {
        uint32_t rows = chunk_rows(row, SIZE);

        c0 = hal_get_cycles();
        RT_CHECK(vx_copy_from_dev(h_chunk, O_buffer, (uint64_t)row * O_ROW, (uint64_t)rows * O_ROW));
        cycles_down += hal_get_cycles() - c0;
    }

    /* verify: row by row, reading I and O from the device memory */
    PRINT("verify result");
    for (uint32_t y = 0; y < SIZE; ++y) {
        RT_CHECK(compute_expected(row_ref, I_buffer, y));
        RT_CHECK(vx_copy_from_dev(row_O, O_buffer, (uint64_t)y * O_ROW, O_ROW));
        verify_chunk(row_O, row_ref, SIZE, y * SIZE, &errors);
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
        uint64_t dcache_miss_r = 0, dcache_num_reads = 0, dcache_num_writes = 0;
        uint64_t coalescer_miss = 0;

        RT_CHECK(vx_mpm_query(device, VX_CSR_MCYCLE,              0, &mcycles));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MINSTRET,            0, &minstret));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_DCACHE_WRITES,   0, &dcache_num_writes));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_DCACHE_READS,    0, &dcache_num_reads));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_DCACHE_MISS_R,   0, &dcache_miss_r));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_MEM_READS,       0, &gmem_num_reads));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_MEM_WRITES,      0, &gmem_num_writes));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_MEM_LT,          0, &gmem_tot_pending_req));
        RT_CHECK(vx_mpm_query(device, VX_CSR_MPM_COALESCER_MISS,  0, &coalescer_miss));

        /* host times in microseconds, as in the Linux version */
        uint64_t hz = hal_get_cycles_hz();
        uint64_t t_upload   = cycles_up   * 1000000ULL / hz;
        uint64_t t_download = cycles_down * 1000000ULL / hz;

        /* same columns as the Linux version (conv3 has 2 more: dcache writes, coalescer misses) */
        hal_printf("%s,%u,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu\n",
                   KERNEL_NAME, (unsigned)SIZE,
                   (unsigned long)mcycles, (unsigned long)minstret,
                   (unsigned long)gmem_num_reads, (unsigned long)gmem_num_writes,
                   (unsigned long)gmem_tot_pending_req,
                   (unsigned long)dcache_miss_r, (unsigned long)dcache_num_reads,
                   (unsigned long)dcache_num_writes, (unsigned long)coalescer_miss,
                   (unsigned long)t_upload, (unsigned long)t_download);
    }
#endif

    ret = 0;

cleanup:
    vx_mem_free(I_buffer);            /* bare allocator: releases the whole pool */
    if (device) vx_dev_close(device);
    return ret;
}
