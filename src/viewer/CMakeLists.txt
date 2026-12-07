# The run viewer of `impulsor view` (architecture 3.10): an overview of runs, and each run's lanes, countdown and notes,
# live or replayed. It only reads.
impulsor_add_module(viewer
  LAYER domain
  DOMAIN viewer
  INTERFACES viewer.cppm
  SOURCES viewer.cpp
  DEPS impulsor::store centurion_engine::store
  PRIVATE_DEPS impulsor::evidence glaze::glaze ftxui::component ftxui::dom ftxui::screen
  TEST_DEPS centurion_engine::runtime)
