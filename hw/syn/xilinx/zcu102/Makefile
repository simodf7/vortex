ROOT_DIR := $(realpath ../../../..)
include $(ROOT_DIR)/config.mk

TARGET ?= fpga
DEVICE ?= xczu9eg-ffvb1156-2-e

MAX_JOBS ?= 2
NCPUS := $(shell lscpu | grep "^Core(s) per socket:" | awk '{print $$4}')
JOBS ?= $(shell echo $$(( $(NCPUS) > $(MAX_JOBS) ? $(MAX_JOBS) : $(NCPUS) )))

# TOOLS 
VIVADO := $(XILINX_VIVADO)/bin/vivado
VITIS := $(XILINX_VITIS)/bin/vitis
XSCT := $(XILINX_VITIS)/bin/xsct
BOOTGEN := $(XILINX_VIVADO)/bin/bootgen
HW_SERVER := $(XILINX_VIVADO)/bin/hw_server


SRC_DIR := $(VORTEX_HOME)/hw/syn/xilinx/zcu102
RTL_DIR := $(VORTEX_HOME)/hw/rtl
DPI_DIR := $(VORTEX_HOME)/hw/dpi
AFU_DIR := $(RTL_DIR)/afu/xrt
SCRIPT_DIR := $(VORTEX_HOME)/hw/scripts
BUILD_DIR := $(VORTEX_HOME)/build/hw/syn/xilinx/zcu102
TCL_DIR := $(SRC_DIR)/tcl

KERNEL ?= vecadd

# ADD: Vortex Hardware configuration file 

ifdef CONFIG_JSON
# simplyv.json -> CONFIG=simplyv
CONFIG ?= $(strip $(basename $(notdir $(CONFIG_JSON))))
endif

CONFIG      ?= bram
CONFIG_JSON ?= $(SRC_DIR)/configs/$(CONFIG).json


$(CONFIG)/vortex_config.mk: $(CONFIG_JSON) $(SRC_DIR)/gen_mk.py
	mkdir -p $(CONFIG)
	python3 $(SRC_DIR)/gen_mk.py $< -o $@
		 
include $(CONFIG)/vortex_config.mk 

#denable DEBUG
DEBUG ?= 3

TEST ?= n

# include paths
FPU_INCLUDE = -I$(RTL_DIR)/fpu

ifneq (,$(findstring -DFPU_FPNEW, $(CONFIGS)))
	FPU_INCLUDE += -J$(THIRD_PARTY_DIR)/cvfpu/src/common_cells/include -J$(THIRD_PARTY_DIR)/cvfpu/src/common_cells/src -J$(THIRD_PARTY_DIR)/cvfpu/src/fpu_div_sqrt_mvp/hdl -J$(THIRD_PARTY_DIR)/cvfpu/src
endif
RTL_INCLUDE = -I$(RTL_DIR) -I$(RTL_DIR)/libs -I$(RTL_DIR)/interfaces -I$(RTL_DIR)/core -I$(RTL_DIR)/mem -I$(RTL_DIR)/cache
RTL_INCLUDE += $(FPU_INCLUDE)
RTL_INCLUDE += -I$(SRC_DIR)

# Add V extension sources
ifneq (,$(findstring -DEXT_V_ENABLE, $(CONFIGS)))
	RTL_INCLUDE += -I$(RTL_DIR)/vpu
endif

# Add TCU extension sources
ifneq (,$(findstring -DEXT_TCU_ENABLE, $(CONFIGS)))
	RTL_INCLUDE += -I$(RTL_DIR)/tcu
	RTL_INCLUDE += -I$(RTL_DIR)/tcu/bhf
	RTL_INCLUDE += -J$(THIRD_PARTY_DIR)/hardfloat/source/RISCV
	RTL_INCLUDE += -I$(THIRD_PARTY_DIR)/hardfloat/source
endif

# compilation flags
CFLAGS += -DNDEBUG -DSYNTHESIS -DVIVADO
CFLAGS += $(CONFIGS) # (from vortex-config.mk) 
CFLAGS += $(RTL_INCLUDE)
CFLAGS += $(EXT_FLAGS) # (from vortex-config.mk) 

ifeq ($(TEST), y) 
		CFLAGS += -DPERF_ENABLE
endif 


# control RTL debug tracing states
DBG_TRACE_FLAGS += -DDBG_TRACE_PIPELINE
DBG_TRACE_FLAGS += -DDBG_TRACE_MEM
DBG_TRACE_FLAGS += -DDBG_TRACE_CACHE
DBG_TRACE_FLAGS += -DDBG_TRACE_AFU
DBG_TRACE_FLAGS += -DDBG_TRACE_GBAR
DBG_TRACE_FLAGS += -DDBG_TRACE_TCU

# Debugging
ifdef DEBUG
	ifneq ($(TARGET), fpga)
		CFLAGS += -DDEBUG_LEVEL=$(DEBUG) $(DBG_TRACE_FLAGS) -DSIMULATION
	endif
