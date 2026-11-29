#include "hal.h"
#include <stdint.h>
#include <stddef.h>

#include <vortex.h>
#include <VX_config.h>
#include <VX_types.h>
#include "common.h"
#include "comparator.h"

#define KERNEL_NAME "mstress"

/* the Linux test reads these with vx_dev_caps(): here they are needed at
   compile time to size the buffers (vx_dev_caps() of the bare runtime
   returns the same macros) */
#define TOTAL_THREADS ((uint32_t)(NUM_CORES * NUM_WARPS * NUM_THREADS))
#define NUM_POINTS    ((uint32_t)(COUNT * TOTAL_THREADS))
#define NUM_ADDRS     (NUM_POINTS + NUM_LOADS - 1)

/* the driver copies multiples of 8 bytes: the address table is padded to an
   even number of entries (the extra entry is 0, never read by the kernel) */
#define ADDR_ELEMS    ((NUM_ADDRS + 1) & ~1u)

#define ADDR_BUF_SIZE ((uint32_t)(ADDR_ELEMS * sizeof(uint32_t)))
#define SRC_BUF_SIZE  ((uint32_t)(NUM_POINTS * sizeof(float)))
#define DST_BUF_SIZE  ((uint32_t)(NUM_POINTS * sizeof(float)))

#ifdef CHUNKING
#define CHUNK_ELEMS (((CHUNKING) < ADDR_ELEMS) ? (CHUNKING) : ADDR_ELEMS)
#else
#define CHUNK_ELEMS ADDR_ELEMS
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

_Static_assert(SRC_BUF_SIZE % 8 == 0,                  "source buffer must be a multiple of 8 bytes");
_Static_assert((CHUNK_ELEMS * sizeof(float)) % 8 == 0, "chunk size must be a multiple of 8 bytes");
_Static_assert(sizeof(kernel_arg_t) % 8 == 0,          "kernel_arg_t size must be a multiple of 8 bytes");

extern const uint8_t _vxbin_start[];
extern const uint8_t _vxbin_end[];

///////////////////////////////////////////////////////////////////////////////

static float    h_src[CHUNK_ELEMS];     /* upload of src, then expected values */
static uint32_t h_addr[CHUNK_ELEMS];    /* upload of the address table */
static float    h_dst[CHUNK_ELEMS];     /* download of dst */

/* elements in the chunk starting at off, for a buffer of total elements */
static inline uint32_t chunk_len(uint32_t off, uint32_t total) {
  uint32_t left = total - off;
  return (left < CHUNK_ELEMS) ? left : CHUNK_ELEMS;
}

/* Same sequence as gen_src_data() of the Linux test: first all the source
   values, then all the indices of the address table. */
static void gen_src_chunk(uint32_t cnt) {
  for (uint32_t i = 0; i < cnt; ++i)
    h_src[i] = gen_float();
}

static void gen_addr_chunk(uint32_t off, uint32_t cnt) {
  for (uint32_t i = 0; i < cnt; ++i) {
    if (off + i < NUM_ADDRS) {
      float r = gen_float();
      h_addr[i] = (uint32_t)(r * NUM_POINTS);
    } else {
      h_addr[i] = 0;                    /* padding */
    }
  }
}

/* One 32-bit element of a device buffer. The driver reads 8 aligned bytes,
   so the pair containing the element is read and the right half is kept. */
typedef union { uint32_t u[2]; float f[2]; } pair_t;

static int read_pair(pair_t *p, vx_buffer_h buffer, uint32_t idx) {
  return vx_copy_from_dev(p, buffer, (uint64_t)(idx & ~1u) * 4, 8);
}

/* expected values of cnt results starting at off, computed as the Linux test:
   ref = product of the NUM_LOADS values src[addr[i + j]], starting from 0 */
