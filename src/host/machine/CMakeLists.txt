# What the campaign steps and prechecks read and change on the machine (design 3.13, R13, R21): the process table,
# the agents' trust and plugin settings, and fixture snapshots.
planar_impulsor_add_module(host_machine
  LAYER domain
  DOMAIN host
  INTERFACES machine.cppm
  SOURCES machine.cpp
  PRIVATE_DEPS glaze::glaze centurion_engine::crypto
  TEST_DEPS glaze::glaze)
