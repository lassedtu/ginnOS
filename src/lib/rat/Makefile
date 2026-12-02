LIB  := rat
SRCS := archive.c db.c info.c install.c open.c query.c remove.c txn.c util.c
LIBS := conf

# zlib comes from its port in the sysroot. without it (make PORTS=) there
# is no librat, and no rat.
SYSROOT := $(BUILD_ROOT)/sysroot
EXTRA_CFLAGS := -idirafter $(SYSROOT)/usr/include

ifeq ($(wildcard $(SYSROOT)/usr/include/zlib.h),)
.PHONY: all print-srcs
all:
	@echo "librat: not built (no zlib in the sysroot; build the zlib port)"
print-srcs:
	@echo $(SRCS)
else
include ../lib.mk
endif