static int compute_expected(float *expected, vx_buffer_h addr_buffer,
                            vx_buffer_h src_buffer, uint32_t off, uint32_t cnt)
{
    pair_t p;
    int ret;

    for (uint32_t i = 0; i < cnt; ++i) {
        float ref = 0.0f;
        for (uint32_t j = 0; j < NUM_LOADS; ++j) {
            uint32_t addr = off + i + j;

            ret = read_pair(&p, addr_buffer, addr);
            if (ret) return ret;
            uint32_t index = p.u[addr & 1];

            ret = read_pair(&p, src_buffer, index);
            if (ret) return ret;
            ref *= p.f[index & 1];
        }
        expected[i] = ref;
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

    uint64_t addr_offs = 0, src_offs = 0, dst_offs = 0, krnl_offs = 0, args_offs = 0;
    vx_buffer_h addr_buffer = &addr_offs;     /* src0 of the Linux test */
    vx_buffer_h src_buffer  = &src_offs;      /* src1 */
    vx_buffer_h dst_buffer  = &dst_offs;
    vx_buffer_h krnl_buffer = &krnl_offs;
    vx_buffer_h args_buffer = &args_offs;

    kernel_arg_t kernel_arg = {0};

    /* open device */
    PRINT("open device connection");
    RT_CHECK(vx_dev_open(&device));

    PRINT("number of points: %u", (unsigned)NUM_POINTS);
    PRINT("addr buffer size: %u bytes", (unsigned)ADDR_BUF_SIZE);
    PRINT("src buffer size: %u bytes", (unsigned)SRC_BUF_SIZE);
    PRINT("dst buffer size: %u bytes", (unsigned)DST_BUF_SIZE);

    kernel_arg.num_tasks = TOTAL_THREADS;
    kernel_arg.stride    = COUNT;

    /* allocate device memory */
    PRINT("allocate device memory");
    RT_CHECK(vx_mem_alloc(device, ADDR_BUF_SIZE, VX_MEM_READ,  &addr_buffer));
    RT_CHECK(vx_mem_address(addr_buffer, &kernel_arg.src0_addr));
    RT_CHECK(vx_mem_alloc(device, SRC_BUF_SIZE,  VX_MEM_READ,  &src_buffer));
    RT_CHECK(vx_mem_address(src_buffer, &kernel_arg.src1_addr));
    RT_CHECK(vx_mem_alloc(device, DST_BUF_SIZE,  VX_MEM_WRITE, &dst_buffer));
    RT_CHECK(vx_mem_address(dst_buffer, &kernel_arg.dst_addr));

    /* generate + upload (only the copies are timed).
       The source values come first in the random sequence, so they are
       uploaded first; the Linux test uploads the address table first, but the
       total time of the two copies is the same. */
    glibc_srand(50);

    PRINT("upload source buffer");
    for (uint32_t off = 0; off < NUM_POINTS; off += CHUNK_ELEMS) {
        uint32_t cnt = chunk_len(off, NUM_POINTS);
        gen_src_chunk(cnt);

        c0 = hal_get_cycles();
        RT_CHECK(vx_copy_to_dev(src_buffer, h_src, (uint64_t)off * sizeof(float),
                                (uint64_t)cnt * sizeof(float)));
        cycles_up += hal_get_cycles() - c0;
    }

    PRINT("upload address buffer");
    for (uint32_t off = 0; off < ADDR_ELEMS; off += CHUNK_ELEMS) {
        uint32_t cnt = chunk_len(off, ADDR_ELEMS);
        gen_addr_chunk(off, cnt);

        c0 = hal_get_cycles();
        RT_CHECK(vx_copy_to_dev(addr_buffer, h_addr, (uint64_t)off * sizeof(uint32_t),
                                (uint64_t)cnt * sizeof(uint32_t)));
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

    /* download dst (timed) + verify */
    PRINT("download and verify");
    for (uint32_t off = 0; off < NUM_POINTS; off += CHUNK_ELEMS) {
        uint32_t cnt = chunk_len(off, NUM_POINTS);

        c0 = hal_get_cycles();
        RT_CHECK(vx_copy_from_dev(h_dst, dst_buffer, (uint64_t)off * sizeof(float),
                                  (uint64_t)cnt * sizeof(float)));
        cycles_down += hal_get_cycles() - c0;

        RT_CHECK(compute_expected(h_src, addr_buffer, src_buffer, off, cnt));
        verify_chunk(h_dst, h_src, cnt, off, &errors);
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

        /* same columns as the Linux version (second column: count) */
        hal_printf("%s,%u,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu\n",
                   KERNEL_NAME, (unsigned)COUNT,
                   (unsigned long)mcycles, (unsigned long)minstret,
                   (unsigned long)gmem_num_reads, (unsigned long)gmem_num_writes,
                   (unsigned long)gmem_tot_pending_req,
                   (unsigned long)dcache_miss_r, (unsigned long)dcache_num_reads,
                   (unsigned long)t_upload, (unsigned long)t_download);
    }
#endif

    ret = 0;

cleanup:
    vx_mem_free(addr_buffer);         /* bare allocator: releases the whole pool */
    if (device) vx_dev_close(device);
    return ret;
}
