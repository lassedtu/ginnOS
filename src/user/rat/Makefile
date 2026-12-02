PROG := rat
SRCS := main.c change.c query.c repo.c output.c
LIBS := rat conf

# zlib, mbedtls and curl come from their ports in the sysroot, like
# librat. without them (make PORTS=) there is no rat. libcurl comes before
# mbedtls, which it uses.
SYSROOT := $(BUILD_ROOT)/sysroot
NEEDS := $(addprefix $(SYSROOT)/usr/lib/,libcurl.a libmbedtls.a libmbedx509.a libmbedcrypto.a \
           libz.a)
ifneq ($(words $(wildcard $(NEEDS))),$(words $(NEEDS)))
.PHONY: all
all:
	@echo "rat: not built (no zlib, mbedtls or curl in the sysroot; build the ports)"
else
EXTRA_CFLAGS := -idirafter $(SYSROOT)/usr/include
EXTRA_LIBS := $(NEEDS)
include ../program.mk
endif
