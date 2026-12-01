# Convenience entry points over the CMake presets. CMake owns the build graph;
# these targets only choose a preset and sequence the gates.

PRESET ?= debug
BUILD_DIR := build/$(PRESET)

.DEFAULT_GOAL := help
.PHONY: help configure build test test-all fmt fmt-check cpp-lint doc-lint manifest-check release clean

help:
	@printf '%s\n' \
	  'herdr-prompter developer commands (PRESET=debug|asan|tsan|release, default debug):' \
	  '  configure  Configure the preset (re-run after changing presets or toolchains)' \
	  '  build      Build all targets' \
	  '  test       Build, run unit tests, verify test discovery' \
	  '  test-all   Full pre-PR gate: test + fmt-check + doc-lint' \
	  '  fmt        Format first-party sources in place' \
	  '  fmt-check  Fail if first-party sources are not formatted' \
	  '  cpp-lint   Advisory clang-tidy over first-party sources' \
	  '  doc-lint   Doxygen documentation lint (gate)' \
	  '  manifest-check  herdr-plugin.toml version matches the project (gate)' \
	  '  release    Release archive and checksums for this platform, in dist/' \
	  '  clean      Remove the preset build directory'

$(BUILD_DIR)/build.ninja:
	cmake --preset $(PRESET)

configure:
	cmake --preset $(PRESET)

build: $(BUILD_DIR)/build.ninja
	cmake --build --preset $(PRESET)

test: build
	ctest --preset $(PRESET) -L unit
	scripts/check-test-discovery.sh $(PRESET)

# Integration suites are labelled "integration"; add their run here once the
# first suite exists so the full gate covers them.
test-all: test fmt-check doc-lint manifest-check

fmt: $(BUILD_DIR)/build.ninja
	cmake --build --preset $(PRESET) --target format

fmt-check: $(BUILD_DIR)/build.ninja
	cmake --build --preset $(PRESET) --target format-check

cpp-lint: build
	cmake --build --preset $(PRESET) --target tidy

manifest-check:
	scripts/check-manifest-version.sh

release:
	scripts/release.sh $(TAG)

doc-lint:
	doxygen Doxyfile.lint

clean:
	rm -rf $(BUILD_DIR)
