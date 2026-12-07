# The terminal backend interface, the ownership guard and the scripted fake (architecture 3.3).
impulsor_add_module(backend
  LAYER domain
  DOMAIN backend
  INTERFACES backend.cppm
  SOURCES backend.cpp)

add_subdirectory(herdr)
