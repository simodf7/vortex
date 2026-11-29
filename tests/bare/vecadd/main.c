#include "hal.h"
#include <stdint.h>
#include <stddef.h>

#include <vortex.h>
#include <VX_types.h>
#include "common.h"
#include "comparator.h"

#define KERNEL_NAME "vecadd"

/* CHUNKING is set by the platform when host memory is small;
   otherwise the whole buffer is a single chunk, as in the Linux test. */
#ifdef CHUNKING
#define CHUNK_ELEMS (((CHUNKING) < NUM_POINTS) ? (CHUNKING) : NUM_POINTS)
#else
#define CHUNK_ELEMS NUM_POINTS
#endif

#define BUF_SIZE  ((uint32_t)(NUM_POINTS * sizeof(TYPE)))

#ifdef TEST
#define PRINT(...) ((void)0)  // NOP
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

_Static_assert((NUM_POINTS * sizeof(TYPE)) % 8 == 0, "buffer size must be a multiple of 8 bytes");
_Static_assert(sizeof(kernel_arg_t) % 8 == 0,         "kernel_arg_t size must be a multiple of 8 bytes");
_Static_assert((CHUNK_ELEMS * sizeof(TYPE)) % 8 == 0, "chunk size must be a multiple of 8 bytes");

extern const uint8_t _vxbin_start[];
extern const uint8_t _vxbin_end[];

///////////////////////////////////////////////////////////////////////////////

static TYPE h_src0[CHUNK_ELEMS];
static TYPE h_src1[CHUNK_ELEMS];
static TYPE h_dst[CHUNK_ELEMS];

static void gen_chunk(uint32_t cnt) {
  for (uint32_t i = 0; i < cnt; ++i) {
    h_src0[i] = gen_value();
    h_src1[i] = gen_value();
  }
}

static inline uint32_t chunk_len(uint32_t off) {
  uint32_t left = NUM_POINTS - off;
  return (left < CHUNK_ELEMS) ? left : CHUNK_ELEMS;
}

static void compute_expected(TYPE *expected, const TYPE *src0, const TYPE *src1, uint32_t cnt)
{
    for (uint32_t i = 0; i < cnt; ++i)
        expected[i] = src0[i] + src1[i];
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

    uint64_t src0_offs = 0, src1_offs = 0, dst_offs = 0, krnl_offs = 0, args_offs = 0;
    vx_buffer_h src0_buffer = &src0_offs;
    vx_buffer_h src1_buffer = &src1_offs;
    vx_buffer_h dst_buffer  = &dst_offs;
    vx_buffer_h krnl_buffer = &krnl_offs;
    vx_buffer_h args_buffer = &args_offs;

    kernel_arg_t kernel_arg = {0};

    /* open device */
    PRINT("open device connection");
    RT_CHECK(vx_dev_open(&device));

    kernel_arg.num_points = NUM_POINTS;
    PRINT("number of points: %u, buffer size: %u bytes", (unsigned)NUM_POINTS, (unsigned)BUF_SIZE);

    /* allocate device memory */
    PRINT("allocate device memory");
    RT_CHECK(vx_mem_alloc(device, BUF_SIZE, VX_MEM_READ, &src0_buffer));
    RT_CHECK(vx_mem_address(src0_buffer, &kernel_arg.src0_addr));

    RT_CHECK(vx_mem_alloc(device, BUF_SIZE, VX_MEM_READ, &src1_buffer));
    RT_CHECK(vx_mem_address(src1_buffer, &kernel_arg.src1_addr));

    RT_CHECK(vx_mem_alloc(device, BUF_SIZE, VX_MEM_WRITE, &dst_buffer));
    RT_CHECK(vx_mem_address(dst_buffer, &kernel_arg.dst_addr));

    /* generate + upload source buffers (only the copies are timed) */
    PRINT("upload source buffers");
    glibc_srand(50);
    for (uint32_t off = 0; off < NUM_POINTS; off += CHUNK_ELEMS) {
        uint32_t cnt       = chunk_len(off);
        uint64_t bytes     = (uint64_t)cnt * sizeof(TYPE);
        uint64_t buff_offs = (uint64_t)off * sizeof(TYPE);
        gen_chunk(cnt);

        c0 = hal_get_cycles();                                   // start transfer
        RT_CHECK(vx_copy_to_dev(src0_buffer, h_src0, buff_offs, bytes));
        RT_CHECK(vx_copy_to_dev(src1_buffer, h_src1, buff_offs, bytes));
        cycles_up += hal_get_cycles() - c0;                      // transfer length in cycles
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

    /* download destination buffer + verify (only the copies are timed) */
    PRINT("download and verify");
    glibc_srand(50);                                             // same sequence as the upload
    for (uint32_t off = 0; off < NUM_POINTS; off += CHUNK_ELEMS) {
        uint32_t cnt       = chunk_len(off);
        uint64_t bytes     = (uint64_t)cnt * sizeof(TYPE);
        uint64_t buff_offs = (uint64_t)off * sizeof(TYPE);

        c0 = hal_get_cycles();
        RT_CHECK(vx_copy_from_dev(h_dst, dst_buffer, buff_offs, bytes));
        cycles_down += hal_get_cycles() - c0;

        gen_chunk(cnt);   // regenerate the inputs
        compute_expected(h_src0, h_src0, h_src1, cnt); 
        verify_chunk(h_dst, h_src0, cnt, off, &errors);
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
                   KERNEL_NAME, (unsigned)NUM_POINTS,
                   (unsigned long)mcycles, (unsigned long)minstret,
                   (unsigned long)gmem_num_reads, (unsigned long)gmem_num_writes,
                   (unsigned long)gmem_tot_pending_req,
                   (unsigned long)dcache_miss_r, (unsigned long)dcache_num_reads,
                   (unsigned long)t_upload, (unsigned long)t_download);
    }
#endif

    ret = 0;

cleanup:
    vx_mem_free(src0_buffer);
    if (device)  vx_dev_close(device);
    return ret;
}
