cmake_minimum_required(VERSION 3.25)
project(ebony VERSION 1.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Install into the home directory by default: no sudo needed, and the launcher finds the shortcut
# in ~/.local/share/applications.
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  set(CMAKE_INSTALL_PREFIX "$ENV{HOME}/.local" CACHE PATH "Install prefix" FORCE)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Concurrent Network DBus LinguistTools
        OPTIONAL_COMPONENTS Pdf WaylandClient GuiPrivate)

# ---------- Luau (plugin scripts) ----------
# A fixed version, so that Ebony is checked against exactly this Luau. To try another one at build time:
#   -DEBONY_LUAU_TAG=<tag>            another release or a nightly (needs network)
#   -DEBONY_LUAU_SOURCE_DIR=<path>    a Luau source folder on disk (no network)
set(EBONY_LUAU_DEFAULT_TAG "0.751")
set(EBONY_LUAU_TAG "${EBONY_LUAU_DEFAULT_TAG}" CACHE STRING "Luau tag to build")
set(EBONY_LUAU_SOURCE_DIR "" CACHE PATH "Use this Luau source folder instead of downloading")
set(LUAU_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(LUAU_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LUAU_BUILD_WEB OFF CACHE BOOL "" FORCE)
include(FetchContent)
if(EBONY_LUAU_SOURCE_DIR)
  FetchContent_Declare(luau SOURCE_DIR "${EBONY_LUAU_SOURCE_DIR}")
  message(WARNING "Luau: using ${EBONY_LUAU_SOURCE_DIR}, not the version Ebony was checked with (${EBONY_LUAU_DEFAULT_TAG}). Stability is not guaranteed.")
else()
  FetchContent_Declare(luau
          GIT_REPOSITORY https://github.com/luau-lang/luau.git
          GIT_TAG ${EBONY_LUAU_TAG}
          GIT_SHALLOW TRUE)
  if(NOT EBONY_LUAU_TAG STREQUAL EBONY_LUAU_DEFAULT_TAG)
    message(WARNING "Luau: ${EBONY_LUAU_TAG} instead of ${EBONY_LUAU_DEFAULT_TAG}, which Ebony was checked with. Stability is not guaranteed.")
  endif()
endif()
FetchContent_MakeAvailable(luau)
# Ebony needs only Luau.VM and Luau.Compiler (and what they depend on): the type checker and the
# rest are not built unless something asks for them.
foreach(t Luau.Analysis Luau.CodeGen Luau.Require Luau.RequireNavigator Luau.Config Luau.EqSat)
  if(TARGET ${t})
    set_target_properties(${t} PROPERTIES EXCLUDE_FROM_ALL TRUE)
  endif()
endforeach()
# GCC 16 reports -Warray-bounds in the garbage collector of Luau 0.751; it is their code, not ours.
if(TARGET Luau.VM)
  target_compile_options(Luau.VM PRIVATE -Wno-array-bounds)
endif()
message(STATUS "Luau: ${EBONY_LUAU_TAG}")

add_executable(ebony
        src/main.cpp src/Theme.cpp src/Icons.cpp src/Sidebar.cpp src/PreviewPanel.cpp
        src/Banner.cpp src/FileOps.cpp src/OperationQueue.cpp src/OperationsPanel.cpp
        src/TabbedPane.cpp src/Keymap.cpp src/SyntaxHighlighter.cpp
        src/BreadcrumbBar.cpp src/CommandPalette.cpp src/FileSystemPane.cpp src/MainWindow.cpp
        src/SearchEngine.cpp src/SearchResults.cpp
        src/FsUtil.cpp src/InfoPanel.cpp src/OpenWith.cpp
        src/CloseButton.cpp src/BackgroundBlur.cpp
        src/Archive.cpp src/CompressPanel.cpp
        src/ImageConvert.cpp src/ImagePanel.cpp
        src/SettingsPanel.hpp
        src/Settings.cpp
        src/Settings.hpp
        src/Language.cpp src/Language.hpp
        src/SettingsPanel.cpp
        src/ArchiveView.cpp
        src/PasswordPanel.cpp
        src/Plugins.cpp
        src/PluginService.cpp
        src/PickerDialog.cpp
        src/FileChooserBackend.cpp
        src/FileManagerService.cpp
        src/ShortcutsPanel.cpp
        src/TagPanel.cpp
        src/Tags.cpp
        src/Udisks.cpp)

target_compile_options(ebony PRIVATE
        -Wall -Wextra -Wpedantic
        $<$<CONFIG:Release>:-O2 -fno-plt>)
target_compile_definitions(ebony PRIVATE
        QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII QT_USE_QSTRINGBUILDER
        EBONY_VERSION="${PROJECT_VERSION}")
target_link_libraries(ebony PRIVATE
        Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Concurrent Qt6::Network Qt6::DBus
        Luau.VM Luau.Compiler)

# Built-in example themes: written to ~/.config/ebony/themes on the first launch (ThemeManager::ensureExample).
qt_add_resources(ebony themes
        PREFIX "/themes"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples"
        FILES docs/examples/AeroGlass.ebtheme)

# Blur behind a translucent window, asked from the compositor (ext-background-effect-v1).
# Optional: needs Qt6 WaylandClient (qt6-wayland) and the protocol file from wayland-protocols.
find_package(PkgConfig QUIET)
if(TARGET Qt6::WaylandClient AND TARGET Qt6::GuiPrivate AND PkgConfig_FOUND)
  pkg_get_variable(EBONY_WP_DIR wayland-protocols pkgdatadir)
  set(EBONY_BLUR_XML "${EBONY_WP_DIR}/staging/ext-background-effect/ext-background-effect-v1.xml")
  if(EBONY_WP_DIR AND EXISTS "${EBONY_BLUR_XML}")
    qt6_generate_wayland_protocol_client_sources(ebony PRIVATE_CODE FILES "${EBONY_BLUR_XML}")
    target_link_libraries(ebony PRIVATE Qt6::WaylandClient Qt6::GuiPrivate)
    target_compile_definitions(ebony PRIVATE EBONY_HAS_BLUR_PROTOCOL)
    message(STATUS "Background blur: ext-background-effect-v1 enabled")
  else()
    message(STATUS "Background blur: protocol file not found, disabled")
  endif()
else()
  message(STATUS "Background blur: Qt6 WaylandClient or pkg-config not found, disabled")
endif()

# Translations: translations/ebony_<lang>.ts -> <build>/i18n/ebony_<lang>.qm -> embedded as :/i18n/ (src/Language.cpp).
# qt_add_translations() breaks on a project path with a space ("C++ Projects/..."), so lrelease is called directly.
set(EBONY_QM_FILES "")
foreach(lang ru uk de)
  set(ts "${CMAKE_CURRENT_SOURCE_DIR}/translations/ebony_${lang}.ts")
  set(qm "${CMAKE_CURRENT_BINARY_DIR}/i18n/ebony_${lang}.qm")
  add_custom_command(OUTPUT "${qm}"
          COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/i18n"
          COMMAND Qt6::lrelease "${ts}" -qm "${qm}"
          DEPENDS "${ts}"
          VERBATIM)
  list(APPEND EBONY_QM_FILES "${qm}")
endforeach()
add_custom_target(ebony_translations DEPENDS ${EBONY_QM_FILES})
add_dependencies(ebony ebony_translations)
qt_add_resources(ebony translations
        PREFIX "/i18n"
        BASE "${CMAKE_CURRENT_BINARY_DIR}/i18n"
        FILES ${EBONY_QM_FILES})

if(TARGET Qt6::Pdf)
  target_link_libraries(ebony PRIVATE Qt6::Pdf)
  # The macro keeps its old name: it is used in PreviewPanel.cpp
  target_compile_definitions(ebony PRIVATE MANGO_HAS_PDF)
  message(STATUS "Qt6 Pdf: found, PDF preview enabled")
else()
  message(STATUS "Qt6 Pdf: not found, PDF preview disabled")
endif()

option(EBONY_CLANG_TIDY "Run clang-tidy" OFF)
if(EBONY_CLANG_TIDY)
  set_target_properties(ebony PROPERTIES CXX_CLANG_TIDY
          "clang-tidy;--quiet;--removed-arg=-mno-direct-extern-access")
endif()

include(CheckIPOSupported)
check_ipo_supported(RESULT ipo_ok OUTPUT ipo_msg)
if(ipo_ok)
  set_property(TARGET ebony PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()

# ---------- Install: cmake --build <build> --target install ----------
include(GNUInstallDirs)
install(TARGETS ebony RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/ebony.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/ebony.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
configure_file(data/org.freedesktop.FileManager1.service.in ${CMAKE_CURRENT_BINARY_DIR}/org.freedesktop.FileManager1.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.freedesktop.FileManager1.service DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/services)
install(FILES data/ebony.portal DESTINATION ${CMAKE_INSTALL_DATADIR}/xdg-desktop-portal/portals)
configure_file(data/org.freedesktop.impl.portal.desktop.ebony.service.in ${CMAKE_CURRENT_BINARY_DIR}/org.freedesktop.impl.portal.desktop.ebony.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.freedesktop.impl.portal.desktop.ebony.service DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/services)
install(FILES docs/THEMES.md docs/PLUGINS.md DESTINATION ${CMAKE_INSTALL_DOCDIR})

# Search engine benchmark: cmake --build build-release --target searchbench
add_executable(searchbench EXCLUDE_FROM_ALL tools/searchbench.cpp src/SearchEngine.cpp)
target_include_directories(searchbench PRIVATE src)
target_compile_options(searchbench PRIVATE -Wall -Wextra -O2)
target_link_libraries(searchbench PRIVATE Qt6::Core)