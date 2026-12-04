TEST         := rat
SRCS         := rat_test.c depends_test.c index_test.c repo_test.c signature_test.c signer.c tarball.c \
                testutil.c upgrade_test.c version_test.c
LIB_SRCS     := $(addprefix ../,archive.c db.c depends.c download.c index.c info.c install.c open.c \
                query.c remove.c repo.c signature.c txn.c util.c version.c) ../../../libc/src/sha2.c
LIBS         := conf

# mbedtls for the host, from the source that the mbedtls port fetched
# (build/sources/mbedtls), built one time into build/host-test/mbedtls.
# the keys in keys/ are for the tests only.
MBEDTLS_VERSION := $(shell sed -n 's/^MBEDTLS_VERSION="\(.*\)"/\1/p' ../../../../ports/mbedtls/build.sh)
MBEDTLS_TAR     := ../../../../build/sources/mbedtls/mbedtls-$(MBEDTLS_VERSION).tar.bz2
MBEDTLS_HOST    := ../../../../build/host-test/mbedtls
MBEDTLS_LIB     := $(MBEDTLS_HOST)/library/libmbedcrypto.a

EXTRA_CFLAGS := -I.. -iquote ../../../libc/include -I$(MBEDTLS_HOST)/include
HOST_LDLIBS  := -lz -lcurl $(MBEDTLS_LIB)
HOST_DEPS    := $(MBEDTLS_LIB)
include ../../host-test.mk

$(MBEDTLS_LIB): $(MBEDTLS_TAR)
	rm -rf $(MBEDTLS_HOST)
	mkdir -p $(MBEDTLS_HOST)
	tar -xjf $(MBEDTLS_TAR) -C $(MBEDTLS_HOST) --strip-components 1
	$(MAKE) -s -C $(MBEDTLS_HOST)/library libmbedcrypto.a CC=$(HOST_CC) CFLAGS=-O2

$(MBEDTLS_TAR):
	@echo "rat test: $@ is missing; build the mbedtls port first (make ports)"; exit 1
