include(GNUInstallDirs)

function(ExtractZipArchive ZIP_FILE OUTPUT_DIR)
    if(CMAKE_VERSION VERSION_LESS 3.18)
        # Use the older method for versions prior to CMake 3.18
        execute_process(COMMAND unzip -o "${ZIP_FILE}" -d "${OUTPUT_DIR}")
    else()
        # Use the newer method introduced in CMake 3.18 and later
        file(ARCHIVE_EXTRACT INPUT ${ZIP_FILE} DESTINATION ${OUTPUT_DIR})
    endif()
endfunction()

# Downloads URL to FILE unless FILE is there already, and checks FILE's SHA-256 either way against the
# value of the cache variable named SHA256_VAR.
#
# Sets RESULT_VAR to TRUE when FILE is present with the expected hash, and to FALSE when it is absent
# and could not be downloaded (no network, say); whether that is fatal is the caller's. A file whose
# hash is wrong is always fatal: a fresh download (FILE.part) is removed first, but a FILE that was
# there already is left alone -- it may be the user's -- and the message says what to do about it.
function(LibunicodeDownloadVerified URL FILE SHA256_VAR RESULT_VAR)
    set(_expected "${${SHA256_VAR}}")
    set(_file "${FILE}")
    if(NOT EXISTS "${FILE}")
        set(_file "${FILE}.part")
        file(DOWNLOAD "${URL}" "${_file}" TIMEOUT ${LIBUNICODE_DOWNLOAD_TIMEOUT} STATUS _status)
        list(GET _status 0 _code)
        if(NOT _code EQUAL 0)
            list(GET _status 1 _message)
            file(REMOVE "${_file}")
            message(WARNING "[libunicode] Could not download ${URL}: ${_message}")
            set(${RESULT_VAR} FALSE PARENT_SCOPE)
            return()
        endif()
    endif()
    file(SHA256 "${_file}" _actual)
    if(NOT _actual STREQUAL _expected)
        if(_file STREQUAL FILE)
            message(FATAL_ERROR
                "[libunicode] ${FILE} has SHA-256 ${_actual}, expected ${_expected}. "
                "Replace it with the file from ${URL} (or delete it to download it again), or, if it is "
                "the intended file, configure with -D${SHA256_VAR}=${_actual}.")
        endif()
        file(REMOVE "${_file}")
        message(FATAL_ERROR
            "[libunicode] ${URL} downloaded with SHA-256 ${_actual}, expected ${_expected}; the "
            "download was discarded. If the published file is meant to differ, set ${SHA256_VAR}.")
    endif()
    if(NOT _file STREQUAL FILE)
        file(RENAME "${_file}" "${FILE}")
    endif()
    set(${RESULT_VAR} TRUE PARENT_SCOPE)
endfunction()

# Check whether all auto-generated source files already exist.
# When they do, skip UCD download and the code-generation pipeline.
set(_LIBUNICODE_GENERATED_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/ucd.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ucd.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/ucd_enums.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/ucd_fmt.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/ucd_ostream.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/case_normalization_data.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/codepoint_properties_data.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/codepoint_properties_data.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/codepoint_properties_names.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/idna_mapping_data.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/idna_mapping_data.cpp"
)

set(LIBUNICODE_HAS_PREGENERATED_FILES TRUE)
foreach(_gen_file IN LISTS _LIBUNICODE_GENERATED_FILES)
    if(NOT EXISTS "${_gen_file}")
        set(LIBUNICODE_HAS_PREGENERATED_FILES FALSE)
        break()
    endif()
endforeach()

