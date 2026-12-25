# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone

cmake_minimum_required(VERSION 3.26)
project(supertitle VERSION 0.4.1 LANGUAGES CXX)

# Cartella di build di NeMo-Speech.cpp contro cui collegarsi (build-cpu o build-vulkan).
set(NEMO_BUILD_DIR "" CACHE PATH "NeMo-Speech.cpp build directory (e.g. build-vulkan)")
if(NOT NEMO_BUILD_DIR)
    message(FATAL_ERROR "Pass -DNEMO_BUILD_DIR=<build-vulkan|build-cpu> (the NeMo-Speech.cpp build directory)")
endif()
get_filename_component(NEMO_BUILD_DIR "${NEMO_BUILD_DIR}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
set(NEMO_LIB "${NEMO_BUILD_DIR}/bin/libnemo_speech_asr_c.so")
if(NOT EXISTS "${NEMO_LIB}")
    message(FATAL_ERROR "Library not found: ${NEMO_LIB} (build NeMo-Speech.cpp first)")
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

# Nucleo condiviso (modelli, seconda passata, silenzio, righe)
add_library(lc_core STATIC src/core/captioner.cpp)
target_include_directories(lc_core PUBLIC
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/third_party/NeMo-Speech.cpp/include")
target_link_libraries(lc_core PUBLIC "${NEMO_LIB}" Threads::Threads)
target_compile_options(lc_core PRIVATE -Wall -Wextra)

add_executable(lc-stream src/lc-stream.cpp)
target_link_libraries(lc-stream PRIVATE lc_core)
target_compile_options(lc-stream PRIVATE -Wall -Wextra)
set_target_properties(lc-stream PROPERTIES BUILD_RPATH "${NEMO_BUILD_DIR}/bin")

# Servizio D-Bus (GDBus, da glib2-devel)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0 gio-unix-2.0)
add_executable(supertitled src/supertitled.cpp)
target_link_libraries(supertitled PRIVATE lc_core PkgConfig::GIO)
target_compile_options(supertitled PRIVATE -Wall -Wextra)
target_compile_definitions(supertitled PRIVATE LC_VERSION="${PROJECT_VERSION}")
set_target_properties(supertitled PROPERTIES BUILD_RPATH "${NEMO_BUILD_DIR}/bin")

# ---- installazione (es. -DCMAKE_INSTALL_PREFIX=$HOME/.local)
include(GNUInstallDirs)
set(LC_LIB_DIR "${CMAKE_INSTALL_LIBDIR}/supertitle")
set(LC_DOC_DIR "${CMAKE_INSTALL_FULL_DATADIR}/supertitle")
set_target_properties(supertitled PROPERTIES INSTALL_RPATH "$ORIGIN/../${LC_LIB_DIR}")
install(TARGETS supertitled RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(PROGRAMS scripts/download-models.sh DESTINATION "${CMAKE_INSTALL_BINDIR}"
        RENAME supertitle-download-models)
# unità utente systemd: /usr/lib/systemd/user per un pacchetto, altrimenti <dati>/systemd/user (~/.local)
if(CMAKE_INSTALL_PREFIX STREQUAL "/usr")
    set(LC_USER_UNIT_DEFAULT "lib/systemd/user")
else()
    set(LC_USER_UNIT_DEFAULT "${CMAKE_INSTALL_DATADIR}/systemd/user")
endif()
set(LC_USER_UNIT_DIR "${LC_USER_UNIT_DEFAULT}" CACHE STRING "systemd user unit directory")
# librerie del motore (RUNPATH $ORIGIN tra di loro): solo i nomi cercati dal loader (SONAME)
foreach(lib libnemo_speech_asr_c.so.2 libnemo_speech_asr.so libggml.so.0 libggml-base.so.0
            libggml-cpu.so.0 libggml-vulkan.so.0)
    if(EXISTS "${NEMO_BUILD_DIR}/bin/${lib}")
        file(REAL_PATH "${NEMO_BUILD_DIR}/bin/${lib}" real)
        # eseguibili (755): rpm genera le dipendenze e i debuginfo solo per gli ELF eseguibili
        install(PROGRAMS "${real}" DESTINATION "${LC_LIB_DIR}" RENAME "${lib}")
        # la build del motore lascia un RUNPATH "$ORIGIN::::" (voci vuote = cartella corrente,
        # rifiutato da check-rpaths): solo $ORIGIN, le librerie si trovano tra di loro
        install(CODE "file(RPATH_SET FILE \"\$ENV{DESTDIR}${CMAKE_INSTALL_FULL_LIBDIR}/supertitle/${lib}\" NEW_RPATH \"\\$ORIGIN\")")
    endif()
endforeach()
configure_file(data/supertitle.service.in supertitle.service @ONLY)
configure_file(data/io.github.artu72.Supertitle.service.in io.github.artu72.Supertitle.service @ONLY)
install(FILES "${CMAKE_BINARY_DIR}/supertitle.service" DESTINATION "${LC_USER_UNIT_DIR}")
install(FILES "${CMAKE_BINARY_DIR}/io.github.artu72.Supertitle.service" DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/services")
install(FILES data/engine.conf.example README.md COPYING NOTICE DESTINATION "${CMAKE_INSTALL_DATADIR}/supertitle")
# estensione GNOME Shell (da abilitare con: gnome-extensions enable supertitle@artu72.github.io)
set(LC_EXT_DIR "${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions/supertitle@artu72.github.io")
install(FILES extension/metadata.json extension/extension.js extension/engine.js
              extension/captions.js extension/engineconf.js extension/prefs.js extension/stylesheet.css
              COPYING NOTICE
        DESTINATION "${LC_EXT_DIR}")
set(LC_SCHEMA extension/schemas/org.gnome.shell.extensions.supertitle.gschema.xml)
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/schemas/gschemas.compiled"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/schemas"
    COMMAND glib-compile-schemas --strict --targetdir "${CMAKE_BINARY_DIR}/schemas"
            "${CMAKE_SOURCE_DIR}/extension/schemas"
    DEPENDS "${CMAKE_SOURCE_DIR}/${LC_SCHEMA}")
add_custom_target(lc_schemas ALL DEPENDS "${CMAKE_BINARY_DIR}/schemas/gschemas.compiled")
install(FILES "${LC_SCHEMA}" "${CMAKE_BINARY_DIR}/schemas/gschemas.compiled"
        DESTINATION "${LC_EXT_DIR}/schemas")
# traduzioni dell'estensione (testi di partenza in inglese; po/XX.po -> locale/XX/LC_MESSAGES)
file(GLOB LC_PO_FILES "${CMAKE_SOURCE_DIR}/po/*.po")
set(LC_MO_FILES)
foreach(po ${LC_PO_FILES})
    get_filename_component(lang "${po}" NAME_WE)
    set(mo "${CMAKE_BINARY_DIR}/locale/${lang}/LC_MESSAGES/supertitle.mo")
    add_custom_command(OUTPUT "${mo}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/locale/${lang}/LC_MESSAGES"
        COMMAND msgfmt --check -o "${mo}" "${po}"
        DEPENDS "${po}")
    list(APPEND LC_MO_FILES "${mo}")
    install(FILES "${mo}" DESTINATION "${LC_EXT_DIR}/locale/${lang}/LC_MESSAGES")
endforeach()
add_custom_target(lc_translations ALL DEPENDS ${LC_MO_FILES})
