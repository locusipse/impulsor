# The herdr terminal backend, over herdr's socket API (design 3.3).
herdr_prompter_add_module(backend_herdr
  LAYER domain
  DOMAIN backend
  INTERFACES herdr.cppm
  SOURCES herdr.cpp socket.cpp
  DEPS herdr_prompter::backend
  PRIVATE_DEPS glaze::glaze
  TEST_DEPS glaze::glaze)

# herdr's own API schema, which the contract tests check every request and response against (testdata/README.md).
if(TARGET herdr_prompter_backend_herdr_tests)
  target_compile_definitions(herdr_prompter_backend_herdr_tests
    PRIVATE PROMPTER_HERDR_TESTDATA="${CMAKE_CURRENT_SOURCE_DIR}/testdata")
endif()
