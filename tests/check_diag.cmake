# check_diag.cmake — CTest wrapper for the negative fixtures (spec §7.7).
#
# A negative fixture must do BOTH of:
#   * exit with code 1 (compilation error — not a crash, not a usage error), and
#   * print EXPECT as a substring of its stderr (the listed diagnostic).
#
# Usage (wired up by the add_test() calls in CMakeLists.txt):
#   cmake -DKITEC=<path/to/kitec> -DINPUT=<fixture.kite> "-DEXPECT=<substr>" \
#         -P tests/check_diag.cmake

if(NOT DEFINED KITEC OR NOT DEFINED INPUT OR NOT DEFINED EXPECT)
  message(FATAL_ERROR
    "usage: cmake -DKITEC=<kitec> -DINPUT=<file.kite> \"-DEXPECT=<substring>\" -P check_diag.cmake")
endif()

# Run the compiler; stdout (tokens/AST dumps) is irrelevant here, stderr is
# where diagnostics go (spec §6.1).
execute_process(
  COMMAND "${KITEC}" --check "${INPUT}"
  OUTPUT_VARIABLE diag_stdout
  ERROR_VARIABLE  diag_stderr
  RESULT_VARIABLE rc)

# (a) exactly exit code 1: 0 would mean the bug compiled; 2+ would mean a
#     usage/IO error or a crash — none of those are the listed diagnostic.
if(NOT rc EQUAL 1)
  message(FATAL_ERROR
    "expected exit code 1, got ${rc}\n--- stderr ---\n${diag_stderr}")
endif()

# (b) the diagnostic text itself, filename-agnostically (EXPECT never
#     includes the fixture path prefix).
string(FIND "${diag_stderr}" "${EXPECT}" pos)
if(pos LESS 0)
  message(FATAL_ERROR
    "stderr does not contain '${EXPECT}':\n--- stderr ---\n${diag_stderr}")
endif()
