#ifndef _COMMON_H_
#define _COMMON_H_

#include <stdint.h>

#ifdef ARG_N
#define MATRIX_SIZE ARG_N
#else
#define MATRIX_SIZE 16
#endif

#ifdef ARG_T
#define TILE_SIZE ARG_T
#else
#define TILE_SIZE 4
#endif

#ifndef TYPE
#define TYPE float
#endif

typedef struct {
  uint32_t grid_dim[2];
  uint32_t block_dim[2];
  uint32_t size;
  uint32_t tile_size;
  uint64_t A_addr;
  uint64_t B_addr;
  uint64_t C_addr;
} kernel_arg_t;

#endif
