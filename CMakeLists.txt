cmake_minimum_required(VERSION 3.31)

project(WinLtfs VERSION 1.2.0 LANGUAGES C RC)

set(WINLTFS_VERSION "${PROJECT_VERSION}" CACHE STRING "Version shown to users, such as 1.2.0 or 1.2.0.post39+g39cf753")
set(WINLTFS_FILE_VERSION "${PROJECT_VERSION}.0" CACHE STRING "Numeric four-part file version")
string(REPLACE "." "," WINLTFS_FILE_VERSION_COMMAS "${WINLTFS_FILE_VERSION}")

if(NOT (CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"))
	message(FATAL_ERROR "WinLtfs builds with clang-cl from LLVM: configure with one of the CMake presets")
endif()

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Static vcruntime, OS-provided Universal CRT: the binaries need nothing beyond Windows itself.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_link_options(
	"$<$<CONFIG:Debug>:/NODEFAULTLIB:libucrtd.lib;ucrtd.lib>"
	"$<$<NOT:$<CONFIG:Debug>>:/NODEFAULTLIB:libucrt.lib;ucrt.lib>")

add_compile_definitions(
	WIN32_LEAN_AND_MEAN NOMINMAX
	_WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000007
	PACKAGE_NAME="LTFS"
	PACKAGE_VERSION="${WINLTFS_VERSION}"
	WINLTFS_FILE_VERSION_COMMAS=${WINLTFS_FILE_VERSION_COMMAS})
add_compile_options(
	"$<$<COMPILE_LANGUAGE:C>:/utf-8;/W4;/guard:cf;/Gy;/Gw;/Brepro>"
	"$<$<COMPILE_LANGUAGE:RC>:/nologo>")
set(CMAKE_COMPILE_WARNING_AS_ERROR ON CACHE BOOL "Treat compiler warnings as errors")
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
# Debug info in each object; the linker writes one PDB per binary, in every configuration
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded)
# /Brepro and /PDBALTPATH: the same sources and toolchain give byte-identical binaries
add_link_options(/DEBUG /OPT:REF "$<$<CONFIG:Release>:/OPT:ICF>" /guard:cf /CETCOMPAT /INCREMENTAL:NO
	/Brepro /PDBALTPATH:%_PDB%)

include_directories("${CMAKE_SOURCE_DIR}/src")

find_path(WINFSP_DIR inc/winfsp/winfsp.h
	HINTS ENV WINFSP
	PATHS "[HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\WinFsp;InstallDir]" "C:/Program Files (x86)/WinFsp"
	NO_DEFAULT_PATH REQUIRED)
add_library(winfsp INTERFACE)
target_include_directories(winfsp SYSTEM INTERFACE "${WINFSP_DIR}/inc")
target_link_libraries(winfsp INTERFACE "${WINFSP_DIR}/lib/winfsp-x64.lib" delayimp)
target_link_options(winfsp INTERFACE /DELAYLOAD:winfsp-x64.dll)

add_subdirectory(src)

install(FILES LICENSE DESTINATION .)
install(DIRECTORY licenses DESTINATION .)
