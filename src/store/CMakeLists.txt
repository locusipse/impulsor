# planar-impulsor's own tables, as a migration series in the engine's database file (engine ADR-0005, gap G6).
planar_impulsor_add_module(store
  LAYER domain
  DOMAIN store
  INTERFACES store.cppm
  SOURCES store.cpp
  DEPS centurion_engine::store
  PRIVATE_DEPS SQLite::SQLite3
  TEST_DEPS centurion_engine::runtime)
