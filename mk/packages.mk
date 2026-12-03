# rat packages and the repository
#
# make packages packs each port that has a package.conf
# (ports/<name>/package.conf) into build/<arch>/packages/ with
# tools/rat/mkpkg.py. a package is built again when its port is.
#
# make repo adds index.conf and its signature (tools/rat/mkindex.py,
# tools/rat/sign.sh) with the key RAT_KEY, so the folder is a repository.
# make publish puts it on the GitHub release packages-<arch>
# (tools/rat/publish.sh).

.PHONY: packages repo publish

PACKAGES_DIR  := $(BUILD_DIR)/packages
PACKAGE_PORTS := $(foreach p,$(PORTS),$(if $(wildcard ports/$(p)/package.conf),$(p)))
PACKAGE_STAMPS := $(foreach p,$(PACKAGE_PORTS),$(PACKAGES_DIR)/$(p).done)
RAT_KEY       ?= $(HOME)/.config/ginnos/rat-signing-key.pem

packages: $(PACKAGE_STAMPS)

$(PACKAGES_DIR)/%.done: $(PORTS_DIR)/%.done ports/%/package.conf tools/rat/mkpkg.py
	@mkdir -p $(PACKAGES_DIR)
	$(PYTHON) -I tools/rat/mkpkg.py ports/$* $(PORTS_DIR)/$*/root $(ARCH) $(PACKAGES_DIR)
	@touch $@

repo: packages
	$(PYTHON) -I tools/rat/mkindex.py $(PACKAGES_DIR) $(ARCH) $(RAT_SEQUENCE)
	sh tools/rat/sign.sh $(PACKAGES_DIR)/index.conf $(RAT_KEY)

publish: repo
	sh tools/rat/publish.sh $(PACKAGES_DIR) $(ARCH)
