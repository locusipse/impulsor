# Convenience entry points over the CMake presets. CMake owns the build graph;
# these targets only choose a preset and sequence the gates.

PRESET ?= debug
BUILD_DIR := build/$(PRESET)

.DEFAULT_GOAL := help
.PHONY: help git-setup configure build test test-all fmt fmt-check cpp-lint doc-lint release clean

help:
	@printf '%s\n' \
	  'impulsor developer commands (PRESET=debug|asan|tsan|release, default debug):' \
	  '  git-setup  Stop Git converting vendor/ line endings in this clone (configure runs it)' \
	  '  configure  Configure the preset (re-run after changing presets or toolchains)' \
	  '  build      Build all targets' \
	  '  test       Build, run unit tests, verify test discovery and the tagged-checkout build of libghostty-vt' \
	  '  test-all   Full pre-PR gate: test + fmt-check + doc-lint' \
	  '  fmt        Format first-party sources in place' \
	  '  fmt-check  Fail if first-party sources are not formatted' \
	  '  cpp-lint   Advisory clang-tidy over first-party sources' \
	  '  doc-lint   Doxygen documentation lint (gate)' \
	  '  release    Release archive and checksums for this platform, in dist/' \
	  '  clean      Remove the preset build directory'

# Vendored packages' own .gitattributes can make Git report their files as
# modified; see vendor/README.md. Idempotent, so every configure runs it.
git-setup:
	@scripts/git-vendor-attributes.sh

# Order-only, so the phony git-setup never forces a reconfigure.
$(BUILD_DIR)/build.ninja: | git-setup
	cmake --preset $(PRESET)

configure: git-setup
	cmake --preset $(PRESET)

build: $(BUILD_DIR)/build.ninja
	cmake --build --preset $(PRESET)

test: build
	ctest --preset $(PRESET) -L unit
	scripts/check-test-discovery.sh $(PRESET)
	scripts/test-ghostty-vt-tagged-checkout.sh $(PRESET)
	cmake -P scripts/test-zig-license.cmake

# Integration suites are labelled "integration"; add their run here once the
# first suite exists so the full gate covers them.
test-all: test fmt-check doc-lint

fmt: $(BUILD_DIR)/build.ninja
	cmake --build --preset $(PRESET) --target format

fmt-check: $(BUILD_DIR)/build.ninja
	cmake --build --preset $(PRESET) --target format-check

cpp-lint: build
	cmake --build --preset $(PRESET) --target tidy

release:
	scripts/release.sh $(TAG)

doc-lint:
	doxygen Doxyfile.lint

clean:
	rm -rf $(BUILD_DIR)
