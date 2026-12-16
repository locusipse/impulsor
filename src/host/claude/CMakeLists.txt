# The Claude Code host reader: hook events from a spool, and turns from the transcript.
impulsor_add_module(host_claude
  LAYER domain
  DOMAIN host
  INTERFACES claude.cppm
  SOURCES claude.cpp
  PRIVATE_DEPS glaze::glaze impulsor::digest
  TEST_DEPS glaze::glaze
  ENGINE_FREE)
