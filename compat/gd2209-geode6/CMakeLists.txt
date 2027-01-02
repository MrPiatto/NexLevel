cmake_minimum_required(VERSION 3.21)
# NexLevel build for GD 2.2091 (Geode v6). The code, resources and settings are in compat/gd2208-geode5;
# at configure time this folder gets a copy of them, with mod.json written for Geode v6 / GD 2.2091.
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

# mod.json: the sources' one with this target's Geode and GD versions.
file(READ ${NEXLEVEL_MOD}/mod.json NEXLEVEL_MOD_JSON)
string(REGEX REPLACE "\"geode\": \"[^\"]*\"" "\"geode\": \"${NEXLEVEL_GEODE_VERSION}\"" NEXLEVEL_MOD_JSON "${NEXLEVEL_MOD_JSON}")
string(REGEX REPLACE "\"win\": \"[^\"]*\"" "\"win\": \"${NEXLEVEL_GD_VERSION}\",\n\t\t\"android\": \"${NEXLEVEL_GD_VERSION}\"" NEXLEVEL_MOD_JSON "${NEXLEVEL_MOD_JSON}")
# A setting that is only written here.
string(REPLACE "\"settings\": {" "\"settings\": {
		\"show-cursors\": {
			\"type\": \"bool\",
			\"name\": \"Show mouse pointers\",
			\"description\": \"See where the other players' mouse is, with their name.\",
			\"default\": true
		}," NEXLEVEL_MOD_JSON "${NEXLEVEL_MOD_JSON}")
file(WRITE ${CMAKE_CURRENT_SOURCE_DIR}/mod.json "${NEXLEVEL_MOD_JSON}")
# Logo from the sources; mod page and changelog from texts/.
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
# The key that tells the servers this is an official build (core: relay/build_key.hpp). From the environment
# (GitHub secret NEXLEVEL_BUILD_KEY) or keys/build-key.txt; never in the repository. Without it the mod builds
# and works, but not with our servers once they only take official builds.
set(NEXLEVEL_KEY "$ENV{NEXLEVEL_BUILD_KEY}")
set(NEXLEVEL_KEY_FILE ${NEXLEVEL_ROOT}/keys/build-key.txt)
if (NOT NEXLEVEL_KEY AND EXISTS ${NEXLEVEL_KEY_FILE})
    file(READ ${NEXLEVEL_KEY_FILE} NEXLEVEL_KEY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NEXLEVEL_KEY_FILE})
endif()
string(STRIP "${NEXLEVEL_KEY}" NEXLEVEL_KEY)
string(TOLOWER "${NEXLEVEL_KEY}" NEXLEVEL_KEY)
string(LENGTH "${NEXLEVEL_KEY}" NEXLEVEL_KEY_LENGTH)
set(NEXLEVEL_KEY_A "0")
set(NEXLEVEL_KEY_B "0")
if (NEXLEVEL_KEY STREQUAL "")
    message(WARNING "NexLevel: no build key (keys/build-key.txt). This build can't use the official servers when they are locked.")
elseif (NOT NEXLEVEL_KEY_LENGTH EQUAL 64 OR NOT NEXLEVEL_KEY MATCHES "^[0-9a-f]+$")
    message(FATAL_ERROR "NexLevel: the build key must be 64 hex digits")
else()
    # Split in two random-looking halves, so it can't be read straight from the file.
    string(RANDOM LENGTH 64 ALPHABET "0123456789abcdef" NEXLEVEL_MASK)
    set(NEXLEVEL_KEY_A "")
    set(NEXLEVEL_KEY_B "")
    foreach(i RANGE 0 62 2)
        string(SUBSTRING "${NEXLEVEL_KEY}" ${i} 2 k)
        string(SUBSTRING "${NEXLEVEL_MASK}" ${i} 2 r)
        math(EXPR x "0x${k} ^ 0x${r}")
        string(APPEND NEXLEVEL_KEY_A "${x},")
        string(APPEND NEXLEVEL_KEY_B "0x${r},")
    endforeach()
    target_compile_definitions(${PROJECT_NAME} PRIVATE NEXLEVEL_HAS_BUILD_KEY)
endif()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/generated/nexlevel_build_key.inc
    "const volatile std::uint8_t kPartA[] = {${NEXLEVEL_KEY_A}};\nconst volatile std::uint8_t kPartB[] = {${NEXLEVEL_KEY_B}};\n")
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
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
target_sources(${PROJECT_NAME} PRIVATE ${ARGON_SOURCES})
# Argon's monocypher.c is the same Monocypher 4.0.2 as the core's: link that one (no duplicate symbols).
target_include_directories(${PROJECT_NAME} PRIVATE ${argon_src_SOURCE_DIR}/include ${argon_src_SOURCE_DIR}/src)
target_compile_definitions(${PROJECT_NAME} PRIVATE argon_EXPORTS)
target_link_libraries(${PROJECT_NAME} glaze::glaze nexlevel_monocypher)
