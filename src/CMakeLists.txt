# First-party targets. Libraries come before the domains and commands that use
# them. Module names are prompter.<domain>[.<name>]; see docs/design.md for the
# components.

add_subdirectory(store)
add_subdirectory(evidence)
add_subdirectory(viewer)
add_subdirectory(backend)
add_subdirectory(host/codex)
add_subdirectory(host/claude)
add_subdirectory(activities)
add_subdirectory(scenario)

add_subdirectory(cmds/prompter)
