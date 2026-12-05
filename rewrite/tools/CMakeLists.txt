# --------------------------------------------------------------------------- #
# The development tools' support library, and the tools themselves (plan L0 step 8, §5 constraint 11: every tool of this tree is C++).
#
# odl_devkit is SHA-256, JSON, inflate/gzip/tar/zip, text helpers with the semantics of the scripts they replace, big integers and exact rationals (group C6) and process spawning, written for this tree.  It links
# NOTHING of the modules (odl::...), so that a generator can never share code with the thing it checks; tools/devkit/include is its whole surface.
#
# A tool is tools/<stem>.cpp, one function `run(argv, streams)` and a main.  It is compiled twice where something needs it before the build can
# build it (tools/fetch.cpp: cmake/OdlBuildHostTool.cmake, at configure time) and as an OBJECT library with its main left out
# (ODL_TOOL_NO_MAIN), which the tests link and call in-process on synthetic trees.

add_library(odl_devkit STATIC
  devkit/src/tool.cpp devkit/src/text.cpp devkit/src/pyfmt.cpp devkit/src/sha256.cpp devkit/src/json.cpp
  devkit/src/inflate.cpp devkit/src/archive.cpp devkit/src/fs.cpp devkit/src/process.cpp devkit/src/pytext.cpp devkit/src/bigint.cpp devkit/src/rational.cpp devkit/src/decimal.cpp devkit/src/pymath.cpp)
target_include_directories(odl_devkit PUBLIC devkit/include)
target_compile_features(odl_devkit PUBLIC cxx_std_20)
target_link_libraries(odl_devkit PRIVATE odl_warnings)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(odl_devkit PRIVATE -ffp-contract=off)
endif()

