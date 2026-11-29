#ifndef _COMMON_H_
#define _COMMON_H_

#include <stdint.h>

#define NUM_LOADS 8

/* Words per thread (count of the Linux test): -DARG_N=... */
#ifdef ARG_N
#define COUNT ARG_N
#else
#define COUNT 1
#endif

/* mstress works on floats (no TYPE option in the Linux test) */
#define TYPE float

typedef struct {
  uint32_t num_tasks;
  uint32_t size;
  uint32_t stride;
  uint64_t src0_addr;
  uint64_t src1_addr;
  uint64_t dst_addr;
} kernel_arg_t;

#endif
