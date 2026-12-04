LIB  := rat
SRCS := archive.c db.c depends.c download.c index.c info.c install.c open.c query.c remove.c \
        repo.c signature.c txn.c util.c version.c
LIBS := conf

# zlib, mbedtls and curl come from their ports in the sysroot. without
# them (make PORTS=) there is no librat, and no rat.
SYSROOT := $(BUILD_ROOT)/sysroot
EXTRA_CFLAGS := -idirafter $(SYSROOT)/usr/include

NEEDS := $(SYSROOT)/usr/include/zlib.h $(SYSROOT)/usr/include/mbedtls/pk.h \
         $(SYSROOT)/usr/include/curl/curl.h
ifneq ($(words $(wildcard $(NEEDS))),$(words $(NEEDS)))
.PHONY: all print-srcs
all:
	@echo "librat: not built (no zlib, mbedtls or curl in the sysroot; build the ports)"
print-srcs:
	@echo $(SRCS)
else
include ../lib.mk
endif
