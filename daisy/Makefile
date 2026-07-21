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
