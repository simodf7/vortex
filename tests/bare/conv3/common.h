#ifndef _COMMON_H_
#define _COMMON_H_

#include <stdint.h>
#include <stdbool.h>

#ifdef ARG_N
#define CONV_SIZE ARG_N
#else
#define CONV_SIZE 32
#endif

#ifdef ARG_L
#define USE_LMEM true
#else
#define USE_LMEM false
#endif

#ifndef TYPE
#define TYPE float
#endif

typedef struct {
  uint32_t grid_dim[2];
  uint32_t width;
  uint64_t I_addr;
  uint64_t W_addr;
  uint64_t O_addr;
  bool     use_lmem;
} kernel_arg_t;

#endif
