# The run viewer of `impulsor view` (design 3.10): an overview of runs, and each run's lanes, countdown and notes,
# live or replayed. It only reads.
planar_impulsor_add_module(viewer
  LAYER domain
  DOMAIN viewer
  INTERFACES viewer.cppm
  SOURCES viewer.cpp
  DEPS planar_impulsor::store centurion_engine::store
  PRIVATE_DEPS planar_impulsor::evidence glaze::glaze ftxui::component ftxui::dom ftxui::screen
  TEST_DEPS centurion_engine::runtime)
