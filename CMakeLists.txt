cmake_minimum_required(VERSION 3.16)
project(membrane_contact LANGUAGES CXX VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_compile_definitions(_GNU_SOURCE)

# ---- Core solver library (C++ API + C ABI + JSON facade + trial runners) --
set(MEMBRANE_LIB_SOURCES
    src/contact_solver.cpp
    src/crush_solver.cpp
    src/json_api.cpp
    src/membrane_c.cpp
    src/trial_runner.cpp
    src/crush_runner.cpp
)

add_library(membrane_contact STATIC ${MEMBRANE_LIB_SOURCES})
add_library(membrane::contact ALIAS membrane_contact)
target_include_directories(membrane_contact
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_options(membrane_contact PRIVATE -Wall -Wextra)
set_target_properties(membrane_contact PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The HTTP server helper is used by both the service and the CLI health probe.
add_library(membrane_http STATIC src/http_server.cpp)
target_include_directories(membrane_http
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/src
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_options(membrane_http PRIVATE -Wall -Wextra)

# ---- Service and CLI -------------------------------------------------------
add_executable(membrane-service src/server_main.cpp)
target_link_libraries(membrane-service PRIVATE membrane_contact membrane_http)
target_include_directories(membrane-service PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(membrane-cli src/cli_main.cpp)
target_link_libraries(membrane-cli PRIVATE membrane_contact membrane_http)
target_include_directories(membrane-cli PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)

# ---- Tooling linkage example ----------------------------------------------
add_executable(tooling-link-example examples/tooling_link.cpp)
target_link_libraries(tooling-link-example PRIVATE membrane_contact)

# ---- Test suite -------------------------------------------------------------
enable_testing()
add_executable(membrane-tests tests/test_main.cpp)
target_link_libraries(membrane-tests PRIVATE membrane_contact)
target_include_directories(membrane-tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME membrane_accuracy_and_contact
         COMMAND membrane-tests
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# ---- Install rules (tooling programs can find/link the library) ------------
install(TARGETS membrane_contact
        EXPORT MembraneContactTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(TARGETS membrane-service membrane-cli
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/membrane DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(EXPORT MembraneContactTargets
        FILE MembraneContactTargets.cmake
        NAMESPACE membrane::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/MembraneContact)

include(CMakePackageConfigHelpers)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/MembraneContactConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/MembraneContactConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/MembraneContact)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/MembraneContactConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/MembraneContactConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/MembraneContactConfigVersion.cmake"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/MembraneContact)

# Convenience pkg-config file for Makefile-based tooling.  pcfiledir makes
# the prefix relocatable (the file lives in <prefix>/lib/pkgconfig).
set(MEMBRANE_PC_FILE "${CMAKE_CURRENT_BINARY_DIR}/membrane-contact.pc")
file(WRITE "${MEMBRANE_PC_FILE}"
"prefix=\${pcfiledir}/../..
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: membrane-contact
Description: Five-point membrane contact solver (127x127, unilateral posts)
Version: ${PROJECT_VERSION}
Libs: -L\${libdir} -lmembrane_contact
Cflags: -I\${includedir}
")
install(FILES "${MEMBRANE_PC_FILE}"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)

message(STATUS "Membrane contact solver configured: "
               "build with 'cmake --build .' or use make directly")
