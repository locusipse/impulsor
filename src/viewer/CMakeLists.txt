# The run viewer of `prompter view` (design 3.10): an overview of runs, and each run's lanes, countdown and notes,
# live or replayed. It only reads.
herdr_prompter_add_module(viewer
  LAYER domain
  DOMAIN viewer
  INTERFACES viewer.cppm
  SOURCES viewer.cpp
  DEPS herdr_prompter::store centurion_engine::store
  PRIVATE_DEPS herdr_prompter::evidence glaze::glaze ftxui::component ftxui::dom ftxui::screen
  TEST_DEPS centurion_engine::runtime)
