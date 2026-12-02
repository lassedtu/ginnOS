# rat packages: make packages packs each port that has a package.conf
# (ports/<name>/package.conf) into build/<arch>/packages/, with
# tools/rat/mkpkg.py. a package is built again when its port is.

.PHONY: packages

PACKAGES_DIR  := $(BUILD_DIR)/packages
PACKAGE_PORTS := $(foreach p,$(PORTS),$(if $(wildcard ports/$(p)/package.conf),$(p)))
PACKAGE_STAMPS := $(foreach p,$(PACKAGE_PORTS),$(PACKAGES_DIR)/$(p).done)

packages: $(PACKAGE_STAMPS)

$(PACKAGES_DIR)/%.done: $(PORTS_DIR)/%.done ports/%/package.conf tools/rat/mkpkg.py
	@mkdir -p $(PACKAGES_DIR)
	$(PYTHON) -I tools/rat/mkpkg.py ports/$* $(PORTS_DIR)/$*/root $(ARCH) $(PACKAGES_DIR)
	@touch $@
