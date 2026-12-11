# Vortex on the ZCU102 board 

This directory contains the flow to build the **Vortex Subsystem** for the **ZCU102** (Zynq UltraScale+ MPSoC, `xczu9eg-ffvb1156-2-e`) 
and the host software to run Vortex kernels on it, either under **PetaLinux** or **bare-metal** on the Cortex-A53.

The Vortex Subsystem packages, in a single block:

- **Vortex**, the RISC-V GPGPU;
- **DCR_Vortex**, an AXI-Lite interface to the Device Configuration Registers
- **Vortex Console**, a hardware console that lets kernels print
  on a UART exactly as in the simulators.

The subsystem exposes an AXI-Lite slave (`S_AXI_VORTEX`, control) and a 512-bit
AXI4 master (`M_AXI_VORTEX`, memory), and supports three **global memory
schemes**:

| Scheme   | Memory                              | Config file           |
|----------|-------------------------------------|-----------------------|
| `bram`   | 2 MB BRAM in the PL                 | `configs/bram.json`   |
| `pl_ddr` | DDR4 attached to the PL (MIG)       | `configs/plddr.json`  |
| `ps_ddr` | DDR of the PS, through `S_AXI_HP0_FPD` | `configs/psddr.json` |

---

## Directory layout

```
zcu102/
├── Makefile              # Entry point of the flow (this README)
├── gen_mk.py             # Python file. Input: JSON configuration -> Output: Makefile variables and defines
├── configs/              # JSON configurations (A default json is available for each global memory scheme) 
├── project.tcl.in        # TCL file to build Vivado project (synthesis and implementation) 
├── tcl/                  # Block Design, build, platform and boot scripts
├── ip_repo/              # Custom IPs: DCR_Vortex, vx_console
├── Vortex_top.v          # Top-level of Vortex inside the subsystem
├── Vortex_wrap.sv
├── top.xdc               # Constraints: maps the Vortex Console TX to the PL pin routed to the CP2108 USB-UART
├── testbench.v           # Testbench used by the simulation target
└── bare/                 # Bare-metal HAL and platforms
    ├── Makefile          # Builds the HAL library (libhal.a) and the platform files for PLATFORM
    ├── hal.h             # HAL interface, common to all platforms
    ├── boot.bif          # BOOT.BIN description (FSBL, PMUFW, bitstream, app)
    ├── sd_load.sh        # Writes BOOT.BIN to an SD card
    └── platform/         # One directory per host platform
        └── zcu102_a53/   # Bare-metal Cortex-A53 of the ZCU102
            ├── hal.c         # HAL implementation for the A53
            └── platform.mk   # Toolchain, flags, linker script and platform files
```

---

## Prerequisites
- Follow the main README instruction to install Vortex Toolchain and to set env vars 

## Getting started

1) Move to the build dir
```bash 
cd build
```
2) Configure Vortex for 64 bits and set the Tool Directory Path. 
```bash
../configure --xlen=64 --tooldir=$HOME/tools
source ./ci/toolchain_env.sh
```

3) Move to zcu102 directory 
```bash 
cd hw/syn/xilinx/zcu102
```


## Configuration

The hardware and the software are generated from a **single JSON file**, so
they always stay consistent. Select it with `CONFIG` (the name of a file in
`configs/`) or with `CONFIG_JSON` (any path):

```bash
make <target> CONFIG=bram                       # configs/bram.json (default)
make <target> CONFIG_JSON=/path/to/my.json      # CONFIG = file name
```

`gen_mk.py` turns the JSON into `<CONFIG>/vortex_config.mk`, which defines:

- the Vortex parameters (`XLEN`, cores, warps, threads, caches, local memory,
  ISA extensions);
- the **memory map** of the global memory: kernel, guard, stack, heap and
  performance monitor (MPM) area;
- the **I/O map**: Vortex Console, DCR and GPIO, starting at `io_base`;
- the variables passed to the Block Design (`GLOBAL_MEM`, base addresses and
  sizes).

Main JSON fields:

| Field                                      | Meaning                                   |
|--------------------------------------------|-------------------------------------------|
| `num_cluster`, `num_cores`, `num_warps`, `num_threads` | Vortex size                  |
| `xlen`                                     | 32 or 64                                  |
| `l1_cache_dim`                             | L1 size in bytes (`0` disables the L1)    |
| `local_mem_log_size`                       | log2 of the local memory (`-1` disables it) |
| `stack_log2_size`                          | log2 of the per-thread stack              |
| `extensions`                               | `M`, `F`, `D`, `A`, `C`, `ZICOND`, `CRYPTO`, `V`, `TCU` |
| `global_mem`                               | `bram`, `pl_ddr` or `ps_ddr`              |
| `mem_base`, `mem_size`                     | Global memory window                      |
| `io_base`, `console_size`, `dcr_size`, `gpio_size` | I/O region                        |
| `kernel_size`, `guard_size`                | Kernel and guard regions                  |
| `extra_cflags`                             | Extra RTL defines                         |
| `debug_ila`                                | Insert ILAs on the subsystem interfaces   |

---

## Make targets

### Hardware

| Target          | Description |
|-----------------|-------------|
| `gen-sources`   | Generates the Vortex RTL for the selected configuration (`<CONFIG>/sources.txt`). |
| `build`         | Creates the Vivado project, builds the Block Design for the selected global memory scheme and runs synthesis and implementation (`<CONFIG>/done.dcp`). |
| `hardware`      | Exports the hardware platform (`.xsa` with bitstream) from the implemented project. |
| `bd`            | Opens the Block Design in the Vivado GUI, without building it. |
| `open`          | Opens the built project in Vivado. |
| `run`           | Runs the behavioural simulation of the project. |

