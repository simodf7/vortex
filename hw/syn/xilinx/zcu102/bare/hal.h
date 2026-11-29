#ifndef HAL_H
#define HAL_H

#include <stdint.h>

void hal_init(); 
void hal_printf(const char *restrict format, ...);
uint64_t hal_get_cycles(); 
uint64_t hal_get_cycles_hz(); 

#endif

