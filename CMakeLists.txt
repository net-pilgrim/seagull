cmake_minimum_required(VERSION 3.13)

project(seagull VERSION 1.8.4 LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# This CMake build mirrors the original (now removed) build.ksh / build.conf
# ksh build system:
#   - each "target" is built from a fixed list of source modules (directories)
#   - every module directory of a target is added to that target's include path
#     (the code uses  #include "foo.h"  and relies on -I<module> for each one)
#   - shared modules (common, protocol-frame, ...) are compiled independently
#     into every target that lists them, exactly as the old build did.
#
# The source dates from 2010; the compatibility flags below let it build with
# a modern g++ (missing transitive C headers, stricter default C++ standard,
# and -Werror in the original flags).
# ---------------------------------------------------------------------------

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Co-locate the executable and the dlopen'able plugin libraries.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

find_program(FLEX_EXECUTABLE  flex  REQUIRED)
find_program(BISON_EXECUTABLE bison REQUIRED)

# ---------------------------------------------------------------------------
# Compatibility layer carried by all C++ targets (was COMPAT_FLAGS in the
# original build.conf)
# ---------------------------------------------------------------------------
add_library(seagull_compat INTERFACE)
# Every consumer of this interface compiles as C++ (the generated lexer/parser
# are forced to LANGUAGE CXX; the two C tools carry their own flags), so no
# per-language generator expressions are needed here.
# The SHELL: prefix keeps each "-include <hdr>" pair intact -- without it CMake
# de-duplicates the repeated -include flags and the header names leak in as
# bare source files.
target_compile_options(seagull_compat INTERFACE
  -std=gnu++11 -fPIC -Wall -Wno-error
  # Modern libstdc++/glibc no longer pull these in transitively:
  "SHELL:-include stdio.h"
  "SHELL:-include stdlib.h"
  "SHELL:-include string.h"
  "SHELL:-include stdint.h"
  "SHELL:-include limits.h"
  "SHELL:-include time.h"
  "SHELL:-include unistd.h"
  "SHELL:-include cstddef")

# Legacy 2006 code passes string literals to char* parameters; GCC treats this
# as a warning under -Wno-error, while clang diagnoses it under its own names.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(seagull_compat INTERFACE
    -Wno-writable-strings -Wno-deprecated-writable-strings)
endif()

target_compile_definitions(seagull_compat INTERFACE _GNU_SOURCE _REENTRANT)

