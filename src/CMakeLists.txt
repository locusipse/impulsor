# First-party targets. Libraries come before the domains and commands that use
# them. Module names are impulsor.<domain>[.<name>]; see the architecture
# document (products: impulsor/architecture/architecture.md) for the
# components. Domain edges are declared at the end of this file.

add_subdirectory(libs/digest)
if(NOT IMPULSOR_LIBRARY_ONLY)
  add_subdirectory(store)
  add_subdirectory(evidence)
  add_subdirectory(viewer)
endif()
add_subdirectory(backend)
if(NOT IMPULSOR_LIBRARY_ONLY)
  add_subdirectory(host/codex)
  add_subdirectory(host/claude)
endif()
add_subdirectory(host/machine)
# The probe is a program the pseudo-terminal and local-host tests start; only they use it, so it is built with them.
if(IMPULSOR_VT AND NOT IMPULSOR_LIBRARY_ONLY)
  add_subdirectory(tools/session_probe)
endif()
add_subdirectory(session)

impulsor_allow_domain_dependency(session backend)
impulsor_allow_domain_dependency(session host)

if(IMPULSOR_LIBRARY_ONLY)
  return()
endif()

add_subdirectory(driver)
add_subdirectory(activities)
add_subdirectory(scenario)

add_subdirectory(cmds/impulsor)

# Domain edges. A domain may depend on another domain only when declared here;
# cmake/architecture.cmake checks every other edge.
impulsor_allow_domain_dependency(driver backend)
impulsor_allow_domain_dependency(driver session)
impulsor_allow_domain_dependency(driver host)
impulsor_allow_domain_dependency(activities driver)
impulsor_allow_domain_dependency(evidence store)
impulsor_allow_domain_dependency(viewer store)
impulsor_allow_domain_dependency(viewer evidence)
