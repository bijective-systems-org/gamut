# The gamut/2 exchange interface (SPEC.md beside this file), included by
# the top-level CMakeLists.txt. Its sources join the core's objects, so the
# shared library carries the gamut_exchange_* functions beside the gamut/1
# interface.

set(GAMUT_EXCHANGE_DIR ${CMAKE_CURRENT_LIST_DIR})

target_sources(gamut_core_objects PRIVATE
  ${GAMUT_EXCHANGE_DIR}/src/study.cpp
  ${GAMUT_EXCHANGE_DIR}/src/frames.cpp
  ${GAMUT_EXCHANGE_DIR}/src/frames_capi.cpp
  ${GAMUT_EXCHANGE_DIR}/src/marker.cpp
  ${GAMUT_EXCHANGE_DIR}/src/spool.cpp
  ${GAMUT_EXCHANGE_DIR}/src/geometry_supply.cpp
  ${GAMUT_EXCHANGE_DIR}/src/storage.cpp
  ${GAMUT_EXCHANGE_DIR}/src/stored.cpp
  ${GAMUT_EXCHANGE_DIR}/src/study_file.cpp
  ${GAMUT_EXCHANGE_DIR}/src/align.cpp
  ${GAMUT_EXCHANGE_DIR}/src/revision.cpp
  ${GAMUT_EXCHANGE_DIR}/src/results.cpp
  ${GAMUT_EXCHANGE_DIR}/src/publish.cpp
  ${GAMUT_EXCHANGE_DIR}/src/repack.cpp
  ${GAMUT_EXCHANGE_DIR}/src/contract.cpp
  ${GAMUT_EXCHANGE_DIR}/src/operator_data.cpp
  ${GAMUT_EXCHANGE_DIR}/src/request.cpp
  ${GAMUT_EXCHANGE_DIR}/src/exchange_capi.cpp
  ${GAMUT_EXCHANGE_DIR}/src/contract_capi.cpp
)
target_include_directories(gamut_core_objects PRIVATE ${GAMUT_EXCHANGE_DIR}/include)

target_include_directories(gamut INTERFACE $<BUILD_INTERFACE:${GAMUT_EXCHANGE_DIR}/include>)

# Share the core's HDF5 instance with programs that need the stored
# layout as well as the public interface.
function(gamut_exchange_program target)
  add_executable(${target} ${ARGN} $<TARGET_OBJECTS:gamut_core_objects>)
  target_include_directories(${target} PRIVATE
    ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/src
    ${GAMUT_EXCHANGE_DIR}/include ${GAMUT_EXCHANGE_DIR}/src ${HDF5_INCLUDE_DIRS})
  target_compile_definitions(${target} PRIVATE ${HDF5_DEFINITIONS} ${GAMUT_OWN_HDF5})
  target_compile_options(${target} PRIVATE ${GAMUT_WARNINGS} ${GAMUT_FP_FLAGS}
                         ${GAMUT_SANITIZER_FLAGS})
  target_link_libraries(${target} PRIVATE ${HDF5_HL_LIBRARIES} ${HDF5_C_LIBRARIES}
                        ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS})
endfunction()

