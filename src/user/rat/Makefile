PROG := rat
SRCS := main.c change.c query.c output.c
LIBS := rat conf

# zlib and mbedtls come from their ports in the sysroot, like librat.
# without them (make PORTS=) there is no rat.
SYSROOT := $(BUILD_ROOT)/sysroot
NEEDS := $(SYSROOT)/usr/lib/libz.a $(SYSROOT)/usr/lib/libmbedcrypto.a
ifneq ($(words $(wildcard $(NEEDS))),$(words $(NEEDS)))
.PHONY: all
all:
	@echo "rat: not built (no zlib or mbedtls in the sysroot; build the ports)"
else
EXTRA_CFLAGS := -idirafter $(SYSROOT)/usr/include
EXTRA_LIBS := $(NEEDS)
include ../program.mk
endif
