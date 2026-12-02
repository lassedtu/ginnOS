PROG := rat
SRCS := main.c change.c query.c output.c
LIBS := rat conf

# zlib comes from its port in the sysroot, like librat. without it (make
# PORTS=) there is no rat.
SYSROOT := $(BUILD_ROOT)/sysroot
ifeq ($(wildcard $(SYSROOT)/usr/lib/libz.a),)
.PHONY: all
all:
	@echo "rat: not built (no zlib in the sysroot; build the zlib port)"
else
EXTRA_CFLAGS := -idirafter $(SYSROOT)/usr/include
EXTRA_LIBS := $(SYSROOT)/usr/lib/libz.a
include ../program.mk
endif
