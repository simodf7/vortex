ROOT_DIR := $(realpath ../..)
include $(ROOT_DIR)/config.mk

all:
	$(MAKE) -C vecadd
	$(MAKE) -C sgemm
	$(MAKE) -C sgemm2
	$(MAKE) -C conv3
	$(MAKE) -C mstress

clean:
	$(MAKE) -C vecadd clean
	$(MAKE) -C sgemm clean
	$(MAKE) -C sgemm2 clean
	$(MAKE) -C conv3 clean
	$(MAKE) -C mstress clean
	
