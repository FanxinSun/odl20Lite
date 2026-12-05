# harness — L8 step 1 (plan/subplan_L8/L8-1.md, registered 2026-11-27; no SPEC: plan §3.11 exempts L8 from points 1 and 2): GNSS against IGS precise orbits.
# The statistics (each naming its formula), the IGS satellite-metadata SINEX resolver, and the seven- and fifteen-parameter orbit fits of the L7 exit gate's model, made a library.
# NO PATH IS EMBEDDED in the library: every file arrives as an argument (reprocheck, gate 13); the pinned paths are compile definitions of the TEST target only.
odl_add_module(harness
  SOURCES      src/statistics.cpp src/igs_metadata.cpp src/gnss_campaign.cpp src/memoized_force.cpp src/time_varying_drag.cpp src/slr_campaign.cpp src/optical_campaign.cpp
  DEPENDS      odl::core odl::time odl::eop odl::frames odl::ephemerides odl::gravity odl::tides odl::thirdbody odl::relativity
               odl::integrators odl::dynamics odl::forcemodel odl::estimation odl::macromodel odl::shadow odl::spacecraft odl::srp odl::ecom odl::io
               odl::atmosphere odl::drag odl::measmod
  TEST_SOURCES tests/harness_unit_tests.cpp tests/gnss_baselines_tests.cpp tests/slr_campaign_tests.cpp tests/optical_campaign_tests.cpp)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(odl_harness PRIVATE -ffp-contract=off)
endif()

if(BUILD_TESTING)
  odl_manifest_get(iers-leap-seconds _h_leap)
  odl_manifest_get(de440s-spk _h_de440s)
  odl_manifest_get(naif-gm-de440 _h_gm)
  odl_manifest_get(eop-c04-20 _h_c04)
  odl_manifest_get(igs-satellite-metadata _h_snx)
  target_compile_options(odl_harness_tests PRIVATE -ffp-contract=off)
  target_compile_definitions(odl_harness_tests PRIVATE
    ODL_H_LEAP_SECOND_FILE="${_h_leap_CACHE_PATH}"
    ODL_H_DE440S_BSP="${_h_de440s_CACHE_PATH}"
    ODL_H_GM_DE440_TPC="${_h_gm_CACHE_PATH}"
    ODL_H_C04_FILE="${_h_c04_CACHE_PATH}"
    ODL_H_EGM2008_COEFFICIENTS="${ODL_CACHE_DIR}/egm2008-coefficients/extracted/EGM2008_to2190_TideFree"
    ODL_H_FES2004_CNM_SNM="${ODL_CACHE_DIR}/fes2004-ocean-tide/fes2004_Cnm-Snm.dat"
    ODL_H_MANIFEST_CACHE_ROOT="${ODL_CACHE_DIR}"
    ODL_H_SP3_022="${ODL_CACHE_DIR}/igs-final-sp3-2023-022/extracted/IGS0OPSFIN_20230220000_01D_15M_ORB.SP3"
    ODL_H_SP3_023="${ODL_CACHE_DIR}/igs-final-sp3-2023-023/extracted/IGS0OPSFIN_20230230000_01D_15M_ORB.SP3"
    ODL_H_SINEX="${_h_snx_CACHE_PATH}")

  odl_manifest_get(ilrs-slrf2020-20260205 _h_slrf)
  odl_manifest_get(ilrs-slrecc-une-20260527 _h_slrecc)
  odl_manifest_get(itrf2020-psd-slr _h_psd)
  odl_manifest_get(gfz-kp-ap-f107 _h_gfz)
  odl_manifest_get(drao-fluxtable _h_drao)
  odl_manifest_get(ilrs-lightsail2-np-201908 _h_ls2_np08)
  odl_manifest_get(ilrs-lightsail2-np-201909 _h_ls2_np09)
  odl_manifest_get(ilrs-lightsail2-cpf-190831 _h_ls2_cpf)
  odl_manifest_get(seesat-acs3-iod-20240503 _h_acs3_iod)
  odl_manifest_get(horizons-acs3-l8-3-20240503 _h_acs3_hz)
  target_compile_definitions(odl_harness_tests PRIVATE
    ODL_H_SLRF2020_FILE="${_h_slrf_CACHE_PATH}"
    ODL_H_SLRECC_FILE="${_h_slrecc_CACHE_PATH}"
    ODL_H_PSD_FILE="${_h_psd_CACHE_PATH}"
    ODL_H_GFZ_FILE="${_h_gfz_CACHE_PATH}"
    ODL_H_DRAO_FILE="${_h_drao_CACHE_PATH}"
    ODL_H_LS2_NP_201908="${_h_ls2_np08_CACHE_PATH}"
    ODL_H_LS2_NP_201909="${_h_ls2_np09_CACHE_PATH}"
    ODL_H_LS2_CPF_190831="${_h_ls2_cpf_CACHE_PATH}"
    ODL_H_ACS3_IOD_20240503="${_h_acs3_iod_CACHE_PATH}"
    ODL_H_ACS3_HORIZONS_20240503="${_h_acs3_hz_CACHE_PATH}")
endif()
