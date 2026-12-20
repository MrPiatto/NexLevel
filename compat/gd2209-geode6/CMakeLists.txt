cmake_minimum_required(VERSION 3.21)
# NexLevel build for GD 2.2091 (Geode v6). The code, resources, texts and settings are the ones of
# compat/gd2208-geode5 (one source for both games); the Geode/GD versions differ, and this build
# also has the v1.0.8 collaboration features (kCollabFeatures, with its own texts/ and settings). At configure
# time this folder gets a copy of them, with mod.json rewritten for Geode v6 / GD 2.2091.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if ("${CMAKE_SYSTEM_NAME}" STREQUAL "iOS" OR IOS)
    set(CMAKE_OSX_ARCHITECTURES "arm64")
else()
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64")
endif()
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
# Smaller mod: every function/data item in its own section, so the linker can drop what nothing uses
# (Geode builds with debug info, and lld-link then keeps unused code unless /OPT:REF is asked for).
add_compile_options(-ffunction-sections -fdata-sections)

project(NexLevel VERSION 0.1.0)

set(NEXLEVEL_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(NEXLEVEL_MOD ${NEXLEVEL_ROOT}/compat/gd2208-geode5)
set(NEXLEVEL_GEODE_VERSION "6.1.0")
set(NEXLEVEL_GD_VERSION "2.2091")

# mod.json: the 2.2081 one with this target's Geode and GD versions.
file(READ ${NEXLEVEL_MOD}/mod.json NEXLEVEL_MOD_JSON)
string(REGEX REPLACE "\"geode\": \"[^\"]*\"" "\"geode\": \"${NEXLEVEL_GEODE_VERSION}\"" NEXLEVEL_MOD_JSON "${NEXLEVEL_MOD_JSON}")
string(REGEX REPLACE "\"win\": \"[^\"]*\"" "\"win\": \"${NEXLEVEL_GD_VERSION}\",\n\t\t\"android\": \"${NEXLEVEL_GD_VERSION}\"" NEXLEVEL_MOD_JSON "${NEXLEVEL_MOD_JSON}")
# Settings only this build has (its features are not in the GD 2.2081 build).
string(REPLACE "\"settings\": {" "\"settings\": {
		\"show-cursors\": {
			\"type\": \"bool\",
			\"name\": \"Show mouse pointers\",
			\"description\": \"See where the other players' mouse is, with their name.\",
			\"default\": true
		}," NEXLEVEL_MOD_JSON "${NEXLEVEL_MOD_JSON}")
file(WRITE ${CMAKE_CURRENT_SOURCE_DIR}/mod.json "${NEXLEVEL_MOD_JSON}")
# Logo from the 2.2081 build; mod page and changelog of its own (texts/), since it has more features.
configure_file(${NEXLEVEL_MOD}/logo.png ${CMAKE_CURRENT_SOURCE_DIR}/logo.png COPYONLY)
foreach(item about.md changelog.md)
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/texts/${item} ${CMAKE_CURRENT_SOURCE_DIR}/${item} COPYONLY)
endforeach()
file(REMOVE_RECURSE ${CMAKE_CURRENT_SOURCE_DIR}/resources)
file(COPY ${NEXLEVEL_MOD}/resources DESTINATION ${CMAKE_CURRENT_SOURCE_DIR})
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NEXLEVEL_MOD}/mod.json)

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS
    ${NEXLEVEL_MOD}/src/*.cpp
    ${NEXLEVEL_ROOT}/shared-geode/src/*.cpp)

add_library(${PROJECT_NAME} SHARED ${SOURCES})
target_include_directories(${PROJECT_NAME} PRIVATE ${NEXLEVEL_MOD}/src)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    NEXLEVEL_TARGET=3
    NEXLEVEL_GEODE_MAJOR=6)
# Only unused code is dropped (/OPT:REF); identical-code folding stays off: Geode hooks need distinct functions.
if (WIN32)
    target_link_options(${PROJECT_NAME} PRIVATE "LINKER:/OPT:REF")
else()
    target_link_options(${PROJECT_NAME} PRIVATE "LINKER:--gc-sections")
endif()

# Shared Geode-free core.
set(NEXLEVEL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(${NEXLEVEL_ROOT}/core ${CMAKE_CURRENT_BINARY_DIR}/nexlevel_core)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Set GEODE_SDK to the Geode SDK for this target")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

setup_geode_mod(${PROJECT_NAME})

target_link_libraries(${PROJECT_NAME} nexlevel_core)

# Argon (MIT, Globed team): checks the player's GD account for the community server (automatic
# login). For GD 2.2091 Argon is published as a separate mod; it is compiled into NexLevel instead,
# so players don't have to install anything else.
CPMAddPackage(NAME argon_src GITHUB_REPOSITORY GlobedGD/argon GIT_TAG v2.0.0-beta.1 DOWNLOAD_ONLY YES)
CPMAddPackage(NAME glaze GITHUB_REPOSITORY stephenberry/glaze GIT_TAG v8.0.0)
file(GLOB ARGON_SOURCES ${argon_src_SOURCE_DIR}/src/*.cpp)
set(ARGON_C_SOURCES ${argon_src_SOURCE_DIR}/src/external/monocypher.c)
set_source_files_properties(${ARGON_C_SOURCES} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
target_sources(${PROJECT_NAME} PRIVATE ${ARGON_SOURCES} ${ARGON_C_SOURCES})
target_include_directories(${PROJECT_NAME} PRIVATE ${argon_src_SOURCE_DIR}/include ${argon_src_SOURCE_DIR}/src)
target_compile_definitions(${PROJECT_NAME} PRIVATE argon_EXPORTS)
target_link_libraries(${PROJECT_NAME} glaze::glaze)
