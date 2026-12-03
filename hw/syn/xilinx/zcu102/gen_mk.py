import json
import sys
import argparse 


############ Vortex Address Space (64 bit) ########
### Unused ###

### VX CONSOLE (IO_BASE_ADDR: 0xA000_0000 M_AXI_HPM0_FPD (low) ) 
### DCR IP 
### GPIO 

### UNUSED ### 

### LOCAL MEM 

### GLOBAL MEM 
 # BRAM/PL_DDR: 0x4_0000_0000 M_AXI_HPM0_FPD (mid)
 # PS_DDR: 0x8_0000_0000 S_AXI_HP0_FPD (high)  
   
		##  Kernel (128 kb)  
    ##  Guard  (4 kb) 
    ##  Stack  (TOTAL THREADS * 2 << STACK_LOG2_SIZE) 
    ##  Heap
    ## MPM

### UNUSED ### 
###################################################



def align_up(address, size): 
	return (address + size - 1) & ~(size - 1) 

parser = argparse.ArgumentParser() 
parser.add_argument("config", help="Configuration file (json)")
parser.add_argument("-o", "--output", help="Makefile to generate")

args = parser.parse_args()
config_file = args.config  
makefile = args.output 

with open(args.config, 'r', encoding='utf-8') as file:
    cfg = json.load(file)


xlen = cfg["xlen"]
num_cores = cfg["num_cores"] 
num_cluster = cfg["num_cluster"] 
num_warps = cfg["num_warps"] 
num_threads = cfg["num_threads"] 
num_sockets = cfg["num_sockets"] 
mem_base = int(cfg["mem_base"], 16)  
mem_size = int(cfg["mem_size"], 16)  

# Local Mem calculation
lmem = False 
lmem_log_size = int(cfg["local_mem_log_size"])
if (lmem_log_size != -1): # NOTE: -1 is intended as disabled 
    lmem = True 
    lmem_size = 2 ** lmem_log_size 
    lmem_base_addr = mem_base - lmem_size  


# Stack size calculation 
total_threads = num_cluster * num_cores * num_warps * num_threads; 

kernel_size = int(cfg["kernel_size"], 16)
startup_addr = mem_base 

stack_log2_size = cfg["stack_log2_size"] 
stack_size = total_threads << stack_log2_size
stack_base_addr = startup_addr + kernel_size + int(cfg["guard_size"], 16) + stack_size 

# MPM size calculation 

mpm_size = 256 * num_cores
mpm_base = mem_base + mem_size - mpm_size 
 

if stack_base_addr >= mpm_base: 
	raise SystemExit(
        f"memoria insufficiente: {total_threads} thread richiedono "
        f"{stack_size//1024} KB di stack, heap a {stack_base_addr:#x} "
        f"oltrepassa la MPM a {mpm_base:#x}")

mpm_offs = mpm_base - mem_base 

# Heap 

heap_offs = stack_base_addr - mem_base  # offset from MEM_BASE addr 
heap_size = mpm_base - stack_base_addr 


# Peripherals 

console_size = int(cfg["console_size"], 16) 
dcr_size = int(cfg["dcr_size"], 16) 
gpio_size = int(cfg["gpio_size"],16) 
io_base_addr = int(cfg["io_base"], 16) 


io_base_addr = align_up(io_base_addr, console_size) 
console_base = io_base_addr
dcr_base = align_up(console_base + console_size, dcr_size)
gpio_base = align_up(dcr_base + dcr_size, gpio_size) 
io_end_addr = gpio_base + gpio_size



### Generate Makefile 



rows = [] 

## VAR 

rows.append(f"XLEN := {xlen}") 
rows.append(f"NUM_CORES	:= {num_cores}") 
rows.append(f"NUM_THREADS	:= {num_threads}") 
rows.append(f"NUM_WARPS	:= {num_warps}") 
rows.append(f"NUM_CLUSTER	:= {num_cluster}") 
rows.append(f"NUM_SOCKETS	:= {num_sockets}") 
rows.append(f"STACK_LOG2_SIZE := {stack_log2_size}")
rows.append(f"STARTUP_ADDR := {startup_addr:#x}")


## COMMON FLAGS

common = [] 

common.append(f"-DXLEN_{xlen}") 
common.append(f"-DNUM_CORES={num_cores}") 
common.append(f"-DNUM_THREADS={num_threads}") 
common.append(f"-DNUM_WARPS={num_warps}") 
common.append(f"-DNUM_CLUSTERS={num_cluster}") 
#common.append(f"-DNUM_SOCKETS={num_sockets}") 
common.append(f"-DSTACK_LOG2_SIZE={stack_log2_size}") 

rows.append("COMMON_FLAGS := " + " ".join(common))



## HW FLAGS 

hw = []

# L1 Cache
l1_size = int(cfg["l1_cache_dim"])
if(l1_size == 0): 
	hw.append(f"-DL1_DISABLE") 
else:
	hw.append(f"-DICACHE_SIZE={l1_size}") 
	hw.append(f"-DDCACHE_SIZE={l1_size}") 

# Local Memory 
if(lmem): 
	hw.append(f"-DLMEM_LOG_SIZE={lmem_log_size}") 
	hw.append(f"-DLMEM_BASE_ADDR={xlen}\\'h{lmem_base_addr:x}")
