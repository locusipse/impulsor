# The terminal backend interface, the ownership guard and the scripted fake (architecture 3.3).
impulsor_add_module(backend
  LAYER domain
  DOMAIN backend
  INTERFACES backend.cppm
  SOURCES backend.cpp
  ENGINE_FREE)

if(NOT IMPULSOR_LIBRARY_ONLY)
  add_subdirectory(herdr)
endif()
