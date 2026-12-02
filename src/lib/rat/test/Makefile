TEST         := rat
SRCS         := rat_test.c tarball.c testutil.c
LIB_SRCS     := $(addprefix ../,archive.c db.c info.c install.c open.c query.c remove.c txn.c \
                util.c) ../../../libc/src/sha2.c
LIBS         := conf
EXTRA_CFLAGS := -I.. -iquote ../../../libc/include
HOST_LDLIBS  := -lz
include ../../host-test.mk
