# The terminal backend interface, the ownership guard and the scripted fake (design 3.3).
planar_impulsor_add_module(backend
  LAYER domain
  DOMAIN backend
  INTERFACES backend.cppm
  SOURCES backend.cpp)

add_subdirectory(herdr)
