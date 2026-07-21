# StompLink Daisy firmware
TARGET = stomplink_daisy

# Sources; hothouse.{h,cpp} are vendored from the Hothouse examples repo
CPP_SOURCES = stomplink_daisy.cpp hothouse.cpp
C_INCLUDES = -I. -I../common

# Library locations (submodules of this repo)
LIBDAISY_DIR = ../libDaisy
DAISYSP_DIR = ../DaisySP

# Flash over SWD with a J-Link (`make program`); override for other probes,
# e.g. `make program PGM_DEVICE=interface/stlink.cfg`
PGM_DEVICE = interface/jlink.cfg

# Core location, and generic Makefile.
SYSTEM_FILES_DIR = $(LIBDAISY_DIR)/core
include $(SYSTEM_FILES_DIR)/Makefile

# libDaisy enables USB VBUS sensing on the Seed's onboard port, which makes
# the CDC device ignore hosts that supply no 5V (like the ESP32-S3's OTG
# port). Run `make patch-libdaisy` once after checking out submodules.
# (Defined after the include so `all` from the core Makefile stays the
# default goal — a rule above the include would hijack plain `make`.)
VBUS_PATCH = $(abspath patches/libdaisy-disable-vbus-sensing.patch)
patch-libdaisy:
	@if git -C ../libDaisy apply --check $(VBUS_PATCH) 2>/dev/null; then \
		git -C ../libDaisy apply $(VBUS_PATCH) && echo "libDaisy patched"; \
	else \
		echo "libDaisy patch already applied"; \
	fi
.PHONY: patch-libdaisy
