# ports: programs from other projects, built with the ginnOS toolchain
# (tools/toolchain/build.sh) and put into the image.
#
# a port is a script, ports/<name>/build.sh, called with the cross prefix,
# a source cache, a work folder, a root folder and the sysroot. it fetches
# a pinned source into the cache (build/sources/<name>, which make clean
# keeps), builds it in the work folder, and puts the files for the image
# into the root folder (bin/, usr/share/...). the image gets the root
# folders after our own programs; a file that both have stops the build.
# a port with a package.conf is a rat package and not in the image (see
# mk/packages.mk).
# a library (SDL) installs its headers and archive into the sysroot
# (usr/include, usr/lib), where the ports after it find them.
#
# PORTS lists the ports to build. mbedtls is a library (TLS for fetch and
# curl, which are built after it); ca-certificates is the list of
# authorities TLS trusts; zlib is a library (gzip, for rat). lua, the
# demo of sdl3 and the self test of mbedtls are rat packages. PORTS=
# builds none (the image then has no ls, cat and the other Unix tools,
# which sbase gives, no curl, no rat, and fetch has no https). sdl3 and
# curl need cmake on the build host.

.PHONY: ports

PORTS         ?= sbase lua sdl3 mbedtls ca-certificates curl zlib
TOOLCHAIN_BIN ?= $(abspath tools/toolchain/prefix/bin)
PORT_CROSS    := $(TOOLCHAIN_BIN)/$(ARCH)-ginnos-
PORTS_DIR     := $(BUILD_DIR)/ports
PORT_SOURCES  := $(abspath build/sources)
PORT_STAMPS   := $(foreach p,$(PORTS),$(PORTS_DIR)/$(p).done)

ports: $(PORT_STAMPS)

# the other files of a port (patches, sources of its own)
$(foreach p,$(PORTS),$(eval $(PORTS_DIR)/$(p).done: $(shell find ports/$(p) -type f)))

# a port that uses the library of another port is built after it
PORT_NEEDS_curl := mbedtls
$(foreach p,$(PORTS),$(eval $(PORTS_DIR)/$(p).done: \
    $(foreach n,$(PORT_NEEDS_$(p)),$(PORTS_DIR)/$(n).done)))

# a port builds again when one of its files or the sysroot changes. its output
# goes to build/<arch>/ports/<name>.log; on an error make shows the end.
$(PORTS_DIR)/%.done: ports/%/build.sh $(SYSROOT_STAMP)
	@test -x $(PORT_CROSS)gcc || { \
		echo "the ports need the ginnOS toolchain ($(PORT_CROSS)gcc)."; \
		echo "build it once with tools/toolchain/build.sh $(ARCH) (about 20 minutes),"; \
		echo "or build without the ports: make PORTS="; \
		exit 1; }
	@mkdir -p $(PORTS_DIR)
	@echo "port: $*"
	+@MAKE="$(MAKE)" ./ports/$*/build.sh $(PORT_CROSS) $(PORT_SOURCES)/$* \
		$(abspath $(PORTS_DIR)/$*/work) $(abspath $(PORTS_DIR)/$*/root) $(SYSROOT) \
		> $(PORTS_DIR)/$*.log 2>&1 || { \
		tail -n 20 $(PORTS_DIR)/$*.log; \
		echo "port $*: failed (the whole output is in $(PORTS_DIR)/$*.log)"; \
		exit 1; }
	@tail -n 1 $(PORTS_DIR)/$*.log
	@touch $@