else: 
	hw.append(f"-DLMEM_DISABLE") 


# Extra configuration flags
extra_cflags = cfg["extra_cflags"] 
if len(extra_cflags) != 0: 
  for f in extra_cflags: 
    hw.append(f"-D{f}") 

rows.append("HW_ONLY_FLAGS += " + " ".join(hw))


## ADDR HW FLAGS (verilog) 

addr_hw = [] 

addr_hw.append(f"-DSTARTUP_ADDR={xlen}\\'h{startup_addr:x}") 
addr_hw.append(f"-DSTACK_BASE_ADDR={xlen}\\'h{stack_base_addr:x}") 
addr_hw.append(f"-DIO_BASE_ADDR={xlen}\\'h{io_base_addr:x}") 
addr_hw.append(f"-DIO_MPM_ADDR={xlen}\\'h{mpm_base:x}") 
addr_hw.append(f"-DIO_END_ADDR={xlen}\\'h{io_end_addr:x}") 

rows.append("ADDR_HW_FLAGS := " + " ".join(addr_hw)) 

## ADDR SW FLAGS (C) 

addr_sw = [] 

addr_sw.append(f"-DSTARTUP_ADDR={startup_addr:#x}") 
addr_sw.append(f"-DSTACK_BASE_ADDR={stack_base_addr:#x}") 
addr_sw.append(f"-DIO_MPM_ADDR={mpm_base:#x}") 
addr_sw.append(f"-DIO_BASE_ADDR={io_base_addr:#x}") 
addr_sw.append(f"-DIO_END_ADDR={io_end_addr:#x}")
addr_sw.append(f"-DHEAP_OFFS={heap_offs:#x}") 
addr_sw.append(f"-DHEAP_SIZE={heap_size:#x}") 
addr_sw.append(f"-DMEM_BASE={mem_base:#x}") 
addr_sw.append(f"-DMEM_SIZE={mem_size:#x}") 
addr_sw.append(f"-DMPM_OFFS={mpm_offs:#x}") 
addr_sw.append(f"-DMPM_SIZE={mpm_size:#x}") 
addr_sw.append(f"-DDCR_BASE={dcr_base:#x}") 
addr_sw.append(f"-DDCR_SIZE={dcr_size:#x}") 
addr_sw.append(f"-DKERNEL_SIZE={kernel_size:#x}") 

rows.append("ADDR_SW_FLAGS := " + " ".join(addr_sw)) 


rows.append("CONFIGS := $(COMMON_FLAGS) $(ADDR_HW_FLAGS) $(HW_ONLY_FLAGS)") 
rows.append("SW_CONFIGS := $(COMMON_FLAGS) $(ADDR_SW_FLAGS)") 


## EXTENSION FLAGS
 
OPT_OUT = {"M", "F", "D", "ZICOND", "CRYPTO"}   # enabled by default
OPT_IN  = {"A", "C", "V", "TCU"}                # disabled by default

ext_flags = []

if cfg["extensions"]["D"] and cfg["xlen"] != 64:
    raise SystemExit("EXT_D requires XLEN=64")
if cfg["extensions"]["D"] and not cfg["extensions"]["F"]:
    raise SystemExit("EXT_D requires EXT_F")

for name, on in cfg["extensions"].items():
    if name in OPT_OUT and not on:
        ext_flags.append(f"-DEXT_{name}_DISABLE")
    elif name in OPT_IN and on:
        ext_flags.append(f"-DEXT_{name}_ENABLE")
    elif name not in OPT_OUT | OPT_IN:
        raise SystemExit(f"unknown extension")


rows.append("EXT_FLAGS := " + " ".join(ext_flags))



## BLOCK DESIGN 

global_mem = cfg["global_mem"] 
debug_ila = 1 if cfg["debug_ila"] else 0 
rows.append(f"GLOBAL_MEM := {global_mem}") 
rows.append(f"IO_BASE := {io_base_addr:#x}")
rows.append(f"MEM_BASE := {mem_base:#x}") 
rows.append(f"MEM_SIZE := {mem_size:#x}") 
rows.append(f"DCR_ADDR := {dcr_base:#x}") 
rows.append(f"DCR_SIZE := {dcr_size:#x}") 
rows.append(f"GPIO_ADDR := {gpio_base:#x}") 
rows.append(f"GPIO_SIZE := {gpio_size:#x}") 
rows.append(f"CONSOLE_ADDR := {console_base:#x}") 
rows.append(f"CONSOLE_SIZE := {console_size:#x}") 
rows.append(f"DEBUG_ILA := {debug_ila}") 

var = ["GLOBAL_MEM", "IO_BASE", "MEM_BASE", "MEM_SIZE", "DCR_ADDR", "DCR_SIZE", 
        "GPIO_ADDR", "GPIO_SIZE", "CONSOLE_ADDR", "CONSOLE_SIZE", 
        "DEBUG_ILA"] 

rows.append("BD_ENV = " + " ".join(f"{x}=$({x})" for x in var)) 



# Write 
body = "\n".join(rows) + "\n"
if makefile: 
	 with open(makefile, "w") as f: 
				f.write(body) 
else: 
	sys.stdout.write(body)