add_library(odl_tool_fetch OBJECT fetch.cpp)
target_compile_definitions(odl_tool_fetch PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_include_directories(odl_tool_fetch PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(odl_tool_fetch PUBLIC odl_devkit PRIVATE odl_warnings)

# The derivative of GFZ's Kp/ap/F10.7 file that the tree vendors (plan L0 step 8, group C1b; tools/gfz_derive.hpp says why): `gfz_derive <the pinned
# upstream file> <output>` reproduces it, and the object library is what the tests call in-process.
add_library(odl_tool_gfz_derive OBJECT gfz_derive.cpp)
target_compile_definitions(odl_tool_gfz_derive PUBLIC ODL_TOOL_NO_MAIN)
target_include_directories(odl_tool_gfz_derive PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(odl_tool_gfz_derive PUBLIC odl_devkit PRIVATE odl_warnings)

add_executable(gfz_derive gfz_derive.cpp)
target_link_libraries(gfz_derive PRIVATE odl_devkit odl_warnings)

# NOTICE, generated from the manifest (plan L0 step 8, group C2; tools/notice.cpp): `notice` writes it, `notice --check` is ci.sh's gate 6, the target
# `regenerate_notice` is the one command that rewrites the committed file, and the object library is what the tests call in-process.
add_library(odl_tool_notice OBJECT notice.cpp)
target_compile_definitions(odl_tool_notice PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_include_directories(odl_tool_notice PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(odl_tool_notice PUBLIC odl_devkit PRIVATE odl_warnings)

add_executable(notice notice.cpp)
target_compile_definitions(notice PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(notice PRIVATE odl_devkit odl_warnings)

add_custom_target(regenerate_notice
  COMMAND notice --root "${CMAKE_SOURCE_DIR}"
  COMMENT "NOTICE: written from the manifest and the pinned archives"
  VERBATIM)

# The specification coverage checker (plan L0 step 8, group C3; tools/speccheck.cpp): `speccheck` is ci.sh's gate 7, and the object library is what the tests call in-process
# (the three ctests that were scripts, tests/CMakeLists.txt, and the real tree).
add_library(odl_tool_speccheck OBJECT speccheck.cpp)
target_compile_definitions(odl_tool_speccheck PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_include_directories(odl_tool_speccheck PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(odl_tool_speccheck PUBLIC odl_devkit PRIVATE odl_warnings)

add_executable(speccheck speccheck.cpp)
target_compile_definitions(speccheck PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(speccheck PRIVATE odl_devkit odl_warnings)

# The budget-row arithmetic checker (plan L0 step 8, group C4; tools/budgetcheck.cpp): `budgetcheck` is ci.sh's gate 8 and the ctest budget.arithmetic, and the object library is what the
# tests call in-process.  Its arithmetic is the replaced script's, operation for operation (the same libm, nothing fused), so no multiplication is contracted into a fused one.
add_library(odl_tool_budgetcheck OBJECT budgetcheck.cpp)
target_compile_definitions(odl_tool_budgetcheck PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_include_directories(odl_tool_budgetcheck PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(odl_tool_budgetcheck PUBLIC odl_devkit PRIVATE odl_warnings)

add_executable(budgetcheck budgetcheck.cpp)
target_compile_definitions(budgetcheck PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(budgetcheck PRIVATE odl_devkit odl_warnings)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(odl_tool_budgetcheck PRIVATE -ffp-contract=off)
  target_compile_options(budgetcheck PRIVATE -ffp-contract=off)
endif()

# The checkers of groups C5 and C6 (plan L0 step 8; tools/constraint8.cpp, literaturecheck.cpp, unitcheck.cpp, rk_coefficients.cpp) and the two small checks that were script tests (tests/devtools/one_secular_pole.cpp,
# configure_is_current.cpp): each is an executable that ci.sh's gates 9, 10, 11 and 12 or a ctest runs (constraint8.result_only, rk_coefficients.check, tides.one_secular_pole, build.configure_is_current), and an object library with
# its main left out, which the tests call in-process on synthetic trees.
foreach(checker constraint8 literaturecheck unitcheck rk_coefficients)
  add_library(odl_tool_${checker} OBJECT ${checker}.cpp)
  target_compile_definitions(odl_tool_${checker} PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_include_directories(odl_tool_${checker} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(odl_tool_${checker} PUBLIC odl_devkit PRIVATE odl_warnings)

  add_executable(${checker} ${checker}.cpp)
  target_compile_definitions(${checker} PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_link_libraries(${checker} PRIVATE odl_devkit odl_warnings)
endforeach()
# The generators of group C7 (plan L0 step 8; tools/gradient_reference.cpp, forcemodel_fd_sizing.cpp, forcemodel_comparator_header.cpp, legendre_reference.cpp): the numbers the specifications freeze and
# the tests compare against, computed from the definitions by tools that do not use the code under test.  Each is an executable (the ctests gravity.gradient_reference_header_matches_its_generator,
# forcemodel.fd_sizing_reproduces, forcemodel.comparator_header_matches_its_generator and gravity.legendre_reference_header_matches_its_generator run it) and an object library with its main left out,
# which the tests call in-process.  The comparator's header and the sizing use the gradient tool's exact polynomials, and the comparator the sizing's Phi, as the replaced scripts imported one another: those executables
# take the objects of the tools they use.  No multiplication is contracted into a fused one: the sizing's floating point is the replaced script's, operation for operation.
foreach(gen gradient_reference forcemodel_fd_sizing forcemodel_comparator_header legendre_reference)
  add_library(odl_tool_${gen} OBJECT ${gen}.cpp)
  target_compile_definitions(odl_tool_${gen} PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_include_directories(odl_tool_${gen} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(odl_tool_${gen} PUBLIC odl_devkit PRIVATE odl_warnings)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odl_tool_${gen} PRIVATE -ffp-contract=off)
  endif()
endforeach()
add_executable(gradient_reference gradient_reference.cpp)
add_executable(forcemodel_fd_sizing forcemodel_fd_sizing.cpp $<TARGET_OBJECTS:odl_tool_gradient_reference>)
add_executable(forcemodel_comparator_header forcemodel_comparator_header.cpp $<TARGET_OBJECTS:odl_tool_gradient_reference> $<TARGET_OBJECTS:odl_tool_forcemodel_fd_sizing>)
add_executable(legendre_reference legendre_reference.cpp)
foreach(gen gradient_reference forcemodel_fd_sizing forcemodel_comparator_header legendre_reference)
  target_compile_definitions(${gen} PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_link_libraries(${gen} PRIVATE odl_devkit odl_warnings)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${gen} PRIVATE -ffp-contract=off)
  endif()
endforeach()

# The generators and sizing tools of group C8 (plan L0 step 8; tools/measmod_reference.cpp, measmod_fd_sizing.cpp, measmod_registry_facts.cpp, measmod_g5_select.cpp, measmod_height_sensitivity.cpp): the numbers
# SPEC-measmod.md freezes and the tests compare against, from tools that do not use the code under test.  Each is an executable (the ctests measmod.reference_header_matches_its_generator,
# measmod.fd_sizing_reproduces, measmod.registry_facts_reproduce, measmod.g5_selection_reproduces and measmod.height_sensitivity_prediction_reproduces run it) and an object library with its main left out,
# which the tests call in-process.  The sizing imports the reference generator's functions, as the replaced script did: its executable takes that tool's objects.  No multiplication is contracted into a fused one: the
# sizing's floating point is the replaced script's, operation for operation.
foreach(gen measmod_reference measmod_registry_facts measmod_g5_select measmod_height_sensitivity measmod_fd_sizing)
  add_library(odl_tool_${gen} OBJECT ${gen}.cpp)
  target_compile_definitions(odl_tool_${gen} PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_include_directories(odl_tool_${gen} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(odl_tool_${gen} PUBLIC odl_devkit PRIVATE odl_warnings)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odl_tool_${gen} PRIVATE -ffp-contract=off)
  endif()
endforeach()
add_executable(measmod_reference measmod_reference.cpp)
add_executable(measmod_registry_facts measmod_registry_facts.cpp)
add_executable(measmod_g5_select measmod_g5_select.cpp)
add_executable(measmod_height_sensitivity measmod_height_sensitivity.cpp)
add_executable(measmod_fd_sizing measmod_fd_sizing.cpp $<TARGET_OBJECTS:odl_tool_measmod_reference>)
foreach(gen measmod_reference measmod_registry_facts measmod_g5_select measmod_height_sensitivity measmod_fd_sizing)
  target_compile_definitions(${gen} PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_link_libraries(${gen} PRIVATE odl_devkit odl_warnings)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${gen} PRIVATE -ffp-contract=off)
  endif()
endforeach()

# The estimator's sizing generator of group C9 (plan L0 step 8; tools/estimation_sizing.cpp): the frozen figures of SPEC-estimation section 6 -- the committed modules/estimation/tests/registered_figures.hpp and the
# specification's generated table -- from exact arithmetic on the pinned NIST files, by a tool that does not use the code under test.  An executable (the ctests estimation.sizing_header_matches_generator and
# estimation.spec_table_matches_generator run it) and an object library with its main left out, which the tests call in-process.  No multiplication is contracted into a fused one: the double-precision recipe
# of the estimator (EST-R-203, -204) is replicated operation for operation.
add_library(odl_tool_estimation_sizing OBJECT estimation_sizing.cpp)
target_compile_definitions(odl_tool_estimation_sizing PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_include_directories(odl_tool_estimation_sizing PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(odl_tool_estimation_sizing PUBLIC odl_devkit PRIVATE odl_warnings)
add_executable(estimation_sizing estimation_sizing.cpp)
target_compile_definitions(estimation_sizing PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(estimation_sizing PRIVATE odl_devkit odl_warnings)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(odl_tool_estimation_sizing PRIVATE -ffp-contract=off)
  target_compile_options(estimation_sizing PRIVATE -ffp-contract=off)
endif()

# The generators of group C10 (plan L0 step 8; tools/msis_coefficients.cpp, tools/tides_from_conventions.cpp, tools/msis_reference.cpp, tools/penumbral_cancellation.cpp): the committed tables of the atmosphere
# and tide modules, the Fortran reference's frozen output and the penumbral study SPEC-shadow quotes -- from tools that do not use the code under test.  Each is an executable and an object library with its main
# left out, which the tests call in-process.  msis_coefficients is run by a ctest (`--check` on the real tree: the cache and the committed header); tides_from_conventions and msis_reference spawn HOST PROGRAMS
# (pdftotext, gfortran) that exist only where the tables are regenerated: no ctest runs them and nothing in the build needs either (their own tests use stand-ins).  No multiplication is contracted into a fused
# one: the penumbral study's floating point is NumPy's, operation for operation.
foreach(gen msis_coefficients tides_from_conventions msis_reference penumbral_cancellation)
  add_library(odl_tool_${gen} OBJECT ${gen}.cpp)
  target_compile_definitions(odl_tool_${gen} PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_include_directories(odl_tool_${gen} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(odl_tool_${gen} PUBLIC odl_devkit PRIVATE odl_warnings)
  add_executable(${gen} ${gen}.cpp)
  target_compile_definitions(${gen} PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_link_libraries(${gen} PRIVATE odl_devkit odl_warnings)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odl_tool_${gen} PRIVATE -ffp-contract=off)
    target_compile_options(${gen} PRIVATE -ffp-contract=off)
  endif()
endforeach()

# The reproducibility check of group C11 (plan L0 step 8; tools/reprocheck.cpp): ci.sh's gate 13, which was a script, was OFF from 2026-10-08 until this tool (PROVENANCE.md sections 41.17 and 41.23).  It builds this tree
# twice with cmake and Ninja, into directories of different name lengths, and compares the SHA-256 of every artefact.  An executable (ci.sh runs it) and an object library with its main left out, which the tests
# call in-process against a stand-in `cmake` and, for two cases, the real one on a tiny project.  The executable is itself an artefact of the builds it compares: it holds the tree's path (ODL_TREE_ROOT, the
# same for both) and nothing of a build directory.
add_library(odl_tool_reprocheck OBJECT reprocheck.cpp)
target_compile_definitions(odl_tool_reprocheck PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_include_directories(odl_tool_reprocheck PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(odl_tool_reprocheck PUBLIC odl_devkit PRIVATE odl_warnings)
add_executable(reprocheck reprocheck.cpp)
target_compile_definitions(reprocheck PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(reprocheck PRIVATE odl_devkit odl_warnings)

# The script-interpreter check of group C12 (plan L0 step 8, decision D8 as ruled on 2026-10-11; tools/interpretercheck.cpp): ci.sh's gate 14 and the ctest interpreters.refused_in_build_tests_and_ci.  It refuses a
# file named like a script, a file that begins with a #! naming anything but sh or bash, and a script interpreter named in a CMake file, a shell script anywhere in the tree (but oracle/capture.sh) or a workflow.  An executable (ci.sh runs it) and an
# object library with its main left out, which the tests call in-process on synthetic trees and on this one.
add_library(odl_tool_interpretercheck OBJECT interpretercheck.cpp)
target_compile_definitions(odl_tool_interpretercheck PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_include_directories(odl_tool_interpretercheck PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(odl_tool_interpretercheck PUBLIC odl_devkit PRIVATE odl_warnings)
add_executable(interpretercheck interpretercheck.cpp)
target_compile_definitions(interpretercheck PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(interpretercheck PRIVATE odl_devkit odl_warnings)

foreach(check one_secular_pole configure_is_current)
  add_library(odl_tool_${check} OBJECT ${CMAKE_SOURCE_DIR}/tests/devtools/${check}.cpp)
  target_compile_definitions(odl_tool_${check} PUBLIC ODL_TOOL_NO_MAIN ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_include_directories(odl_tool_${check} PUBLIC ${CMAKE_SOURCE_DIR}/tests/devtools)
  target_link_libraries(odl_tool_${check} PUBLIC odl_devkit PRIVATE odl_warnings)

  add_executable(${check} ${CMAKE_SOURCE_DIR}/tests/devtools/${check}.cpp)
  target_compile_definitions(${check} PRIVATE ODL_TREE_ROOT="${CMAKE_SOURCE_DIR}")
  target_include_directories(${check} PRIVATE ${CMAKE_SOURCE_DIR}/tests/devtools)
  target_link_libraries(${check} PRIVATE odl_devkit odl_warnings)
endforeach()

if(BUILD_TESTING)
  # One executable for the devkit's own tests and the tools' (the script tests of tests/ ported): each ctest of the old names runs the tag of the
  # test it replaces (tests/CMakeLists.txt), and every devkit case is its own ctest.
  add_executable(odl_devtools_tests
    devkit/tests/sha256_tests.cpp devkit/tests/json_tests.cpp devkit/tests/inflate_tests.cpp devkit/tests/archive_tests.cpp
    devkit/tests/text_tests.cpp devkit/tests/process_tests.cpp devkit/tests/pytext_tests.cpp devkit/tests/fs_tests.cpp devkit/tests/bigint_tests.cpp devkit/tests/rational_tests.cpp devkit/tests/decimal_tests.cpp devkit/tests/pymath_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/fetch_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/gfz_derive_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/notice_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/speccheck_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/budgetcheck_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/constraint8_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/literaturecheck_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/unitcheck_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/one_secular_pole_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/configure_is_current_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/unicode_tables_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/rk_coefficients_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/gradient_reference_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/forcemodel_fd_sizing_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/forcemodel_comparator_header_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/legendre_reference_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/measmod_height_sensitivity_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/measmod_g5_select_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/measmod_registry_facts_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/measmod_reference_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/measmod_fd_sizing_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/estimation_sizing_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/penumbral_cancellation_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/msis_coefficients_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/tides_from_conventions_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/msis_reference_tests.cpp
    ${CMAKE_SOURCE_DIR}/tests/devtools/reprocheck_tests.cpp ${CMAKE_SOURCE_DIR}/tests/devtools/interpretercheck_tests.cpp)
  target_include_directories(odl_devtools_tests PRIVATE devkit/tests)
  # measmod_fd_sizing_tests.cpp writes the replaced script's scans out again and requires the SAME DOUBLES as the tool (compiled without fused multiply-add above): no multiplication contracted there either
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties(${CMAKE_SOURCE_DIR}/tests/devtools/measmod_fd_sizing_tests.cpp PROPERTIES COMPILE_OPTIONS -ffp-contract=off)
    # estimation_sizing_tests.cpp writes the replaced script's double-precision recipe out again (the normal equations, the Cholesky, the bounds' chain) and requires the SAME DOUBLES as the tool: no multiplication contracted there either
    set_source_files_properties(${CMAKE_SOURCE_DIR}/tests/devtools/estimation_sizing_tests.cpp PROPERTIES COMPILE_OPTIONS -ffp-contract=off)
    # penumbral_cancellation_tests.cpp compares doubles bit for bit with the tool's (the time symmetry of the propagator, the composition of study()) and writes its own second methods: no multiplication contracted there either
    set_source_files_properties(${CMAKE_SOURCE_DIR}/tests/devtools/penumbral_cancellation_tests.cpp PROPERTIES COMPILE_OPTIONS -ffp-contract=off)
  endif()
  target_compile_definitions(odl_devtools_tests PRIVATE
    ODL_MANIFEST_PATH="${ODL_MANIFEST_FILE}" ODL_MANIFEST_CACHE_ROOT="${ODL_CACHE_DIR}" ODL_MANIFEST_VENDORED_ROOT="${ODL_VENDORED_DIR}"
    ODL_VENDORED_GFZ="${CMAKE_SOURCE_DIR}/data/vendored/gfz-kp-ap-f107/Kp_ap_Ap_SN_F107_since_1932.txt")
  target_link_libraries(odl_devtools_tests PRIVATE odl_tool_fetch odl_tool_gfz_derive odl_tool_notice odl_tool_speccheck odl_tool_budgetcheck odl_tool_constraint8 odl_tool_literaturecheck odl_tool_unitcheck odl_tool_rk_coefficients
    odl_tool_gradient_reference odl_tool_forcemodel_fd_sizing odl_tool_forcemodel_comparator_header odl_tool_legendre_reference
    odl_tool_measmod_reference odl_tool_measmod_fd_sizing odl_tool_measmod_registry_facts odl_tool_measmod_g5_select odl_tool_measmod_height_sensitivity odl_tool_estimation_sizing odl_tool_penumbral_cancellation odl_tool_msis_coefficients odl_tool_tides_from_conventions odl_tool_msis_reference
    odl_tool_reprocheck odl_tool_interpretercheck odl_tool_one_secular_pole odl_tool_configure_is_current odl_devkit Catch2::Catch2WithMain odl_warnings)

  # The fetcher's download path is tested against a stand-in `curl` (tests/devtools/fake_curl.cpp), built under that name into `fakebin/` beside the
  # test executable, which the tests find at run time and put first on PATH: no test of this tree touches the network.  (Its place is NOT a compile
  # definition: a build directory's path in an executable would make two builds differ, and tools/reprocheck.cpp compares them.)
  add_executable(odl_fake_curl ${CMAKE_SOURCE_DIR}/tests/devtools/fake_curl.cpp)
  set_target_properties(odl_fake_curl PROPERTIES OUTPUT_NAME curl RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/fakebin)
  target_link_libraries(odl_fake_curl PRIVATE odl_warnings)
  add_dependencies(odl_devtools_tests odl_fake_curl)

  # The tides generator runs `pdftotext`, a regeneration-only host program (poppler, GPL: not part of the build, the tests or CI; the maintainer's ruling D9).  Its tests point the tool at a stand-in built
  # under that name into `fakebin/` beside the test executable (tests/devtools/fake_pdftotext.cpp), found at run time like the stand-in `curl`.
  add_executable(odl_fake_pdftotext ${CMAKE_SOURCE_DIR}/tests/devtools/fake_pdftotext.cpp)
  set_target_properties(odl_fake_pdftotext PROPERTIES OUTPUT_NAME pdftotext RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/fakebin)
  target_link_libraries(odl_fake_pdftotext PRIVATE odl_warnings)
  add_dependencies(odl_devtools_tests odl_fake_pdftotext)

  # The reference freezer runs `gfortran`, a regeneration-only host program (ATMO-R-028: nothing in the build, the tests or CI may come to need it; the maintainer's ruling D9).  Its tests put a stand-in compiler
  # (tests/devtools/fake_gfortran.cpp) on the tool's PATH, built under that name into `fakebin/` beside the test executable, and a stand-in for the executables it "produces" (fake_reference.cpp, built as
  # `odl_fake_reference` into the same directory).
  add_executable(odl_fake_gfortran ${CMAKE_SOURCE_DIR}/tests/devtools/fake_gfortran.cpp)
  set_target_properties(odl_fake_gfortran PROPERTIES OUTPUT_NAME gfortran RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/fakebin)
  target_link_libraries(odl_fake_gfortran PRIVATE odl_warnings)
  add_executable(odl_fake_reference ${CMAKE_SOURCE_DIR}/tests/devtools/fake_reference.cpp)
  set_target_properties(odl_fake_reference PROPERTIES OUTPUT_NAME odl_fake_reference RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/fakebin)
  target_link_libraries(odl_fake_reference PRIVATE odl_warnings)
  add_dependencies(odl_devtools_tests odl_fake_gfortran odl_fake_reference)

  # The reproducibility check runs `cmake` twice per build directory.  Its tests put a stand-in (tests/devtools/fake_cmake.cpp) on the tool's PATH, built under that name into `fakebin/` beside the test
  # executable and copied by the tests into a directory of their own: it "builds" the artefacts a recipe lists.  Two cases use the real cmake, Ninja and compiler on a tiny project, and put nothing first on PATH.
  add_executable(odl_fake_cmake ${CMAKE_SOURCE_DIR}/tests/devtools/fake_cmake.cpp)
  set_target_properties(odl_fake_cmake PROPERTIES OUTPUT_NAME cmake RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/fakebin)
  target_link_libraries(odl_fake_cmake PRIVATE odl_warnings)
  add_dependencies(odl_devtools_tests odl_fake_cmake)
  catch_discover_tests(odl_devtools_tests TEST_SPEC "[devkit]" TEST_PREFIX "devkit: " EXTRA_ARGS --warn NoAssertions)
endif()

# --------------------------------------------------------------------------- #
# Compile-only targets for the standalone real-data verification programs
# (TYAW-A-009/Q-005/Q-006, PROVENANCE.md §30.11/§30.12). Built by the normal
# `cmake --build` gate (ci.sh's own "gate 4") so an API drift in the
# libraries they call is caught at build time -- they do NOT run in CI (no
# pinned data present there), and are not registered with `add_test`.

# L6 step 1: every tool below now reads SP3 through odl::io's own one SP3
# reader (SPEC-io-formats.md) instead of the ad hoc Sp3Row parser each used
# to carry independently -- odl::io added to each target's own link line.

add_executable(orbex_shape_e_check orbex_shape_e_check.cpp)
target_link_libraries(orbex_shape_e_check PRIVATE
  odl::attitude odl::frames odl::eop odl::ephemerides odl::time odl::io)

add_executable(orbex_noon_check orbex_noon_check.cpp)
target_link_libraries(orbex_noon_check PRIVATE
  odl::attitude odl::frames odl::eop odl::ephemerides odl::time odl::io)

add_executable(orbex_galileo_check orbex_galileo_check.cpp)
target_link_libraries(orbex_galileo_check PRIVATE
  odl::attitude odl::frames odl::eop odl::ephemerides odl::time odl::io)

add_executable(orbex_glonass_check orbex_glonass_check.cpp)
target_link_libraries(orbex_glonass_check PRIVATE
  odl::attitude odl::frames odl::eop odl::ephemerides odl::time odl::io)

add_executable(orbex_qzss_check orbex_qzss_check.cpp)
target_link_libraries(orbex_qzss_check PRIVATE
  odl::attitude odl::frames odl::eop odl::ephemerides odl::time odl::io)

add_executable(doris_jason_check doris_jason_check.cpp)
target_link_libraries(doris_jason_check PRIVATE
  odl::attitude odl::frames odl::eop odl::ephemerides odl::time odl::io)

# L7 exit gate (SPEC-estimation.md v0.7, EST-R-904 / -905 / -906; TREE-14): the finite-difference sizing and the shadow check of the three rows, frozen BEFORE any exit-gate fit.  It evaluates the model (the sizing is a
# property of the model's own residual, measured from model calls only), so unlike the generators above it links the modules; it is a tool of its own and no test links it.
if(BUILD_TESTING)
  odl_manifest_get(iers-leap-seconds _eg_leap)
  odl_manifest_get(de440s-spk _eg_de440s)
  odl_manifest_get(naif-gm-de440 _eg_gm)
  odl_manifest_get(eop-c04-20 _eg_c04)
  odl_manifest_get(egm2008-coefficients _eg_egm)
  odl_manifest_get(fes2004-ocean-tide _eg_fes)
  add_executable(exit_gate_fd_sizing exit_gate_fd_sizing.cpp)
  target_link_libraries(exit_gate_fd_sizing PRIVATE odl::core odl::time odl::eop odl::frames odl::ephemerides odl::gravity odl::tides odl::thirdbody odl::relativity odl::dynamics odl::forcemodel
                                                    odl::macromodel odl::shadow odl::spacecraft odl::srp odl::io odl_warnings)
  target_compile_definitions(exit_gate_fd_sizing PRIVATE
    ODL_LEAP_SECOND_FILE="${_eg_leap_CACHE_PATH}"
    ODL_DE440S_BSP="${_eg_de440s_CACHE_PATH}"
    ODL_GM_DE440_TPC="${_eg_gm_CACHE_PATH}"
    ODL_C04_FILE="${_eg_c04_CACHE_PATH}"
    ODL_EGM2008_COEFFICIENTS="${ODL_CACHE_DIR}/egm2008-coefficients/extracted/EGM2008_to2190_TideFree"
    ODL_FES2004_CNM_SNM="${ODL_CACHE_DIR}/fes2004-ocean-tide/fes2004_Cnm-Snm.dat"
    ODL_MANIFEST_CACHE_ROOT="${ODL_CACHE_DIR}"
    ODL_CACHE_DIR_STR="${ODL_CACHE_DIR}"
    ODL_EGM2008_SHA256="${_eg_egm_SHA256}"
    ODL_GM_DE440_SHA256="${_eg_gm_SHA256}"
    ODL_DE440S_SHA256="${_eg_de440s_SHA256}"
    ODL_C04_SHA256="${_eg_c04_SHA256}"
    ODL_FES2004_SHA256="${_eg_fes_SHA256}")
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(exit_gate_fd_sizing PRIVATE -ffp-contract=off)
  endif()
endif()

# L8 step 1 (plan/subplan_L8/L8-1.md; TREE-24): the GNSS campaign runner.  Every path is a command-line argument; no path is built in.  Not run by ci.sh (the full B-* and E-* sweeps are logged runs on odl-runner, "2. ok").
find_package(Threads REQUIRED)
add_executable(odl_campaign_gnss odl_campaign_gnss.cpp)
target_link_libraries(odl_campaign_gnss PRIVATE odl::harness Threads::Threads odl_warnings)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(odl_campaign_gnss PRIVATE -ffp-contract=off)
endif()

add_executable(odl_campaign_slr odl_campaign_slr.cpp)
target_link_libraries(odl_campaign_slr PRIVATE odl::harness odl_warnings)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(odl_campaign_slr PRIVATE -ffp-contract=off)
endif()

add_executable(odl_campaign_optical odl_campaign_optical.cpp)
target_link_libraries(odl_campaign_optical PRIVATE odl::harness odl_warnings)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(odl_campaign_optical PRIVATE -ffp-contract=off)
endif()
