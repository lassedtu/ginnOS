LIB  := rat
SRCS := archive.c db.c index.c info.c install.c open.c query.c remove.c signature.c txn.c \
        util.c
LIBS := conf

# zlib and mbedtls come from their ports in the sysroot. without them
# (make PORTS=) there is no librat, and no rat.
SYSROOT := $(BUILD_ROOT)/sysroot
EXTRA_CFLAGS := -idirafter $(SYSROOT)/usr/include

NEEDS := $(SYSROOT)/usr/include/zlib.h $(SYSROOT)/usr/include/mbedtls/pk.h
ifneq ($(words $(wildcard $(NEEDS))),$(words $(NEEDS)))
.PHONY: all print-srcs
all:
	@echo "librat: not built (no zlib or mbedtls in the sysroot; build the ports)"
print-srcs:
	@echo $(SRCS)
else
include ../lib.mk
endif
