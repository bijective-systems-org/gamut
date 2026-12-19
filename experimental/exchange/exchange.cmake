# The experimental gamut-draft/2 exchange slice (SPEC.md beside this file),
# included by the top-level CMakeLists.txt when GAMUT_EXPERIMENTAL_EXCHANGE
# is on. Its sources join the core's objects, so the shared library carries
# its gamut_exchange_* functions; its header is not installed.

set(GAMUT_EXCHANGE_DIR ${CMAKE_CURRENT_LIST_DIR})

target_sources(gamut_core_objects PRIVATE
  ${GAMUT_EXCHANGE_DIR}/src/study.cpp
  ${GAMUT_EXCHANGE_DIR}/src/study_file.cpp
  ${GAMUT_EXCHANGE_DIR}/src/revision.cpp
  ${GAMUT_EXCHANGE_DIR}/src/publish.cpp
  ${GAMUT_EXCHANGE_DIR}/src/model.cpp
  ${GAMUT_EXCHANGE_DIR}/src/exchange_capi.cpp
  ${GAMUT_EXCHANGE_DIR}/src/model_capi.cpp
)
target_include_directories(gamut_core_objects PRIVATE ${GAMUT_EXCHANGE_DIR}/include)

# A C program evaluating a model file for rows of a query file, linked to
# the shared library as any program using it is. Built, never installed.
add_executable(exchange_evaluate_model ${GAMUT_EXCHANGE_DIR}/examples/evaluate_model.c)
target_include_directories(exchange_evaluate_model PRIVATE ${GAMUT_EXCHANGE_DIR}/include)
if(MSVC)
  target_compile_options(exchange_evaluate_model PRIVATE /W4)
else()
  target_compile_options(exchange_evaluate_model PRIVATE ${GAMUT_WARNINGS})
endif()
target_link_libraries(exchange_evaluate_model PRIVATE gamut)

if(GAMUT_BUILD_TESTS)
  # Linked to the core's objects, as the core's own tests are, so the files
  # it breaks with plain HDF5 calls and the core share one HDF5, and it can
  # hold the core's HDF5 lock.
  add_executable(exchange_tests ${GAMUT_EXCHANGE_DIR}/tests/exchange_tests.cpp
                 $<TARGET_OBJECTS:gamut_core_objects>)
  target_include_directories(exchange_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/src ${GAMUT_EXCHANGE_DIR}/include
    ${HDF5_INCLUDE_DIRS})
  target_compile_definitions(exchange_tests PRIVATE ${HDF5_DEFINITIONS} ${GAMUT_OWN_HDF5})
  target_compile_options(exchange_tests PRIVATE ${GAMUT_WARNINGS} ${GAMUT_SANITIZER_FLAGS})
  target_link_libraries(exchange_tests PRIVATE ${HDF5_HL_LIBRARIES} ${HDF5_C_LIBRARIES}
                        ZLIB::ZLIB Threads::Threads)
  add_test(NAME exchange_tests COMMAND exchange_tests
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

  # New revisions, and the publication of every new file, through the C
  # interface; and the two internal seams no C call can reach cheaply: the
  # size preflight and the tidying after publication.
  add_executable(exchange_revision_tests ${GAMUT_EXCHANGE_DIR}/tests/revision_tests.cpp
                 $<TARGET_OBJECTS:gamut_core_objects>)
  target_include_directories(exchange_revision_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/src ${GAMUT_EXCHANGE_DIR}/include
    ${GAMUT_EXCHANGE_DIR}/src)
  target_compile_options(exchange_revision_tests PRIVATE ${GAMUT_WARNINGS}
                         ${GAMUT_SANITIZER_FLAGS})
  target_link_libraries(exchange_revision_tests PRIVATE ${HDF5_HL_LIBRARIES}
                        ${HDF5_C_LIBRARIES} ZLIB::ZLIB Threads::Threads)
  add_test(NAME exchange_revision_tests COMMAND exchange_revision_tests
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

  # Models and predictions through the C interface; files broken with plain
  # HDF5 calls, so linked to the core's objects as exchange_tests is.
  add_executable(exchange_model_tests ${GAMUT_EXCHANGE_DIR}/tests/model_tests.cpp
                 $<TARGET_OBJECTS:gamut_core_objects>)
  target_include_directories(exchange_model_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/src ${GAMUT_EXCHANGE_DIR}/include
    ${HDF5_INCLUDE_DIRS})
  target_compile_definitions(exchange_model_tests PRIVATE ${HDF5_DEFINITIONS} ${GAMUT_OWN_HDF5})
  target_compile_options(exchange_model_tests PRIVATE ${GAMUT_WARNINGS} ${GAMUT_FP_FLAGS}
                         ${GAMUT_SANITIZER_FLAGS})
  target_link_libraries(exchange_model_tests PRIVATE ${HDF5_HL_LIBRARIES} ${HDF5_C_LIBRARIES}
                        ZLIB::ZLIB Threads::Threads)
  add_test(NAME exchange_model_tests COMMAND exchange_model_tests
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
    add_test(NAME exchange_example_coupled
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/coupled.py
                     $<TARGET_FILE:gamut> $<TARGET_FILE:exchange_evaluate_model>)
    add_test(NAME exchange_example_glue
             COMMAND ${Python3_EXECUTABLE} ${GAMUT_EXCHANGE_DIR}/examples/glue_test.py
                     $<TARGET_FILE:gamut>)
  else()
    message(STATUS "exchange: Python 3.11+ with NumPy not found; Python examples not tested")
  endif()
endif()
