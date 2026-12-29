# Golden tests: values the prototype established, which the real implementation must reproduce exactly.
add_test(NAME path_selection COMMAND ${CMAKE_COMMAND}
  "-DSOURCE=${PROJECT_SOURCE_DIR}" "-DWORK=${PROJECT_BINARY_DIR}/path-selection-test"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/path-selection.cmake")
foreach(name identity sequence dag realize geometry coord follows consensus shape s3 pull flags highway perfcache core kernels json tensor)
  add_executable(test_${name} test_${name}.c)
  target_link_libraries(test_${name} PRIVATE laplace_static BLAKE3::blake3 ${LP_SYSLIBS})
  target_compile_options(test_${name} PRIVATE ${LP_C_FLAGS})
  target_compile_definitions(test_${name} PRIVATE LAPLACE_TIER0="${LAPLACE_TIER0}")
  if(name STREQUAL "geometry" OR name STREQUAL "highway" OR name STREQUAL "consensus")
    add_test(NAME test_${name} COMMAND test_${name})
  else()
    add_test(NAME ${name} COMMAND test_${name})
  endif()
endforeach()

add_executable(test_tier0 test_tier0.c)
target_link_libraries(test_tier0 PRIVATE laplace_static BLAKE3::blake3 ${LP_SYSLIBS})
target_compile_options(test_tier0 PRIVATE ${LP_C_FLAGS})
add_test(NAME test_tier0 COMMAND test_tier0 "${LAPLACE_TIER0}")

add_executable(test_decimal test_decimal.c)
target_link_libraries(test_decimal PRIVATE laplace_static BLAKE3::blake3 ${LP_SYSLIBS})
target_compile_options(test_decimal PRIVATE ${LP_C_FLAGS})
target_compile_definitions(test_decimal PRIVATE LAPLACE_TIER0="${LAPLACE_TIER0}")
add_test(NAME test_decimal COMMAND test_decimal)

add_executable(test_os test_os.c)
target_link_libraries(test_os PRIVATE Laplace::os ${LP_SYSLIBS})
target_compile_options(test_os PRIVATE ${LP_C_FLAGS})
add_test(NAME test_os COMMAND test_os)

add_executable(test_os_config test_os_config.c)
target_link_libraries(test_os_config PRIVATE Laplace::os ${LP_SYSLIBS})
target_compile_options(test_os_config PRIVATE ${LP_C_FLAGS})
add_test(NAME test_os_config COMMAND test_os_config)

add_executable(test_mapped test_mapped.c)
target_link_libraries(test_mapped PRIVATE Laplace::os ${LP_SYSLIBS})
target_compile_options(test_mapped PRIVATE ${LP_C_FLAGS})
add_test(NAME mapped COMMAND test_mapped)

# The kernels must agree with each other at every dispatch level: every test of a dispatched kernel (the vertex scan,
# the distance rows under the shape measures with Hausdorff checked bit for bit against its definition, the S^3 angle
# batch checked against lp_angle4 one point at a time, the Hilbert interleave, the int8 dot) runs again at every level.
# A level this CPU lacks is skipped (exit 77) by the tests that check for it. The AVX-512 levels run under Intel SDE as
# a Sapphire Rapids when LAPLACE_SDE names its sde executable (cache variable or environment), and natively, or
# skipped, otherwise.
set(LAPLACE_SDE "" CACHE FILEPATH "Intel SDE's sde executable, to run the AVX-512 dispatch levels")
set(lp_sde "${LAPLACE_SDE}")
if(NOT lp_sde AND DEFINED ENV{LAPLACE_SDE})
  set(lp_sde "$ENV{LAPLACE_SDE}")
endif()
if(lp_sde AND NOT EXISTS "${lp_sde}")
  message(FATAL_ERROR "LAPLACE_SDE: no file at '${lp_sde}'")
endif()
foreach(name follows core coord shape s3 kernels)
  foreach(isa scalar sse2 avx2 avxvnni avx512 avx512vnni)
    if(isa MATCHES "^avx512" AND lp_sde)
      add_test(NAME ${name}_${isa} COMMAND ${lp_sde} -spr -- $<TARGET_FILE:test_${name}>)
    else()
      add_test(NAME ${name}_${isa} COMMAND test_${name})
    endif()
    set_tests_properties(${name}_${isa} PROPERTIES ENVIRONMENT "LAPLACE_ISA=${isa}" SKIP_RETURN_CODE 77)
  endforeach()
endforeach()

if(TARGET laplace_text)
  target_link_libraries(test_highway PRIVATE laplace_text)
  target_compile_definitions(test_highway PRIVATE LAPLACE_MANIFEST="${CMAKE_CURRENT_SOURCE_DIR}/../manifest")
  set_target_properties(test_highway PROPERTIES BUILD_RPATH "${LAPLACE_ICU_DIR}/lib")
  if(WIN32)
    set_tests_properties(test_highway PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${LAPLACE_ICU_DIR}/bin64")
  endif()
  add_executable(test_ids test_ids.c)
  target_link_libraries(test_ids PRIVATE laplace_text)
  target_compile_options(test_ids PRIVATE ${LP_C_FLAGS})
  target_compile_definitions(test_ids PRIVATE LAPLACE_TIER0="${LAPLACE_TIER0}")
  set_target_properties(test_ids PROPERTIES BUILD_RPATH "${LAPLACE_ICU_DIR}/lib")
  add_test(NAME test_ids COMMAND test_ids)
  if(WIN32)
    set_tests_properties(test_ids PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${LAPLACE_ICU_DIR}/bin64")
  endif()
  add_executable(test_text test_text.c)
  target_link_libraries(test_text PRIVATE laplace_text laplace_static BLAKE3::blake3 ${LP_SYSLIBS})
  target_compile_options(test_text PRIVATE ${LP_C_FLAGS})
  target_compile_definitions(test_text PRIVATE LAPLACE_TIER0="${LAPLACE_TIER0}")
  set_target_properties(test_text PROPERTIES BUILD_RPATH "${LAPLACE_ICU_DIR}/lib")
  add_test(NAME text COMMAND test_text)
  if(WIN32)                                           # ICU's DLLs, found on the path at run time
    set_tests_properties(text PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${LAPLACE_ICU_DIR}/bin64")
  endif()
else()
  message(FATAL_ERROR "Native text-ID and highway identity verification require ICU (LAPLACE_ICU_DIR)")
endif()

# rowsig needs MKL: its hash is golden across machines, which MKL gives only in reproducible mode.
if(TARGET laplace_model)
  add_executable(test_rowsig test_rowsig.c)
  target_link_libraries(test_rowsig PRIVATE laplace_model laplace_static BLAKE3::blake3 ${LP_SYSLIBS})
  target_compile_options(test_rowsig PRIVATE ${LP_C_FLAGS})
  add_test(NAME rowsig COMMAND test_rowsig)
  add_executable(test_knn test_knn.c)
  target_link_libraries(test_knn PRIVATE laplace_model laplace_static BLAKE3::blake3 ${LP_SYSLIBS})
  target_compile_options(test_knn PRIVATE ${LP_C_FLAGS})
  add_test(NAME knn COMMAND test_knn)
endif()

# linalg needs Eigen and Spectra. The same golden hash across x86-64 (SSE2), x86-64-v2, and x86-64-v3 (AVX2) builds
# proves locked 128-bit Packet2d width and -ffp-contract=off never widen reduction lanes or contract FMA.
if(TARGET laplace_linalg)
  lp_linalg_library(laplace_linalg_base ${LP_ISA_BASE})
  lp_linalg_library(laplace_linalg_v3 ${LP_ISA_V3})
  foreach(lib laplace_linalg laplace_linalg_base laplace_linalg_v3)
    add_executable(test_${lib} test_linalg.c)
    target_link_libraries(test_${lib} PRIVATE ${lib} ${LP_SYSLIBS})
    target_compile_options(test_${lib} PRIVATE ${LP_C_FLAGS})
  endforeach()
  add_test(NAME linalg COMMAND test_laplace_linalg)
  add_test(NAME linalg_base COMMAND test_laplace_linalg_base)
  add_test(NAME linalg_v3 COMMAND test_laplace_linalg_v3)
endif()

# The installed package builds a consumer on its own (no source tree, no add_subdirectory).
add_test(NAME package COMMAND ${CMAKE_COMMAND}
  "-DBUILD=${PROJECT_BINARY_DIR}" "-DSOURCE=${PROJECT_SOURCE_DIR}" "-DWORK=${PROJECT_BINARY_DIR}/package-test"
  "-DGENERATOR=${CMAKE_GENERATOR}" "-DC_COMPILER=${CMAKE_C_COMPILER}" "-DTOOLCHAIN=${CMAKE_TOOLCHAIN_FILE}"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/package.cmake")
