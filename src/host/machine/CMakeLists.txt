# What the campaign steps and prechecks read and change on the machine (architecture 3.13, R13, R21): the process table,
# the agents' trust and plugin settings, and fixture snapshots.
impulsor_add_module(host_machine
  LAYER domain
  DOMAIN host
  INTERFACES machine.cppm
  SOURCES machine.cpp
  PRIVATE_DEPS glaze::glaze impulsor::digest
  TEST_DEPS glaze::glaze
  ENGINE_FREE)
