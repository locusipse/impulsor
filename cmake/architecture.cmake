# Configure-time enforcement of the production dependency graph
# (centurion-engine docs/conventions/organization.md#dependency-direction, which this repo follows):
#
#   cmd / service / tool  ->  domain  ->  lib  ->  third-party
#
# - lib may depend only on other libs.
# - domain may depend on libs, on modules of its own domain, and on modules of
#   another domain only when declared with impulsor_allow_domain_dependency()
#   (the declarations are in src/CMakeLists.txt, next to the add_subdirectory
#   calls).
# - cmd, service and tool may depend on domains and libs, never on each other.
# - The graph of registered targets must be acyclic.
#
# Targets are registered by the helpers in targets.cmake. Test targets are not
# registered: they may compose modules across boundaries, but production
# targets must never link them (checked below).
#
# A module marked ENGINE_FREE (the terminal library) must not use
# centurion-engine at all; _impulsor_check_engine_free() below states the rule.

include_guard(GLOBAL)

set(_hp_layers lib domain cmd service tool)

function(impulsor_register_target target layer)
  if(NOT layer IN_LIST _hp_layers)
    message(FATAL_ERROR "impulsor_register_target(${target}): unknown layer '${layer}'")
  endif()
  set_property(GLOBAL APPEND PROPERTY IMPULSOR_ARCH_TARGETS "${target}")
  set_property(TARGET "${target}" PROPERTY IMPULSOR_LAYER "${layer}")
endfunction()

function(impulsor_register_test_target target)
  set_property(GLOBAL APPEND PROPERTY IMPULSOR_TEST_TARGETS "${target}")
endfunction()

# Declare that modules of domain <from> may depend on modules of domain <to>.
function(impulsor_allow_domain_dependency from to)
  set_property(GLOBAL APPEND PROPERTY IMPULSOR_ALLOWED_DOMAIN_EDGES "${from}->${to}")
endfunction()

# The real target a link item names: unwraps $<LINK_ONLY:x>, then maps an ALIAS
# target (impulsor::backend) to the target it aliases (impulsor_backend).
# Anything else (a generator expression, a plain library name) is returned
# unchanged.
function(_impulsor_resolve dep out_var)
  if(dep MATCHES "^\\$<LINK_ONLY:([^$<>]+)>$")
    set(dep "${CMAKE_MATCH_1}")
  endif()
  if(dep AND TARGET "${dep}")
    get_target_property(aliased "${dep}" ALIASED_TARGET)
    if(aliased)
      set(dep "${aliased}")
    endif()
  endif()
  set(${out_var} "${dep}" PARENT_SCOPE)
endfunction()

# Direct first-party dependencies of <target>, from both its link and usage
# requirements. Edges written as aliases (impulsor::backend) count as edges to
# the aliased target. Fails on generator expressions naming first-party
# targets, because they cannot be evaluated reliably at configure time.
function(_impulsor_direct_deps target registered tests out_var)
  get_target_property(link "${target}" LINK_LIBRARIES)
  get_target_property(iface "${target}" INTERFACE_LINK_LIBRARIES)
  set(result "")
  foreach(dep IN LISTS link iface)
    if(NOT dep OR dep MATCHES "-NOTFOUND$")
      continue()
    endif()
    # A PRIVATE dependency of a static library propagates as $<LINK_ONLY:dep>
    # and first-party edges are written as aliases; both are plain production
    # edges.
    _impulsor_resolve("${dep}" dep)
    if(dep MATCHES "\\$<")
      foreach(candidate IN LISTS registered tests)
        string(REGEX REPLACE "^impulsor_" "impulsor::" alias "${candidate}")
        if(dep MATCHES "(^|[^A-Za-z0-9_])(${candidate}|${alias})([^A-Za-z0-9_]|$)")
          message(FATAL_ERROR "Architecture: ${target} links '${dep}'. Generator expressions on first-party targets cannot be checked; link the target directly.")
        endif()
      endforeach()
      continue()
    endif()
    if(dep IN_LIST tests)
      message(FATAL_ERROR "Architecture: production target ${target} depends on test target ${dep}.")
    endif()
    if(dep IN_LIST registered)
      list(APPEND result "${dep}")
    endif()
  endforeach()
  list(REMOVE_DUPLICATES result)
  set(${out_var} "${result}" PARENT_SCOPE)
endfunction()

