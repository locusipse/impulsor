# A scripted program for the pseudo-terminal and local-host tests: it prints what its arguments say, reads what a test
# types and reports it. Standard library and POSIX only. A tool is not installed; tests get its path from
# IMPULSOR_SESSION_PROBE (src/session/pty/CMakeLists.txt).
impulsor_add_executable(impulsor_session_probe
  LAYER tool
  ENTRY main.cpp)