endif

all: build

$(KERNEL).bin:
	$(MAKE) -C $(ROOT_DIR)/kernel clean
	$(MAKE) -C $(ROOT_DIR)/kernel CONFIG_FLAGS="$(CONFIG_FLAGS)"
	$(MAKE) -C $(ROOT_DIR)/tests/kernel/$(KERNEL) clean
	$(MAKE) -C $(ROOT_DIR)/tests/kernel/$(KERNEL) CONFIG_FLAGS="$(CONFIG_FLAGS)"
	cp $(ROOT_DIR)/tests/kernel/$(KERNEL)/$(KERNEL).bin $(KERNEL).bin

kernel.bin.coe: $(KERNEL).bin
	$(SCRIPT_DIR)/bin2coe.py --out=$@ --binfile=8192:$(KERNEL).bin --depth=16384 --wordsize=64 --little_endian


project.tcl: $(SRC_DIR)/project.tcl.in
	sed 's|@VORTEX_HOME@|$(VORTEX_HOME)|g; s|@XLEN@|$(XLEN)|g; s|@BUILDDIR@|$(CURDIR)|g' $< > $@

%.tcl: $(TCL_DIR)/%.tcl
	cp $< $@

%.xdc: $(SRC_DIR)/%.xdc
	cp $< $@

.PHONY: hardware bd host-dev nodriver bare

ip_repo: 
	cp -r $(SRC_DIR)/$@ .

host-dev: $(CONFIG)/vortex_config.mk 
	$(MAKE) -C $(ROOT_DIR)/kernel clean
	$(MAKE) -C $(ROOT_DIR)/kernel CONFIG_FLAGS="$(CONFIG_FLAGS)"
	mkdir -p host-dev 
	$(MAKE) -C $(ROOT_DIR)/runtime/soc clean 
	TEST=$(TEST) $(MAKE) -C $(ROOT_DIR)/runtime/soc CONFIG_FLAGS="$(CONFIG_FLAGS)"
	cp $(ROOT_DIR)/runtime/libvortex-soc.so host-dev/libvortex-soc.so 	
	$(MAKE) -C $(ROOT_DIR)/tests/regression/$(KERNEL) clean
	TEST=$(TEST) $(MAKE) -C $(ROOT_DIR)/tests/regression/$(KERNEL) STARTUP_ADDR=$(STARTUP_ADDR) 
	cp $(ROOT_DIR)/tests/regression/$(KERNEL)/$(KERNEL) host-dev/$(KERNEL) 
	cp $(ROOT_DIR)/tests/regression/$(KERNEL)/kernel.vxbin host-dev/kernel.vxbin 
	cp $(ROOT_DIR)/tests/regression/$(KERNEL)/kernel.dump host-dev/kernel.dump 

nodriver: $(CONFIG)/vortex_config.mk 
	mkdir -p nodriver
	$(MAKE) -C $(ROOT_DIR)/kernel clean
	$(MAKE) -C $(ROOT_DIR)/runtime/nodriver clean
	$(MAKE) -C $(ROOT_DIR)/tests/nodriver/$(KERNEL) clean 
	$(MAKE) -C $(ROOT_DIR)/kernel CONFIG_FLAGS="$(CONFIG_FLAGS)"
	TEST=$(TEST) $(MAKE) -C $(ROOT_DIR)/runtime/nodriver CONFIG_FLAGS="$(CONFIG_FLAGS)" STARTUP_ADDR=$(STARTUP_ADDR) 
	TEST=$(TEST) $(MAKE) -C $(ROOT_DIR)/tests/nodriver/$(KERNEL) CONFIG_FLAGS="$(CONFIG_FLAGS)" STARTUP_ADDR=$(STARTUP_ADDR) 
	cp $(ROOT_DIR)/tests/nodriver/$(KERNEL)/$(KERNEL) nodriver/$(KERNEL) 
	cp $(ROOT_DIR)/tests/nodriver/$(KERNEL)/kernel.dump nodriver/kernel.dump 


PLATFORM ?= zcu102_a53
bare: $(CONFIG)/vortex_config.mk
	$(MAKE) -C $(ROOT_DIR)/hw config
	$(MAKE) -C $(BUILD_DIR)/bare CONFIG=$(CONFIG) PLATFORM=$(PLATFORM) SW_CONFIGS="$(SW_CONFIGS)"
	$(MAKE) -C $(ROOT_DIR)/kernel SW_CONFIGS="$(SW_CONFIGS)"
	TEST=$(TEST) $(MAKE) -C $(ROOT_DIR)/runtime/bare PLATFORM=$(PLATFORM) SW_CONFIGS="$(SW_CONFIGS)" STARTUP_ADDR=$(STARTUP_ADDR)
	TEST=$(TEST) $(MAKE) -C $(ROOT_DIR)/tests/bare/$(KERNEL) PLATFORM=$(PLATFORM) SW_CONFIGS="$(SW_CONFIGS)" STARTUP_ADDR=$(STARTUP_ADDR) 


