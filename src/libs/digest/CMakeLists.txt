# A local SHA-256 (FIPS 180-4), so the host readers and the driver need not link the engine's crypto (architecture 5.2).
impulsor_add_module(digest
  LAYER lib
  INTERFACES digest.cppm
  SOURCES digest.cpp
  ENGINE_FREE)