# The migration program uses the core objects directly; the native
# installation carries it. A wheel only needs the shared library.
if(NOT SKBUILD OR GAMUT_BUILD_TESTS)
  gamut_exchange_program(exchange_migrate
      ${GAMUT_EXCHANGE_DIR}/tools/migrate.cpp ${GAMUT_EXCHANGE_DIR}/src/legacy.cpp)
  set_target_properties(exchange_migrate PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()

if(GAMUT_BUILD_TESTS)
  # These example applications are built for tests and never installed.
  foreach(example IN ITEMS evaluate_model model_inputs identify boundary_model)
    add_executable(exchange_${example} ${GAMUT_EXCHANGE_DIR}/examples/${example}.c)
    target_compile_options(exchange_${example} PRIVATE ${GAMUT_WARNINGS} ${GAMUT_FP_FLAGS}
                           ${GAMUT_SANITIZER_FLAGS})
    target_link_libraries(exchange_${example} PRIVATE gamut)
  endforeach()

  # Exercise the C++ interface as an application linking the shared core.
  add_executable(exchange_receiver ${GAMUT_EXCHANGE_DIR}/examples/receiver.cpp)
  add_executable(exchange_header_tests ${GAMUT_EXCHANGE_DIR}/tests/header_tests.cpp)
  foreach(target IN ITEMS exchange_receiver exchange_header_tests)
    target_compile_options(${target} PRIVATE ${GAMUT_WARNINGS} ${GAMUT_FP_FLAGS}
                           ${GAMUT_SANITIZER_FLAGS})
    target_link_libraries(${target} PRIVATE gamut)
  endforeach()
  add_test(NAME exchange_header_tests COMMAND exchange_header_tests)

  function(gamut_exchange_test target source)
    gamut_exchange_program(${target} ${GAMUT_EXCHANGE_DIR}/tests/${source})
    add_test(NAME ${target} COMMAND ${target}
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    # The same tests with every file written for Gamut 3.0.
    add_test(NAME ${target}_for_3_0 COMMAND ${target}
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(${target}_for_3_0 PROPERTIES
             ENVIRONMENT GAMUT_TEST_FOR_READER=3.0 DEPENDS ${target})
  endfunction()

  gamut_exchange_test(exchange_tests exchange_tests.cpp)
  gamut_exchange_test(exchange_revision_tests revision_tests.cpp)
  gamut_exchange_test(exchange_model_tests model_tests.cpp)
  gamut_exchange_test(exchange_contract_tests contract_tests.cpp)
  gamut_exchange_test(exchange_request_tests request_tests.cpp)
  gamut_exchange_test(exchange_missing_tests missing_tests.cpp)
  gamut_exchange_test(exchange_parts_tests parts_tests.cpp)
  gamut_exchange_test(exchange_changing_tests changing_tests.cpp)
  # Frames are of version 3.1 alone.
  gamut_exchange_program(exchange_frames_tests ${GAMUT_EXCHANGE_DIR}/tests/frames_tests.cpp)
  add_test(NAME exchange_frames_tests COMMAND exchange_frames_tests
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

  # The Python examples (README.md beside this file) and the glue's own
  # test, run when Python 3.11 or later with NumPy is found; no other test
  # needs Python.
  find_package(Python3 3.11 COMPONENTS Interpreter QUIET)
  if(Python3_FOUND)
    execute_process(COMMAND ${Python3_EXECUTABLE} -c "import numpy"
                    RESULT_VARIABLE GAMUT_EXCHANGE_NUMPY OUTPUT_QUIET ERROR_QUIET)
  endif()
  if(Python3_FOUND AND GAMUT_EXCHANGE_NUMPY EQUAL 0)
    add_test(NAME exchange_example_quickstart
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/quickstart.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_runs
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/runs.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_limits
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/limits.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_probes
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/probes.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_cells
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/cells.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_face_flux
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/face_flux.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_regions
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/regions.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_components
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/components.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_notes
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/notes.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_precision
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/precision.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_moving_grid
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/moving_grid.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_remeshing
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/remeshing.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_coupled
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/coupled.py
                     $<TARGET_FILE:gamut> $<TARGET_FILE:exchange_evaluate_model>)
    add_test(NAME exchange_example_vibration
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/vibration.py
                     $<TARGET_FILE:gamut>)
    # Its checks do not rely on assert, so they also hold with -O.
    add_test(NAME exchange_example_vibration_optimized
             COMMAND ${Python3_EXECUTABLE} -O ${GAMUT_EXCHANGE_DIR}/examples/vibration.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_moving
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/moving.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_moving_optimized
             COMMAND ${Python3_EXECUTABLE} -O ${GAMUT_EXCHANGE_DIR}/examples/moving.py
                     $<TARGET_FILE:gamut>)
    add_test(NAME exchange_example_glue
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/glue_test.py
                     $<TARGET_FILE:gamut>)
    # The C++ and Python receivers, then a separate client reading both.
    add_test(NAME exchange_receivers
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/tests/receivers.py
                     $<TARGET_FILE:gamut> $<TARGET_FILE:exchange_receiver>)
    # The configured Python may be a launcher that preloads the sanitizer runtime.
    set_tests_properties(exchange_receivers PROPERTIES
                         ENVIRONMENT "GAMUT_TEST_PYTHON=${Python3_EXECUTABLE}")
    execute_process(COMMAND ${Python3_EXECUTABLE} -c "import h5py"
                    RESULT_VARIABLE GAMUT_EXCHANGE_H5PY OUTPUT_QUIET ERROR_QUIET)
    if(GAMUT_EXCHANGE_H5PY EQUAL 0)
      add_test(NAME exchange_migration
               COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/tests/migration.py
                       $<TARGET_FILE:exchange_migrate> $<TARGET_FILE:gamut> tables)
      add_test(NAME exchange_point_migration
               COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/tests/migration.py
                       $<TARGET_FILE:exchange_migrate> $<TARGET_FILE:gamut> points)
      add_test(NAME exchange_model_migration
               COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/tests/migration.py
                       $<TARGET_FILE:exchange_migrate> $<TARGET_FILE:gamut> models)
      add_test(NAME exchange_cell_migration
               COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/tests/migration.py
                       $<TARGET_FILE:exchange_migrate> $<TARGET_FILE:gamut> cells)
      foreach(kind IN ITEMS tables points models cells)
        add_test(NAME exchange_migration_${kind}_for_3_0
                 COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/tests/migration.py
                         $<TARGET_FILE:exchange_migrate> $<TARGET_FILE:gamut> ${kind})
        set_tests_properties(exchange_migration_${kind}_for_3_0 PROPERTIES
                             ENVIRONMENT GAMUT_TEST_FOR_READER=3.0)
      endforeach()
    else()
      message(STATUS "exchange: h5py not found; migration not tested")
    endif()
    execute_process(COMMAND ${Python3_EXECUTABLE} -c "import h5py, netCDF4"
                    RESULT_VARIABLE GAMUT_EXCHANGE_NETCDF OUTPUT_QUIET ERROR_QUIET)
    if(GAMUT_EXCHANGE_NETCDF EQUAL 0)
      add_test(NAME exchange_netcdf_interop
               COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/tests/netcdf_interop.py
                       $<TARGET_FILE:gamut> $<TARGET_FILE:exchange_model_inputs>
                       $<TARGET_FILE:exchange_identify> $<TARGET_FILE:exchange_boundary_model>)
    else()
      message(STATUS "exchange: h5py or netCDF4 not found; netCDF interchange not tested")
    endif()
  else()
    message(STATUS "exchange: Python 3.11+ with NumPy not found; Python examples not tested")
  endif()
endif()