# The generated files are build outputs that happen to land in the source tree, so "they exist"
# alone is not evidence that they are current. If any tablegen source is newer than the oldest
# generated file, an earlier build produced them from different rules and reusing them would compile
# the library against a table that silently disagrees with its own generator -- a stale table cannot
# fail the build, it only makes the tests wrong. Treat that as "not pregenerated" and regenerate.
if(LIBUNICODE_HAS_PREGENERATED_FILES)
    file(GLOB _LIBUNICODE_TABLEGEN_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/tablegen/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tablegen/*.h"
    )
    foreach(_tablegen_source IN LISTS _LIBUNICODE_TABLEGEN_SOURCES)
        foreach(_gen_file IN LISTS _LIBUNICODE_GENERATED_FILES)
            # IS_NEWER_THAN is also true when the two timestamps are EQUAL, which is the normal case
            # for a source tarball whose files were all unpacked at once. Asking in both directions
            # makes this a strict comparison, so shipping the generated files alongside the generator
            # does not force a needless UCD download on whoever builds from that tarball.
            if("${_tablegen_source}" IS_NEWER_THAN "${_gen_file}"
               AND NOT "${_gen_file}" IS_NEWER_THAN "${_tablegen_source}")
                message(STATUS "[libunicode] ${_tablegen_source} is newer than generated sources; regenerating.")
                set(LIBUNICODE_HAS_PREGENERATED_FILES FALSE)
                break()
            endif()
        endforeach()
        if(NOT LIBUNICODE_HAS_PREGENERATED_FILES)
            break()
        endif()
    endforeach()
endif()

# Emscripten cannot run the generator it would need, so a stale table there is undetectable at build
# time and ships as a wasm library whose widths disagree with the native one. Say so loudly.
if(EMSCRIPTEN AND NOT LIBUNICODE_HAS_PREGENERATED_FILES)
    message(WARNING
        "[libunicode] Generated sources are out of date with respect to tablegen/, but tablegen "
        "cannot run under Emscripten. Build natively once to refresh them, otherwise this wasm "
        "build will use a table that does not match its generator.")
endif()

# Automatically fetch Unicode database if not present.
# Skip download entirely when all generated files already exist on disk,
# since neither mktables.py nor unicode_tablegen will need to run.
if(LIBUNICODE_HAS_PREGENERATED_FILES)
    message(STATUS "[libunicode] All generated source files found; skipping UCD download and code generation.")
else()
    # The UCD and the IDNA Mapping Table are both needed to generate the tables, so each one that is
    # neither on disk nor downloadable fails the configure the same way: with a message naming the
    # cache variable that points at a local copy.
    if(NOT IS_DIRECTORY "${LIBUNICODE_UCD_DIR}")
        if(NOT EXISTS "${LIBUNICODE_UCD_ZIP_FILE}")
            file(DOWNLOAD ${LIBUNICODE_UCD_ZIP_DOWNLOAD_URL} ${LIBUNICODE_UCD_ZIP_FILE} SHOW_PROGRESS
                 TIMEOUT ${LIBUNICODE_DOWNLOAD_TIMEOUT}
                 STATUS LIBUNICODE_UCD_ZIP_DOWNLOAD_STATUS EXPECTED_MD5 ${LIBUNICODE_UCD_MD5})
            list(GET LIBUNICODE_UCD_ZIP_DOWNLOAD_STATUS 0 _code)
            if(NOT _code EQUAL 0)
                list(GET LIBUNICODE_UCD_ZIP_DOWNLOAD_STATUS 1 _message)
                file(REMOVE "${LIBUNICODE_UCD_ZIP_FILE}")
                message(FATAL_ERROR
                    "[libunicode] Could not download ${LIBUNICODE_UCD_ZIP_DOWNLOAD_URL}: ${_message}. "
                    "The UCD is required to generate the tables; set LIBUNICODE_UCD_DIR to an extracted copy.")
            endif()
        endif()
        ExtractZipArchive("${LIBUNICODE_UCD_ZIP_FILE}" "${LIBUNICODE_UCD_DIR}")
    endif()
    set(LIBUNICODE_IDNA_MAPPING_TABLE "${LIBUNICODE_IDNA_DIR}/IdnaMappingTable.txt")
    LibunicodeDownloadVerified("${LIBUNICODE_IDNA_DOWNLOAD_URL}/IdnaMappingTable.txt"
                               "${LIBUNICODE_IDNA_MAPPING_TABLE}"
                               LIBUNICODE_IDNA_MAPPING_TABLE_SHA256
                               _LIBUNICODE_HAVE_IDNA_MAPPING_TABLE)
    if(NOT _LIBUNICODE_HAVE_IDNA_MAPPING_TABLE)
        message(FATAL_ERROR
            "[libunicode] IdnaMappingTable.txt is required to generate the IDNA tables; set "
            "LIBUNICODE_IDNA_DIR to a directory holding a copy.")
    endif()
endif()

# The UTS #46 conformance test reads IdnaTestV2.txt. Without it (no network at configure time) the
# test is skipped with a message rather than failing the build.
set(LIBUNICODE_IDNA_TEST_FILE "")
if(LIBUNICODE_TESTING)
    LibunicodeDownloadVerified("${LIBUNICODE_IDNA_DOWNLOAD_URL}/IdnaTestV2.txt"
                               "${LIBUNICODE_IDNA_DIR}/IdnaTestV2.txt"
                               LIBUNICODE_IDNA_TEST_SHA256
                               _LIBUNICODE_HAVE_IDNA_TEST)
    if(_LIBUNICODE_HAVE_IDNA_TEST)
        set(LIBUNICODE_IDNA_TEST_FILE "${LIBUNICODE_IDNA_DIR}/IdnaTestV2.txt")
    endif()
endif()

# =========================================================================================================

set(LIBUNICODE_LIB_MODE)
if(LIBUNICODE_BUILD_STATIC)
    set(LIBUNICODE_LIB_MODE "STATIC")
else()
    set(LIBUNICODE_LIB_MODE "SHARED")
endif()
message(STATUS "libunicode library build mode: ${LIBUNICODE_LIB_MODE}")

add_library(unicode_ucd ${LIBUNICODE_LIB_MODE}
    ucd.cpp
    ucd.h
    ucd_enums.h
    ucd_fmt.h
    ucd_ostream.h
)
add_library(unicode::ucd ALIAS unicode_ucd)
set_target_properties(unicode_ucd PROPERTIES
    VERSION "${PROJECT_VERSION}"
    SOVERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}"
)
target_include_directories(unicode_ucd PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>
                                              $<INSTALL_INTERFACE:include>)

# =========================================================================================================

# The code-generation pipeline (tablegen, loader) is needed only when:
# 1. Not building for Emscripten (which can't run tablegen), AND
# 2. Pre-generated files are not already present on disk.
set(LIBUNICODE_NEEDS_TABLEGEN FALSE)
if(NOT EMSCRIPTEN AND NOT LIBUNICODE_HAS_PREGENERATED_FILES)
    set(LIBUNICODE_NEEDS_TABLEGEN TRUE)
endif()

if(LIBUNICODE_NEEDS_TABLEGEN)
    # Unified C++ tablegen: self-contained, no library dependencies.
    # Generates all 9 UCD source files in a single invocation.
    add_executable(unicode_tablegen
        tablegen/tablegen_main.cpp
        tablegen/ucd_parser.cpp
        tablegen/enum_generator.cpp
        tablegen/ucd_api_generator.cpp
        tablegen/case_norm_generator.cpp
        tablegen/multistage_generator.cpp
        tablegen/idna_generator.cpp
    )
    set_target_properties(unicode_tablegen PROPERTIES CMAKE_BUILD_TYPE Release)
    target_compile_definitions(unicode_tablegen PRIVATE LIBUNICODE_UCD_VERSION="${LIBUNICODE_UCD_VERSION}")
    target_include_directories(unicode_tablegen PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

    add_custom_command(
        OUTPUT ${_LIBUNICODE_GENERATED_FILES}
        COMMAND unicode_tablegen
            "${LIBUNICODE_UCD_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}"
            "unicode::precompiled"
            "${LIBUNICODE_IDNA_MAPPING_TABLE}"
        DEPENDS unicode_tablegen
        COMMENT "Generating all UCD tables from ${LIBUNICODE_UCD_DIR}"
        VERBATIM
        USES_TERMINAL
    )
endif()

# =========================================================================================================

include(TargetArch)

if(LIBUNICODE_SIMD_IMPLEMENTATION STREQUAL "std" OR LIBUNICODE_SIMD_IMPLEMENTATION STREQUAL "intrinsics")
    NormzaliedTargetArch(_LIBUNICODE_TARGET_ARCH)
    if(_LIBUNICODE_TARGET_ARCH STREQUAL "x86_64")
        set(LIBUNICODE_SIMD_SOURCES
            simd_detector.cpp
            scan256.cpp
            scan512.cpp
            convert256.cpp
            convert512.cpp
            )
        # Select appropriate SIMD flags for the compiler
        if(MSVC AND NOT ("${CMAKE_CXX_COMPILER_ID}" MATCHES "Clang"))
            set(_SSE41_FLAGS "")  # MSVC does not need special flags for SSE4.1 intrinsics
            set(_AVX2_FLAGS "/arch:AVX2")
            set(_AVX512_FLAGS "/arch:AVX512")
        else()
            set(_SSE41_FLAGS "-msse4.1")
            set(_AVX2_FLAGS "-mavx2")
            set(_AVX512_FLAGS "-mavx512f -mavx512bw")
        endif()
        set_source_files_properties(
            convert.cpp
            PROPERTIES
            COMPILE_FLAGS
            "${_SSE41_FLAGS}"
            )
        set_source_files_properties(
            scan256.cpp convert256.cpp
            PROPERTIES
            COMPILE_FLAGS
            "${_AVX2_FLAGS}"
            )
        set_source_files_properties(
            scan512.cpp convert512.cpp
            PROPERTIES
            COMPILE_FLAGS
            "${_AVX512_FLAGS}"
            )
    endif()
endif()

add_library(unicode ${LIBUNICODE_LIB_MODE}
    capi.cpp
    case_mapping.cpp
    codepoint_properties.cpp
    convert.cpp
    emoji_segmenter.cpp
    grapheme_segmenter.cpp
    idna.cpp
    normalization.cpp
    word_segmenter.cpp
    scan.cpp
    script_segmenter.cpp
    utf8.cpp
    width.cpp
    ${LIBUNICODE_SIMD_SOURCES}

    # auto-generated by unicode_tablegen
    codepoint_properties_data.h
    codepoint_properties_data.cpp
    codepoint_properties_names.cpp
    idna_mapping_data.h
    idna_mapping_data.cpp

    # auto-generated by mkcasetables.py
    case_normalization_data.h
)

if(LIBUNICODE_SIMD_IMPLEMENTATION STREQUAL "std")
    target_compile_definitions(unicode PRIVATE LIBUNICODE_USE_STD_SIMD)
elseif(LIBUNICODE_SIMD_IMPLEMENTATION STREQUAL "intrinsics")
    target_compile_definitions(unicode PRIVATE LIBUNICODE_USE_INTRINSICS)
endif()

set(public_headers
    capi.h
    case_mapping.h
    codepoint_properties.h
    convert.h
    emoji_segmenter.h
    grapheme_segmenter.h
    idna.h
    intrinsics.h
    multistage_table_view.h
    normalization.h
    run_segmenter.h
    scan.h
    script_segmenter.h
    support.h
    utf8.h
    utf8_grapheme_segmenter.h
    width.h
    word_segmenter.h
)

set(private_headers
    convert_simd_impl.h
    multistage_table_generator.h
    scoped_timer.h
)

set_target_properties(unicode PROPERTIES PUBLIC_HEADER "${public_headers}")
set_target_properties(unicode PROPERTIES PRIVATE_HEADER "${private_headers}")
set_target_properties(unicode PROPERTIES
    VERSION "${PROJECT_VERSION}"
    SOVERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}"
)

add_library(unicode::unicode ALIAS unicode)
add_library(unicode::core ALIAS unicode)
target_include_directories(unicode PUBLIC $<BUILD_INTERFACE:${${PROJECT_NAME}_SOURCE_DIR}/src>
                                          $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(unicode PUBLIC unicode::ucd)


# {{{ clean-generated target
add_custom_target(clean-generated
    COMMAND ${CMAKE_COMMAND} -E rm -f
        "${CMAKE_CURRENT_SOURCE_DIR}/ucd.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ucd.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/ucd_enums.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/ucd_fmt.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/ucd_ostream.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/case_normalization_data.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/codepoint_properties_data.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/codepoint_properties_data.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/codepoint_properties_names.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/idna_mapping_data.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/idna_mapping_data.cpp"
    COMMENT "Removing all auto-generated UCD source files. Reconfigure to regenerate."
)
# }}}

# {{{ installation
set(LIBUNICODE_CMAKE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/libunicode" CACHE PATH "Installation directory for cmake files, a relative path that will be joined with ${CMAKE_INSTALL_PREFIX} or an absolute path.")
set(LIBUNICODE_INSTALL_CMAKE_FILES ${MASTER_PROJECT} CACHE BOOL "Decides whether or not to install CMake config and -version files.")

# Create and install package configuration and version files.
# Install library and headers.
set(_LIBUNICODE_INSTALL_TARGETS unicode_ucd unicode)
install(TARGETS ${_LIBUNICODE_INSTALL_TARGETS}
        EXPORT libunicode-targets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        PUBLIC_HEADER DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/libunicode"
        PRIVATE_HEADER DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/libunicode"
        FRAMEWORK DESTINATION "."
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

install(
    FILES
        ucd.h
        ucd_enums.h
        ucd_fmt.h
        ucd_ostream.h
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/libunicode"
)
# }}}

# {{{ Generate the version, config and target files
if(LIBUNICODE_INSTALL_CMAKE_FILES)
    # Install version, config and target files.
    include(CMakePackageConfigHelpers)

    write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/libunicode-config-version.cmake
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion
    )

    configure_package_config_file(libunicode-config.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/libunicode-config.cmake
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libunicode
    )

    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/libunicode-config.cmake
                  ${CMAKE_CURRENT_BINARY_DIR}/libunicode-config-version.cmake
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/libunicode
    )

    install(EXPORT libunicode-targets
            DESTINATION ${LIBUNICODE_CMAKE_DIR}
            NAMESPACE unicode::
    )
endif()
# }}}

# {{{ unicode_test
if(LIBUNICODE_TESTING)
    add_executable(unicode_test
        age_test.cpp
        bidi_mirroring_test.cpp
        capi_test.cpp
        case_mapping_test.cpp
        convert_test.cpp
        emoji_segmenter_test.cpp
        grapheme_segmenter_test.cpp
        idna_test.cpp
        normalization_test.cpp
        run_segmenter_test.cpp
        scan_test.cpp
        script_segmenter_test.cpp
        test_main.cpp
        unicode_test.cpp
        utf8_grapheme_segmenter_test.cpp
        utf8_test.cpp
        width_test.cpp
        word_segmenter_test.cpp
    )

    if(NOT Catch2_FOUND)
        # Suppress all warnings for embedded third-party Catch2.
        # https://github.com/catchorg/Catch2/issues/2583
        suppress_thirdparty_warnings(Catch2)
        suppress_thirdparty_warnings(Catch2WithMain)
        get_target_property(CATCH2_INCLUDE_DIRS Catch2 INTERFACE_INCLUDE_DIRECTORIES)
        target_include_directories(Catch2 SYSTEM INTERFACE ${CATCH2_INCLUDE_DIRS})
    endif()

    target_link_libraries(unicode_test unicode Catch2::Catch2WithMain)
    target_compile_definitions(unicode_test PRIVATE
        LIBUNICODE_UCD_DIR="${LIBUNICODE_UCD_DIR}"
        LIBUNICODE_IDNA_TEST_FILE="${LIBUNICODE_IDNA_TEST_FILE}"
    )
    add_test(unicode_test unicode_test)
endif()
# }}}



# {{{ unicode_benchmark
if(LIBUNICODE_BENCHMARK)
    if(NOT benchmark_FOUND)
        # Suppress all warnings for embedded third-party benchmark.
        suppress_thirdparty_warnings(benchmark)
        get_target_property(BENCHMARK_INCLUDE_DIRS benchmark INTERFACE_INCLUDE_DIRECTORIES)
        target_include_directories(benchmark SYSTEM INTERFACE ${BENCHMARK_INCLUDE_DIRS})
    endif()

    add_executable(libunicode_benchmark
        benchmark.cpp
    )
    target_compile_features(libunicode_benchmark PRIVATE cxx_std_20)
    target_link_libraries(libunicode_benchmark PRIVATE benchmark::benchmark unicode)
endif()
# }}}
