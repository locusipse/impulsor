# The Claude Code host reader (design 3.4, v2): hook events from a spool, and turns from the transcript.
planar_impulsor_add_module(host_claude
  LAYER domain
  DOMAIN host
  INTERFACES claude.cppm
  SOURCES claude.cpp
  PRIVATE_DEPS glaze::glaze centurion_engine::crypto
  TEST_DEPS glaze::glaze)