```bash
make build    CONFIG=psddr
make hardware CONFIG=psddr
```

Useful variables: `MAX_JOBS` (parallel Vivado jobs, default 2),
`TEST=y` (enables the performance counters, `PERF_ENABLE`).

### Software: PetaLinux

| Target      | Description |
|-------------|-------------|
| `host-dev`  | Builds the `soc` runtime backend (`libvortex-soc.so`), which uses the Vortex PetaLinux driver, and the regression test `KERNEL`. Output in `host-dev/`. |
| `nodriver`  | Builds the *no-driver* version, which accesses Vortex from user space through `/dev/mem` and `mmap`. Output in `nodriver/`. |

```bash
make host-dev KERNEL=sgemm CONFIG=bram
```

Copy the content of `host-dev/` to the board and run the test there.

### Software: bare-metal

| Target      | Description |
|-------------|-------------|
| `bare`      | Builds the HAL for `PLATFORM`, the bare-metal runtime (`libvortex_bare.a`) and the test `KERNEL` from `tests/bare/`, with the kernel binary embedded in the host executable. |
| `$(BOOT_IMAGE)` / `run_sd` | Builds `bare/BOOT.BIN` (FSBL, PMU firmware, bitstream and application) for the Cortex-A53. |
| `run_jtag`  | Starts `hw_server`, programs the FPGA and boots the PS through JTAG (`tcl/boot.tcl`). |

```bash
make bare KERNEL=vecadd CONFIG=bram PLATFORM=zcu102_a53
make run_sd KERNEL=vecadd CONFIG=bram
./bare/sd_load.sh /dev/sdX bare        # check the device with lsblk first!
```

`PLATFORM` selects a directory in `bare/platform/`. Each platform provides
`platform.mk` (toolchain, flags, linker script) and `hal.c`, the implementation
of the HAL (`hal_init`, `hal_printf`, cycle counter). Adding a new host only
requires a new platform directory. The `simplyv` platform is installed by the
Vortex project of Simply-V.

Available bare-metal tests: `vecadd`, `sgemm`, `sgemm2`, `conv3`, `mstress`.

### Running a bare-metal test through JTAG
 
This flow loads everything through JTAG, without an SD card.
 
**1. Set the boot mode to JTAG.** On the ZCU102, set the switches **SW6** as
follows and power-cycle the board:
 
| Switch 1 | Switch 2 | Switch 3 | Switch 4 |
|----------|----------|----------|----------|
| ON       | ON       | ON       | ON       |
 
**2. Open the serial terminals** on the **J83 USB-UART** connector, at 115200
baud:
 
| Device         | Output |
|----------------|--------|
| `/dev/ttyUSB0` | Host application on the A53 (`hal_printf`) |
| `/dev/ttyUSB2` | Vortex Console (prints of the kernel) |
 
```bash
minicom -D /dev/ttyUSB0 -b 115200
minicom -D /dev/ttyUSB2 -b 115200
```
 
**3. Build the test and boot the PS:**
 
```bash
make run_jtag KERNEL=vecadd CONFIG=bram
```
 
`run_jtag` builds the test and the boot files, starts `hw_server` and runs
`tcl/boot.tcl` with XSCT, which:
 
1. programs the FPGA with the bitstream;
2. loads and starts the **PMU firmware**;
3. resets the A53 #0, loads and runs the **FSBL**, which initializes the PS
   (clocks, DDR, MIO);
4. stops the A53 and prints `Ready to run an application elf`.
 
**4. Load and run the application with GDB.** `hw_server` also exposes a GDB
server for the processors of the PS; port **3001** gives access to the A53
cores. Use the AArch64 GDB
shipped with Vitis:
 
```bash
source <Path_to_Vivado>/settings64.sh
aarch64-none-elf-gdb bare/app.elf
```
 
```gdb
(gdb) target extended-remote <hw_server_host>:3001
(gdb) load
(gdb) continue
```
 
- `load` writes the sections of `app.elf` into the memory of the PS and sets the
  PC to its entry point;
- `continue` starts the application.
 
Being a normal GDB session, the application can also be debugged: set
breakpoints before `continue` (e.g. `break main`), stop it with `Ctrl+C`,
inspect variables and registers, and so on.
 
*Alternative with XSCT*: 
```tcl
connect -host $::env(XILINX_HW_SERVER_HOST) -port $::env(XILINX_HW_SERVER_PORT)
targets -set -nocase -filter {name =~ "*A53*#0"}
dow bare/app.elf
con
```
 
The output of the test appears on `/dev/ttyUSB0`; the prints of the kernel, if
any, on `/dev/ttyUSB2`.
 
To run another test, rebuild it with `make bare KERNEL=<name>`, copy
`tests/bare/<name>/<name>` to `bare/app.elf` and repeat step 4. The FPGA and the
FSBL only need to be loaded again after a power cycle or when the bitstream
changes.



### Cleaning

| Target          | Description |
|-----------------|-------------|
| `clean`         | Removes the common generated files, logs, `host-dev/` and `nodriver/`. |
| `clean-bare`    | Cleans the HAL, runtime and test of the bare-metal flow. |
| `clean-bd`      | Removes the Block Design directory. |
| `clean-config`  | Removes the `<CONFIG>/` build directory. |

---

## Related

- **Simply-V integration:** Vortex is also available as a custom unit of
  [Simply-V](https://github.com/simodf7/Simply-V/tree/vortex-refactor)
  (`hw/units/custom_vortex`), with its software in `sw/SoC/projects/vortex`.
- Thesis: *Simply-V meets Vortex: Augmenting the Simply-V SoC with the
  Open-source Vortex GPGPU on ZCU UltraScale+ MPSoC Platforms*, Simone Di Fraia, 
  University of Naples Federico II, 2026.