BOOT_IMAGE := BOOT.BIN
run_sd: $(BOOT_IMAGE)

$(BOOT_IMAGE): $(CONFIG)/vortex_config.mk build_platform.tcl
	$(MAKE) bare-sw PLATFORM=zcu102_a53
	cp $(ROOT_DIR)/tests/bare/$(KERNEL)/$(KERNEL) bare/app.elf
	cp $(ROOT_DIR)/tests/bare/$(KERNEL)/kernel.dump bare/kernel.dump
	$(BOOTGEN) -arch zynqmp -image $(SRC_DIR)/bare/boot.bif -o $(BOOT_IMAGE) -w on 
	mv $(BOOT_IMAGE) bare

XILINX_HW_SERVER_PORT ?= 3121
XILINX_HW_SERVER_HOST ?= 127.0.0.1
export XILINX_HW_SERVER_HOST XILINX_HW_SERVER_PORT

run_jtag: $(BOOT_IMAGE) boot.tcl
	$(HW_SERVER) -d -L- -stcp::$(XILINX_HW_SERVER_PORT)
	$(XSCT) boot.tcl 
	

GEN_SRC_FLAGS ?= -P
GEN_SRC_LIST  ?= $(CONFIG)/sources.txt
GEN_SRC_DIR   ?= $(CONFIG)/src

gen-sources: $(GEN_SRC_LIST)
$(GEN_SRC_LIST): $(CONFIG)/vortex_config.mk
	$(SCRIPT_DIR)/gen_sources.sh $(CFLAGS) $(GEN_SRC_FLAGS) -C$(GEN_SRC_DIR) -O$(GEN_SRC_LIST)

BUILD_TCL := import_ip.tcl pre_opt_hook.tcl soc_bd.tcl $(GLOBAL_MEM).tcl debug.tcl vortex_subsystem_bd.tcl 

build: $(CONFIG)/done.dcp
$(CONFIG)/done.dcp: $(CONFIG)/sources.txt project.tcl ip_repo top.xdc $(BUILD_TCL)
	cd $(CONFIG) && \
	MAX_JOBS=$(JOBS) FPU_IP=ip TOOL_DIR=$(SCRIPT_DIR) IP_REPO=$(BUILD_DIR)/ip_repo $(BD_ENV) $(VIVADO) -mode batch -source $(BUILD_DIR)/project.tcl -tclargs $(DEVICE) sources.txt .
	echo done > $(CONFIG)/done.dcp

hardware: xsa_gen.tcl $(CONFIG)/done.dcp
	cd $(CONFIG) && \
	MAX_JOBS=$(JOBS) TOOL_DIR=$(SCRIPT_DIR) $(VIVADO) -mode batch -source $(BUILD_DIR)/xsa_gen.tcl -tclargs project/project.xpr

run: simulate.tcl $(CONFIG)/done.dcp
	MAX_JOBS=$(JOBS) TOOL_DIR=$(SCRIPT_DIR) $(VIVADO) -mode batch -source simulate.tcl -tclargs $(CONFIG)/project/project.xpr 50000ns

open: $(CONFIG)/done.dcp
	cd $(CONFIG) && TOOL_DIR=$(SCRIPT_DIR) $(VIVADO) project/project.xpr &



BD_DIR := bd

bd: $(CONFIG)/sources.txt init_bd.tcl ip_repo top.xdc $(BUILD_TCL) 
	mkdir -p $(BD_DIR)
	cd $(BD_DIR) && \
	$(BD_ENV) FPU_IP=ip TOOL_DIR=$(SCRIPT_DIR) IP_REPO=$(BUILD_DIR)/ip_repo \
	  $(VIVADO) -mode gui -source $(BUILD_DIR)/init_bd.tcl -tclargs $(DEVICE) $(abspath $(CONFIG))/sources.txt $(abspath $(CONFIG))


clean-bd:
	rm -rf $(BD_DIR)

clean-bare:
	$(MAKE) -C $(BUILD_DIR)/bare clean PLATFORM=$(PLATFORM)
	$(MAKE) -C $(ROOT_DIR)/kernel clean
	$(MAKE) -C $(ROOT_DIR)/runtime/bare clean PLATFORM=$(PLATFORM)
	$(MAKE) -C $(ROOT_DIR)/tests/bare/$(KERNEL) clean PLATFORM=$(PLATFORM)	

# clean the common files only
clean:
	rm -f $(KERNEL).bin kernel.bin.coe
	rm -f *.tcl *.xdc
	rm -rf ip_repo
	rm -rf .Xil vivado_*.log vivado_*.jou vivado_*.str
	rm -rf host-dev nodriver

# clean all 
distclean: clean clean-bd
	rm -rf $(CONFIG)