# Fails the configure when an ENGINE_FREE module reaches centurion-engine.
# For the module and for its colocated test target:
#   (a) the transitive closure of LINK_LIBRARIES and INTERFACE_LINK_LIBRARIES,
#       with aliases resolved, names no centurion_engine::* or centurion_engine_*
#       item, no target whose sources live under extern/centurion-engine, no
#       generator expression that mentions centurion, and no *registered*
#       target that is not itself ENGINE_FREE. Other generator expressions are
#       skipped; unregistered targets (vendored zstd, glaze, Catch2) are third
#       party and pass.
#   (b) the same walk starts from the test target, so TEST_DEPS are covered.
#   (c) the module's own directory (not recursive) has no *.cppm, *.cpp or
#       *.t.cpp line that imports, includes or names centurion.
function(_impulsor_check_engine_free target registered)
  set(errors "")
  set(roots "${target}")
  get_target_property(test_target "${target}" IMPULSOR_TEST_TARGET)
  if(test_target)
    list(APPEND roots "${test_target}")
  endif()

  foreach(root IN LISTS roots)
    set(visited "${root}")
    set(queue "${root}")
    while(queue)
      list(POP_FRONT queue current)
      get_target_property(link "${current}" LINK_LIBRARIES)
      get_target_property(iface "${current}" INTERFACE_LINK_LIBRARIES)
      foreach(raw IN LISTS link iface)
        if(NOT raw OR raw MATCHES "-NOTFOUND$")
          continue()
        endif()
        _impulsor_resolve("${raw}" dep)
        if(dep MATCHES "\\$<")
          if(dep MATCHES "centurion")
            list(APPEND errors "${root}: ${current} links '${raw}', a generator expression naming centurion")
          endif()
          continue()
        endif()
        if(dep MATCHES "^centurion_engine(::|_)")
          list(APPEND errors "${root}: ${current} links ${dep}")
          continue()
        endif()
        if(NOT TARGET "${dep}")
          continue()
        endif()
        get_target_property(source_dir "${dep}" SOURCE_DIR)
        # The parent can provide the pinned Glaze package from the engine's vendor tree. Its verified alias
        # is the only exception to the source directory check. Still traverse its links as for any library.
        if(source_dir AND source_dir MATCHES "^${PROJECT_SOURCE_DIR}/extern/centurion-engine(/|$)"
           AND NOT dep STREQUAL "${_impulsor_reused_glaze_target}")
          list(APPEND errors "${root}: ${current} links ${dep}, built from the engine in ${source_dir}")
          continue()
        endif()
        if(dep IN_LIST registered)
          get_target_property(free "${dep}" IMPULSOR_ENGINE_FREE)
          if(NOT free)
            list(APPEND errors "${root}: ${current} links ${dep}, which is not ENGINE_FREE")
          endif()
        endif()
        if(NOT dep IN_LIST visited)
          list(APPEND visited "${dep}")
          list(APPEND queue "${dep}")
        endif()
      endforeach()
    endwhile()
  endforeach()

  get_target_property(source_dir "${target}" SOURCE_DIR)
  file(GLOB unit_files "${source_dir}/*.cppm" "${source_dir}/*.cpp")
  foreach(file IN LISTS unit_files)
    file(STRINGS "${file}" hits REGEX
      "^[ \t]*(export[ \t]+)?import[ \t]+centurion|#include.*centurion|centurion::")
    if(hits)
      list(GET hits 0 first)
      list(APPEND errors "${file} names centurion: ${first}")
    endif()
  endforeach()

  if(errors)
    list(JOIN errors "\n  " joined)
    message(FATAL_ERROR "Architecture: ENGINE_FREE target ${target} is not engine-free:\n  ${joined}")
  endif()
endfunction()

function(impulsor_check_architecture)
  get_property(registered GLOBAL PROPERTY IMPULSOR_ARCH_TARGETS)
  get_property(tests GLOBAL PROPERTY IMPULSOR_TEST_TARGETS)
  get_property(allowed GLOBAL PROPERTY IMPULSOR_ALLOWED_DOMAIN_EDGES)
  set(errors "")

  foreach(target IN LISTS registered)
    get_target_property(layer "${target}" IMPULSOR_LAYER)
    _impulsor_direct_deps("${target}" "${registered}" "${tests}" deps)
    set(_deps_${target} "${deps}")

    foreach(dep IN LISTS deps)
      get_target_property(dep_layer "${dep}" IMPULSOR_LAYER)
      set(ok FALSE)
      if(layer STREQUAL "lib")
        if(dep_layer STREQUAL "lib")
          set(ok TRUE)
        endif()
      elseif(layer STREQUAL "domain")
        if(dep_layer STREQUAL "lib")
          set(ok TRUE)
        elseif(dep_layer STREQUAL "domain")
          get_target_property(from_domain "${target}" IMPULSOR_DOMAIN)
          get_target_property(to_domain "${dep}" IMPULSOR_DOMAIN)
          if(from_domain STREQUAL to_domain OR "${from_domain}->${to_domain}" IN_LIST allowed)
            set(ok TRUE)
          endif()
        endif()
      else() # cmd, service, tool
        if(dep_layer STREQUAL "lib" OR dep_layer STREQUAL "domain")
          set(ok TRUE)
        endif()
      endif()
      if(NOT ok)
        list(APPEND errors "${target} (${layer}) -> ${dep} (${dep_layer})")
      endif()
    endforeach()
  endforeach()

  if(errors)
    list(JOIN errors "\n  " joined)
    message(FATAL_ERROR "Architecture: forbidden production dependencies:\n  ${joined}")
  endif()

  # Cycle detection: repeatedly remove targets that have no remaining
  # dependencies or no remaining dependents. Whatever is left lies on a cycle
  # (targets merely upstream or downstream of a cycle are trimmed away).
  set(remaining "${registered}")
  set(progress TRUE)
  while(remaining AND progress)
    set(progress FALSE)
    set(next "")
    set(depended_on "")
    foreach(target IN LISTS remaining)
      list(APPEND depended_on ${_deps_${target}})
    endforeach()
    foreach(target IN LISTS remaining)
      set(has_deps FALSE)
      foreach(dep IN LISTS _deps_${target})
        if(dep IN_LIST remaining)
          set(has_deps TRUE)
          break()
        endif()
      endforeach()
      if(has_deps AND target IN_LIST depended_on)
        list(APPEND next "${target}")
      else()
        set(progress TRUE)
      endif()
    endforeach()
    set(remaining "${next}")
  endwhile()
  if(remaining)
    list(JOIN remaining ", " joined)
    message(FATAL_ERROR "Architecture: dependency cycle among: ${joined}")
  endif()

  list(LENGTH registered count)
  message(STATUS "Architecture: ${count} production targets checked")

  set(engine_free_count 0)
  foreach(target IN LISTS registered)
    get_target_property(free "${target}" IMPULSOR_ENGINE_FREE)
    if(free)
      _impulsor_check_engine_free("${target}" "${registered}")
      math(EXPR engine_free_count "${engine_free_count} + 1")
    endif()
  endforeach()
  message(STATUS "Architecture: ${engine_free_count} engine-free targets checked")
endfunction()