# Optional AddressSanitizer + UndefinedBehaviorSanitizer build. Worth a run
# now and then: this code does a lot of raw char*/ALLOC_TABLE work.
#   cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DSEAGULL_SANITIZE=ON
# then drive the usual example environments; findings surface on stderr.
option(SEAGULL_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
if(SEAGULL_SANITIZE)
  target_compile_options(seagull_compat INTERFACE
    -fsanitize=address,undefined -fno-omit-frame-pointer -g)
  target_link_options(seagull_compat INTERFACE -fsanitize=address,undefined)
  message(STATUS "Sanitizers enabled (address, undefined)")
endif()

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------
# Gather every *.cpp / *.c under the given module directories.
function(seagull_collect_sources out_var)
  set(_srcs "")
  foreach(_m ${ARGN})
    file(GLOB _msrc CONFIGURE_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/${_m}/*.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/${_m}/*.c")
    list(APPEND _srcs ${_msrc})
  endforeach()
  set(${out_var} ${_srcs} PARENT_SCOPE)
endfunction()

# Turn the module list into -I include directories.
function(seagull_module_includes out_var)
  set(_inc "")
  foreach(_m ${ARGN})
    list(APPEND _inc "${CMAKE_CURRENT_SOURCE_DIR}/${_m}")
  endforeach()
  set(${out_var} ${_inc} PARENT_SCOPE)
endfunction()

# Define a shared plugin library from a module list. First arg is the output
# file name (e.g. libtrans_ip.so); remaining args are modules.
function(seagull_add_plugin libfile)
  seagull_collect_sources(_srcs ${ARGN})
  seagull_module_includes(_inc ${ARGN})
  # Derive a valid target name from the file name.
  string(REGEX REPLACE "\\.so$" "" _outname "${libfile}")
  set(_tgt "plugin_${_outname}")
  add_library(${_tgt} SHARED ${_srcs})
  # Emit exactly <libfile> with no lib-prefix duplication or version suffix.
  set_target_properties(${_tgt} PROPERTIES
    PREFIX "" OUTPUT_NAME "${_outname}")
  target_include_directories(${_tgt} PRIVATE ${_inc})
  target_link_libraries(${_tgt} PRIVATE seagull_compat pthread)
endfunction()

# ---------------------------------------------------------------------------
# BUILD_1: seagull (main executable)
# ---------------------------------------------------------------------------
set(SEAGULL_MODULES
  common generator-common generator-core generator-model protocol-frame
  protocol-data protocol-binary protocol-binary-body-with-separator protocol-tlv
  protocol-binary-body-not-interpreted protocol-external protocol-text
  protocol-stats scenario-stats data-log transport-frame generator-traffic
  generator-ext-AgnerLib generator-scenario external-data xml-parser
  generator-stats parser-frame filter-frame command-actions generator-control)

option(SEAGULL_WITH_YAML
  "Build YAML scenario/config support via libyaml (needs libyaml headers)" OFF)

if(SEAGULL_WITH_YAML)
  find_path(YAML_INCLUDE_DIR NAMES yaml.h)
  find_library(YAML_LIBRARY NAMES yaml)
  if(NOT YAML_INCLUDE_DIR OR NOT YAML_LIBRARY)
    message(FATAL_ERROR
      "SEAGULL_WITH_YAML is ON but libyaml headers/library were not found. "
      "Install them (apt install libyaml-dev / apk add yaml-dev) or "
      "configure with -DSEAGULL_WITH_YAML=OFF.")
  endif()
  list(APPEND SEAGULL_MODULES yaml-parser)
  message(STATUS "YAML support enabled (${YAML_LIBRARY})")
endif()

seagull_collect_sources(SEAGULL_SRCS ${SEAGULL_MODULES})
seagull_module_includes(SEAGULL_INC ${SEAGULL_MODULES})

# xml-parser: generated lexer/parser (the only lex/yacc in the tree).
set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GEN_DIR})

add_custom_command(
  OUTPUT ${GEN_DIR}/y.tab.c ${GEN_DIR}/y.tab.h
  COMMAND ${BISON_EXECUTABLE} -y -d
          ${CMAKE_CURRENT_SOURCE_DIR}/xml-parser/xml_definition.y
  WORKING_DIRECTORY ${GEN_DIR}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/xml-parser/xml_definition.y
  COMMENT "[bison] xml_definition.y -> y.tab.c / y.tab.h")

add_custom_command(
  OUTPUT ${GEN_DIR}/lex.yy.c
  COMMAND ${FLEX_EXECUTABLE} -l -o ${GEN_DIR}/lex.yy.c
          ${CMAKE_CURRENT_SOURCE_DIR}/xml-parser/xml_definition.l
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/xml-parser/xml_definition.l
          ${GEN_DIR}/y.tab.h
  COMMENT "[flex] xml_definition.l -> lex.yy.c")

# Generated C is compiled as C++ (as the legacy build did with g++).
set_source_files_properties(
  ${GEN_DIR}/y.tab.c ${GEN_DIR}/lex.yy.c PROPERTIES LANGUAGE CXX)

add_executable(seagull
  ${SEAGULL_SRCS} ${GEN_DIR}/y.tab.c ${GEN_DIR}/lex.yy.c)
target_include_directories(seagull PRIVATE ${SEAGULL_INC} ${GEN_DIR})
target_compile_definitions(seagull PRIVATE
  INIT_CALL_FILTER VERSION="${PROJECT_VERSION}")
# No -lfl: xml_definition.l defines its own yywrap() (and we supply main), so
# libfl has nothing to contribute. Worse, linking it breaks any build where the
# linker cannot drop it as unneeded -- libfl references the C symbol yylex,
# while our lexer is compiled as C++ and exports a mangled one.
target_link_libraries(seagull PRIVATE seagull_compat pthread dl)
target_link_options(seagull PRIVATE -rdynamic)

if(SEAGULL_WITH_YAML)
  target_compile_definitions(seagull PRIVATE SEAGULL_WITH_YAML)
  target_include_directories(seagull PRIVATE ${YAML_INCLUDE_DIR})
  target_link_libraries(seagull PRIVATE ${YAML_LIBRARY})

  add_executable(xml2yaml
    tool-xml2yaml/xml2yaml.cpp
    xml-parser/C_XmlData.cpp
    xml-parser/C_XmlParser.cpp
    yaml-parser/C_YamlParser.cpp
    generator-core/GeneratorTrace.cpp
    generator-common/TimeUtils.cpp
    ${GEN_DIR}/y.tab.c
    ${GEN_DIR}/lex.yy.c)
  target_include_directories(xml2yaml PRIVATE
    common xml-parser yaml-parser generator-core generator-common
    ${GEN_DIR} ${YAML_INCLUDE_DIR})
  target_link_libraries(xml2yaml PRIVATE seagull_compat ${YAML_LIBRARY})
endif()

# ---------------------------------------------------------------------------
# BUILD_2 / 5 / 6 / 7 / 12: shared plugin libraries
# ---------------------------------------------------------------------------
seagull_add_plugin(libtrans_ip.so
  common protocol-frame transport-frame library-trans-ip)
seagull_add_plugin(libparser_xml.so
  common parser-frame filter-frame protocol-frame library-parser-xml)
seagull_add_plugin(libparser_h248.so
  common parser-frame filter-frame protocol-frame library-parser-h248)
seagull_add_plugin(libparser_msrp.so
  common parser-frame filter-frame protocol-frame library-parser-msrp)
seagull_add_plugin(lib_generalmethods.so
  common protocol-frame library-general-methods)

# NOTE: libtrans_extsctp is still omitted -- it needs the obsolete userland
# sctplib/socketapi stack (<sctp.h> + <ext_socket.h>); native kernel SCTP is
# available inside libtrans_ip instead (init-args="type=sctp").
# libtrans_octcap is available behind the option further below.

# ---------------------------------------------------------------------------
# BUILD_10 / 11: OpenSSL-dependent targets
#   libtrans_iptls.so -- TLS transport (used by the diameter-env *-tls configs)
#   lib_crypto.so     -- MD5 / AKAv1-MD5 digest external methods
#
# Needs the OpenSSL *development* package (Debian/Ubuntu: libssl-dev,
# Alpine: openssl-dev); the runtime .so alone is not enough. Turn off with
#   -DSEAGULL_WITH_OPENSSL=OFF
# ---------------------------------------------------------------------------
option(SEAGULL_WITH_OPENSSL
  "Build the TLS transport and the crypto library (needs OpenSSL headers)" ON)

if(SEAGULL_WITH_OPENSSL)
  find_package(OpenSSL)
  if(NOT OPENSSL_FOUND)
    message(FATAL_ERROR
      "SEAGULL_WITH_OPENSSL is ON but the OpenSSL headers were not found. "
      "Install them (apt install libssl-dev / apk add openssl-dev) or "
      "configure with -DSEAGULL_WITH_OPENSSL=OFF to skip libtrans_iptls.so "
      "and lib_crypto.so.")
  endif()

  # The 2006 code calls APIs OpenSSL 3 deprecated (SSL_library_init, the
  # low-level MD5_* one-shot functions). They still work; only the warnings
  # need silencing.
  add_library(seagull_openssl INTERFACE)
  target_link_libraries(seagull_openssl INTERFACE OpenSSL::SSL OpenSSL::Crypto)
  target_compile_options(seagull_openssl INTERFACE -Wno-deprecated-declarations)
  target_compile_definitions(seagull_openssl INTERFACE OPENSSL_NO_KRB5)

  seagull_add_plugin(libtrans_iptls.so
    common protocol-frame transport-frame library-trans-ip library-trans-tls)
  target_link_libraries(plugin_libtrans_iptls PRIVATE seagull_openssl dl)

  # library-crypto's auth.c / milenage.c / rijndael.c are C files that the
  # legacy build compiled with g++ (auth.c even includes Utils.hpp), so they
  # must keep going through the C++ compiler and the C++ compat flags here.
  seagull_add_plugin(lib_crypto.so common protocol-frame library-crypto)
  file(GLOB _crypto_c CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/library-crypto/*.c")
  set_source_files_properties(${_crypto_c} PROPERTIES LANGUAGE CXX)
  target_link_libraries(plugin_lib_crypto PRIVATE seagull_openssl dl m)

  message(STATUS "OpenSSL targets enabled (${OPENSSL_VERSION}): "
                 "libtrans_iptls.so, lib_crypto.so")
endif()

# ---------------------------------------------------------------------------
# BUILD_8 (optional): HP OpenCall TCAP transport -- libtrans_octcap.so
#
# Requires the proprietary HP OpenCall SS7/TCAP SDK: headers under
# <OC_ROOT>/include and libntl / libTTL / libTTLBase under <OC_ROOT>/lib.
# OFF by default because those are not redistributable and are absent on most
# machines. Enable with:
#   cmake -S . -B build -DSEAGULL_WITH_OCTCAP=ON [-DOC_ROOT=/opt/OC]
#
# NOTE: on a modern Linux kernel the bundled octcap_include/OC/oc_limits.h
# does  #include <asm/page.h>  (removed from current kernel headers) to get
# PAGE_SIZE. An OpenCall-equipped host provides that header; elsewhere a small
# shim defining PAGE_SIZE is needed before this will compile.
# ---------------------------------------------------------------------------
option(SEAGULL_WITH_OCTCAP
  "Build the HP OpenCall TCAP transport (requires the OpenCall SDK)" OFF)

if(SEAGULL_WITH_OCTCAP)
  set(OC_ROOT "/opt/OC" CACHE PATH "Root of the HP OpenCall SDK")
  find_path(OC_INCLUDE_DIR NAMES TCAP_common.h HINTS "${OC_ROOT}/include")
  find_library(OC_NTL_LIB     ntl     HINTS "${OC_ROOT}/lib")
  find_library(OC_TTL_LIB     TTL     HINTS "${OC_ROOT}/lib")
  find_library(OC_TTLBASE_LIB TTLBase HINTS "${OC_ROOT}/lib")

  if(NOT OC_INCLUDE_DIR OR NOT OC_NTL_LIB OR NOT OC_TTL_LIB OR NOT OC_TTLBASE_LIB)
    message(FATAL_ERROR
      "SEAGULL_WITH_OCTCAP=ON but the HP OpenCall SDK was not found under "
      "'${OC_ROOT}'. Need <OC_ROOT>/include (TCAP_common.h) and "
      "libntl/libTTL/libTTLBase in <OC_ROOT>/lib -- pass -DOC_ROOT=<path>.")
  endif()

  set(OCTCAP_MODULES
    common transport-frame protocol-frame library-trans-octcap32)
  seagull_collect_sources(OCTCAP_SRCS ${OCTCAP_MODULES})
  seagull_module_includes(OCTCAP_INC ${OCTCAP_MODULES})

  add_library(plugin_libtrans_octcap SHARED ${OCTCAP_SRCS})
  set_target_properties(plugin_libtrans_octcap PROPERTIES
    PREFIX "" OUTPUT_NAME "trans_octcap")   # -> libtrans_octcap.so
  target_include_directories(plugin_libtrans_octcap PRIVATE
    ${OCTCAP_INC} ${OC_INCLUDE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/octcap_include)
  target_compile_definitions(plugin_libtrans_octcap PRIVATE TCAP_API100)
  target_link_libraries(plugin_libtrans_octcap PRIVATE
    seagull_compat pthread m
    ${OC_NTL_LIB} ${OC_TTL_LIB} ${OC_TTLBASE_LIB})
  message(STATUS "OpenCall TCAP transport enabled (OC_ROOT=${OC_ROOT})")
endif()

# ---------------------------------------------------------------------------
# Optional: library-java-synchro
#
# The Java side of the "synchro" control link (see library-java-synchro/
# README.txt). It was never part of build.conf -- it shipped with its own
# Makefile, which still works standalone. This target just makes it reachable
# from the single build system. OFF by default because it needs a JDK:
#   cmake -S . -B build -DSEAGULL_WITH_JAVA_SYNCHRO=ON
# ---------------------------------------------------------------------------
option(SEAGULL_WITH_JAVA_SYNCHRO
  "Compile the Java synchronization library (needs a JDK)" OFF)

if(SEAGULL_WITH_JAVA_SYNCHRO)
  find_package(Java COMPONENTS Development REQUIRED)

  set(JSYNCHRO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/library-java-synchro)
  set(JSYNCHRO_SRCS
    ${JSYNCHRO_DIR}/C_SynchroSemaphore.java
    ${JSYNCHRO_DIR}/E_SynchroLost.java
    ${JSYNCHRO_DIR}/C_SynchroCmd.java
    ${JSYNCHRO_DIR}/C_SynchroThread.java
    ${JSYNCHRO_DIR}/synchro_usage.java)
  set(JSYNCHRO_OUT ${CMAKE_BINARY_DIR}/java-synchro)

  # The classes are mutually dependent, so javac compiles the set in one pass.
  add_custom_command(
    OUTPUT ${JSYNCHRO_OUT}/synchro_usage.class
    COMMAND ${CMAKE_COMMAND} -E make_directory ${JSYNCHRO_OUT}
    COMMAND ${Java_JAVAC_EXECUTABLE} -nowarn -d ${JSYNCHRO_OUT} ${JSYNCHRO_SRCS}
    DEPENDS ${JSYNCHRO_SRCS}
    COMMENT "[javac] library-java-synchro -> java-synchro/*.class")

  add_custom_target(java_synchro ALL
    DEPENDS ${JSYNCHRO_OUT}/synchro_usage.class)
  message(STATUS "Java synchro library enabled (${Java_JAVAC_EXECUTABLE})")
endif()

# ---------------------------------------------------------------------------
# BUILD_3 / 4: standalone C tools (plain gcc, C compatibility subset)
# ---------------------------------------------------------------------------
add_executable(csvextract tool-csvextract/csvextract.c)
add_executable(csvsplit   tool-csvsplit/csvsplit.c)
foreach(_ctool csvextract csvsplit)
  target_compile_options(${_ctool} PRIVATE
    -Wall -Wno-error
    "SHELL:-include stdio.h"
    "SHELL:-include stdlib.h"
    "SHELL:-include string.h")
endforeach()
