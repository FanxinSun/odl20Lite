odl_add_module(io
  SOURCES      src/sp3.cpp src/tle.cpp src/crd.cpp src/cpf.cpp src/iod.cpp src/sinex.cpp src/antex.cpp
               src/sp3_ephemeris.cpp src/horizons.cpp src/sgp4.cpp
  DEPENDS      odl::core odl::time odl::frames
  TEST_SOURCES tests/sp3_tests.cpp tests/tle_tests.cpp tests/crd_tests.cpp tests/cpf_tests.cpp
               tests/iod_tests.cpp tests/sinex_tests.cpp tests/antex_tests.cpp
               tests/sp3_ephemeris_tests.cpp tests/horizons_tests.cpp tests/sgp4_tests.cpp
               tests/sgp4_t01_tests.cpp tests/crd_pass_tests.cpp)

# IOFM-A-030/031's own real-data holdout accuracy checks read two real SP3
# excerpts from disk rather than carrying them as string-literal fixtures --
# SP3 is fixed-column (SPEC-io-formats.md's own "verified placement, not
# hand transcription" discipline), and a real multi-epoch file is too large
# to place field-by-field the way the format's own worked examples are. The
# path is supplied by CMake, not guessed at runtime, the same shape
# ODL_SPEC_DIR/ODL_DE440S_BSP already use elsewhere in this tree.
if(BUILD_TESTING)
  target_compile_definitions(odl_io_tests PRIVATE
    ODL_IO_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")

  # IOHZ-A-008 reads the manifest's own pinned, real ACS3 Horizons capture
  # (FACTUAL-DATA-CITED, PROVENANCE.md §37.4) directly, the same
  # manifest-supplied-path shape ODL_DE440S_BSP/ODL_LEAP_SECOND_FILE already
  # use for l4_ranking_tests -- not a guessed path, and not a second copy of
  # the file placed under tests/data/.
  # IOFM-A-034 … -037 (v1.1, the CRD pass view) read the manifest's own pinned real monthly LAGEOS-1 normal-point file the same way.
  odl_manifest_get(ilrs-lageos1-np-202601 _lageos1_np)
  target_compile_definitions(odl_io_tests PRIVATE
    ODL_LAGEOS1_NP_FILE="${_lageos1_np_CACHE_PATH}")

  odl_manifest_get(horizons-acs3-vectors _horizons_acs3)
  target_compile_definitions(odl_io_tests PRIVATE
    ODL_HORIZONS_ACS3_TXT="${_horizons_acs3_CACHE_PATH}")

  # IOFM-A-043 (v1.2) reads the manifest's own pinned real ILRS weekly orbit (SP3-c, no EOF line).
  target_compile_definitions(odl_io_tests PRIVATE
    ODL_ILRS_SP3_FILE="${ODL_CACHE_DIR}/ilrs-lageos1-sp3-260103/extracted/ilrsa.orb.lageos1.260103.v80.sp3")

  # IOFM-A-047 (v1.3) reads four of the nine other products of the same week, each a pinned manifest entry: the ones whose layout departs from SP3D's columns (SPEC-measmod.md §8.9 uses all nine).
  foreach(_ac ilrsb gfz jcet nsgf)
    odl_manifest_get(ilrs-lageos1-sp3-260103-${_ac} _io_sp3_${_ac})
    string(TOUPPER "${_ac}" _AC)
    target_compile_definitions(odl_io_tests PRIVATE
      ODL_SP3_${_AC}_FILE="${ODL_CACHE_DIR}/ilrs-lageos1-sp3-260103-${_ac}/extracted/${_ac}.orb.lageos1.260103.v80.sp3")
  endforeach()

  # L6 step 3's own gate: the published SGP4 verification vectors
  # (SGP4-VER.TLE plus 32 .e files), the members of
  # vallado-sgp4-verification-vectors -- the same manifest-supplied-path
  # shape as ODL_HORIZONS_ACS3_TXT above, one directory rather than 33
  # separate definitions since the test reads every member by its own
  # already-known filename.
  #
  # L0 step 8, group C2b: the 33 members are TRACKED (the entry is `vendored_members`: CelesTrak does not
  # answer GitHub's runners, PROVENANCE.md section 41.7), so the directory is the entry's tracked one and
  # not the cache's `extracted/`.  Nothing else changed: the file names, and the test, are the same.
  target_compile_definitions(odl_io_tests PRIVATE
    ODL_SGP4_VECTORS_DIR="${ODL_VENDORED_DIR}/vallado-sgp4-verification-vectors")

  # L6 step 3's T-01 gate (SPEC-io-sgp4.md IOSG-R-012, tests/sgp4_t01_tests.cpp): the vendored ACS3
  # element set, the EOP pin (finals2000A holds predictions for the capture's epochs), the
  # leap-second file and, for the comparison (IOSG-A-011/-A-012), the two vendored Horizons tables.
  # The tables were NOT wired in when the prediction (IOSG-A-010) was committed, on purpose: the build
  # gave that test no path to open one, so the numbers it froze cannot have seen them. The commit that
  # added the comparison added them here.
  odl_manifest_get(celestrak-acs3-tle-20261005 _t01_tle)
  odl_manifest_get(eop-finals2000a _t01_finals)
  odl_manifest_get(iers-leap-seconds _t01_leap)
  odl_manifest_get(horizons-acs3-t01-object-20261005 _t01_object)
  odl_manifest_get(horizons-acs3-t01-usertle-20261005 _t01_usertle)
  target_compile_definitions(odl_io_tests PRIVATE
    ODL_T01_TLE_FILE="${_t01_tle_CACHE_PATH}"
    ODL_FINALS2000A_FILE="${_t01_finals_CACHE_PATH}"
    ODL_LEAP_SECOND_FILE="${_t01_leap_CACHE_PATH}"
    ODL_T01_OBJECT_TXT="${_t01_object_CACHE_PATH}"
    ODL_T01_USERTLE_TXT="${_t01_usertle_CACHE_PATH}")
  # IOFM-A-049..052 (v1.5, L8-2): vendored LightSail-2 CRD v1.01 normal points and CPF v1.01 predictions.
  odl_manifest_get(ilrs-lightsail2-np-201908 _ls2_np_201908)
  odl_manifest_get(ilrs-lightsail2-np-201909 _ls2_np_201909)
  odl_manifest_get(ilrs-lightsail2-cpf-190831 _ls2_cpf_190831)
  target_compile_definitions(odl_io_tests PRIVATE
    ODL_LIGHTSAIL2_NP_201908="${_ls2_np_201908_CACHE_PATH}"
    ODL_LIGHTSAIL2_NP_201909="${_ls2_np_201909_CACHE_PATH}"
    ODL_LIGHTSAIL2_CPF_190831="${_ls2_cpf_190831_CACHE_PATH}")
  # the legacy IAU-76/80 chain the prediction needs is ERFA's; PRIVATE, as in the frames tests
  target_link_libraries(odl_io_tests PRIVATE erfa)
endif()
