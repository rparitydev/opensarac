cmake_minimum_required(VERSION 3.28)  # FetchContent EXCLUDE_FROM_ALL
project(OpenSARAC VERSION 1.0.5 LANGUAGES C CXX)  # C: GameNetworkingSockets

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# SDL3: an installed package (Homebrew, vcpkg, a distribution), else the pinned source release (Linux
# distributions without SDL3 yet; offline: -DFETCHCONTENT_SOURCE_DIR_SDL3=<dir>)
find_package(SDL3 CONFIG QUIET)
if(NOT TARGET SDL3::SDL3)
  include(FetchContent)
  message(STATUS "OpenSARAC: SDL3 not installed - building the pinned release")
  set(SDL_SHARED ON CACHE BOOL "" FORCE)
  set(SDL_STATIC OFF CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.4.20  # same as the macOS development machine (Homebrew)
    GIT_SHALLOW TRUE
    SYSTEM EXCLUDE_FROM_ALL)
  FetchContent_MakeAvailable(SDL3)
endif()
if(NOT MSVC)
  set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "-O2 -g")
else()
  # M_PI, no min/max macros from windows.h, UTF-8 sources, the standard's __cplusplus
  add_compile_definitions(_USE_MATH_DEFINES NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  add_compile_options(/utf-8 /Zc:__cplusplus /bigobj)
endif()

# sanitizer build (own build directory, e.g. build-asan): address + undefined behaviour; fatal with
# UBSAN_OPTIONS=halt_on_error=1 (ctest sets it), else every finding is printed and the run goes on
# (only the own targets, see the end: the fetched GameNetworkingSockets stays uninstrumented - it uses the system
# protobuf, whose inline containers do not match an instrumented caller)
option(SARAC_SANITIZE "Build with -fsanitize=address,undefined" OFF)

# Engine core: no SDL dependency (formats, VFS, game logic) -> testable, reusable by a server.
add_library(sarac_core STATIC
  src/core/crypto.cpp
  src/core/pe.cpp
  src/core/vfs.cpp
  src/core/edition.cpp
  src/core/own_texts.cpp
  src/core/game_install.cpp
  src/core/image.cpp
  src/core/textfile.cpp
  src/core/sprite.cpp
  src/core/font.cpp
  src/core/dialog.cpp
  src/core/terrain.cpp
  src/core/object.cpp
  src/core/city.cpp
  src/core/catalog.cpp
)

# Game logic / UI (SDL-free)
add_library(sarac_game STATIC
  src/game/ui.cpp
  src/game/flow.cpp
  src/game/flow_dialogs.cpp
  src/game/flow_input.cpp
  src/game/flow_money.cpp
  src/game/flow_nav.cpp
  src/game/flow_online.cpp
  src/game/flow_options.cpp
  src/game/flow_radio.cpp
  src/game/flow_refinery.cpp
  src/game/flow_sea.cpp
  src/game/view_cameras.cpp
  src/game/world_context.cpp
  src/game/transports.cpp
  src/game/flights.cpp
  src/game/weapon_copies.cpp
  src/game/sonar_display.cpp
  src/game/sprite_effects.cpp
  src/game/sea_ambient.cpp
  src/game/debris_field.cpp
  src/game/harvest_list.cpp
  src/game/harvest_beam.cpp
  src/game/dock_run.cpp
  src/game/winch_tow.cpp
  src/game/outpost_links.cpp
  src/game/refinery_links.cpp
  src/game/carcass_pieces.cpp
  src/game/animal_grid.cpp
  src/game/torpedoes.cpp
  src/game/outpost_lasers.cpp
  src/game/world.cpp
  src/game/world_animals.cpp
  src/game/world_cockpit.cpp
  src/game/world_collision.cpp
  src/game/world_combat.cpp
  src/game/world_debug.cpp
  src/game/world_harvest.cpp
  src/game/world_hud.cpp
  src/game/world_life.cpp
  src/game/world_net.cpp
  src/game/world_outposts.cpp
  src/game/world_refinery.cpp
  src/game/world_render.cpp
  src/game/world_server.cpp
  src/game/world_torpedoes.cpp
  src/game/world_tow.cpp
  src/game/world_transport.cpp
  src/game/world_update.cpp
  src/game/world_weapons.cpp
  src/game/remote.cpp
  src/game/moves.cpp
  src/game/animal_chase.cpp
  src/game/debris.cpp
  src/game/sub.cpp
  src/game/joystick.cpp
  src/game/cheats.cpp
  src/game/audio.cpp
  src/game/shop.cpp
  src/game/save.cpp
  src/game/ship.cpp
  src/game/drydock.cpp
  src/game/shipyard.cpp
  src/game/points.cpp
  src/game/police.cpp
  src/game/cargo.cpp
  src/game/inventory.cpp
  src/game/lifesupport.cpp
  src/game/weapons.cpp
  src/game/animals.cpp
  src/game/refineries.cpp
  src/game/refinery_ui.cpp
  src/game/outposts.cpp
  src/game/hud.cpp
  src/game/socrates.cpp
  src/game/radio.cpp
  src/game/private_chat.cpp
  src/game/trade.cpp
  src/game/report.cpp
  src/game/city_news.cpp
  src/game/agents.cpp
  src/game/moneylog.cpp
  src/game/keymap.cpp
  src/game/keyhelp.cpp
  src/game/itemhelp.cpp
  src/game/midi.cpp
  src/render/raster.cpp
  src/render/compose.cpp
)
target_link_libraries(sarac_game PUBLIC sarac_core)
# Hot decoders / rasterizer stay optimized in Debug builds too (texture LZW decoding dominated the self test at -O0)
if(NOT MSVC)
  set_source_files_properties(src/core/image.cpp src/core/vfs.cpp src/core/crypto.cpp src/core/terrain.cpp
                              src/game/animals.cpp src/render/raster.cpp
                              PROPERTIES COMPILE_OPTIONS "-O2")
endif()
target_include_directories(sarac_core PUBLIC src)
# the program version from project(VERSION ...) for --version and the server's login answer; the release page named
# when a login is refused for another version (A306; the server's DownloadUrl defaults to it)
set(OPENSARAC_RELEASES_URL "https://github.com/RParityDev/OpenSARAC/releases" CACHE STRING "Download page of OpenSARAC")
configure_file(src/version.h.in "${CMAKE_BINARY_DIR}/generated/opensarac_version.h" @ONLY)
target_include_directories(sarac_core PUBLIC "${CMAKE_BINARY_DIR}/generated")
# the own on-screen texts per language (core/own_texts.h): the repository's config/lang for development builds
target_compile_definitions(sarac_core PRIVATE SARAC_DEFAULT_LANG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/config/lang")
if(MSVC)
  target_compile_options(sarac_core PRIVATE /W4)
else()
  target_compile_options(sarac_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Server (SDL-free): database abstraction with the SQLite backend, player store
find_package(SQLite3 REQUIRED)
add_library(sarac_server STATIC
  src/server/db/database.cpp
  src/server/db/sqlite.cpp
  src/server/db/schema.cpp
  src/server/players.cpp
  src/server/args.cpp
  src/server/config.cpp
  src/server/server.cpp
  src/server/server_store.cpp
  src/server/server_moves.cpp
  src/server/server_combat.cpp
  src/server/server_contact.cpp
  src/server/server_cargo.cpp
  src/server/server_economy.cpp
  src/server/server_environment.cpp
  src/server/server_refineries.cpp
  src/server/server_transports.cpp
  src/server/server_outposts.cpp
  src/server/server_world.cpp
  src/server/reports.cpp
  src/server/visibility.cpp
  src/server/combat.cpp
  src/server/mines.cpp
  src/server/mine_store.cpp
  src/server/refinery_board.cpp
  src/server/refinery_store.cpp
  src/server/accounts.cpp
  src/server/cameras.cpp
  src/server/salvage.cpp
  src/server/transports.cpp
  src/server/outposts.cpp
  src/server/police.cpp
  src/server/animals.cpp
  src/server/terrain_changes.cpp
  src/server/deposits.cpp
  src/server/ram_check.cpp
  src/server/weapon_check.cpp
  src/server/tower_check.cpp
  src/server/crash_check.cpp
  src/server/game_data.cpp
  src/server/city_economy.cpp
  src/server/score_table.cpp
  src/server/economy_store.cpp
)
# default economy files of the server (EconomyDir): the repository's config/server
target_compile_definitions(sarac_server PUBLIC SARAC_DEFAULT_ECONOMY_DIR="${CMAKE_CURRENT_SOURCE_DIR}/config/server")
if(TARGET SQLite3::SQLite3)  # CMake >= 4.3 name; SQLite::SQLite3 is deprecated there
  target_link_libraries(sarac_server PUBLIC sarac_core sarac_game SQLite3::SQLite3)
else()
  target_link_libraries(sarac_server PUBLIC sarac_core sarac_game SQLite::SQLite3)
endif()
if(MSVC)
  target_compile_options(sarac_server PRIVATE /W4)
else()
  target_compile_options(sarac_server PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Network transport: GameNetworkingSockets, pinned release; an installed package (vcpkg, Linux
# distribution) is used when found, otherwise the source is fetched (offline: -DFETCHCONTENT_SOURCE_DIR_GAMENETWORKINGSOCKETS=<dir>).
find_package(GameNetworkingSockets CONFIG QUIET)
if(NOT TARGET GameNetworkingSockets::static AND NOT TARGET GameNetworkingSockets::shared)
  include(FetchContent)
  if(APPLE AND NOT OPENSSL_ROOT_DIR)
    execute_process(COMMAND brew --prefix openssl@3 OUTPUT_VARIABLE _ssl OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(_ssl)
      set(OPENSSL_ROOT_DIR "${_ssl}")
    endif()
  endif()
  # release packages for Linux: the version of libprotobuf differs between distributions, so it is linked in
  option(OPENSARAC_STATIC_PROTOBUF "Link libprotobuf statically (needs libprotobuf.a)" OFF)
  if(OPENSARAC_STATIC_PROTOBUF)
    set(Protobuf_USE_STATIC_LIBS ON)
  endif()
  set(BUILD_STATIC_LIB ON CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIB OFF CACHE BOOL "" FORCE)
  set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(BUILD_TOOLS OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(GameNetworkingSockets
    GIT_REPOSITORY https://github.com/ValveSoftware/GameNetworkingSockets.git
    GIT_TAG d534c19aa760df3fb75fd20db13ba1932b8a5463  # v1.6.1
    GIT_SHALLOW FALSE
    SYSTEM EXCLUDE_FROM_ALL)  # nothing of it in "cmake --install"
  FetchContent_MakeAvailable(GameNetworkingSockets)
endif()
add_library(sarac_net STATIC
  src/net/gns_transport.cpp
  src/net/message.cpp
  src/net/protocol.cpp
  src/net/clock.cpp
  src/net/auth.cpp
  src/net/seal.cpp
  src/net/device_key.cpp
  src/net/address.cpp
  src/net/client.cpp
)
target_include_directories(sarac_net PUBLIC src)
find_package(OpenSSL REQUIRED)  # password login (net/auth.cpp); GameNetworkingSockets uses it as well
find_package(Threads REQUIRED)  # host name lookup (net/address.cpp)
target_link_libraries(sarac_net PRIVATE OpenSSL::Crypto Threads::Threads)
if(WIN32)
  target_link_libraries(sarac_net PRIVATE ws2_32)
endif()
if(TARGET GameNetworkingSockets::static)
  target_link_libraries(sarac_net PUBLIC GameNetworkingSockets::static)
else()
  target_link_libraries(sarac_net PUBLIC GameNetworkingSockets::shared)
endif()
if(MSVC)
  target_compile_options(sarac_net PRIVATE /W4)
else()
  target_compile_options(sarac_net PRIVATE -Wall -Wextra -Wpedantic)
endif()

target_link_libraries(sarac_server PUBLIC sarac_net)
# the client's online session (SDL-free: the program and the self test drive the same code)
add_library(sarac_online STATIC src/online/session.cpp)
target_link_libraries(sarac_online PUBLIC sarac_game sarac_net)
if(MSVC)
  target_compile_options(sarac_online PRIVATE /W4)
else()
  target_compile_options(sarac_online PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_executable(sarac_server_bin src/server/main.cpp)
set_target_properties(sarac_server_bin PROPERTIES OUTPUT_NAME sarac_server)
target_link_libraries(sarac_server_bin PRIVATE sarac_server)

# Game executable (SDL3 platform layer)
add_executable(opensarac
  src/platform/main.cpp
  src/platform/app_loop.cpp
  src/platform/app_shot.cpp
  src/platform/app_world.cpp
  src/platform/music.cpp
  src/platform/keys_sdl.cpp
  src/platform/joystick_sdl.cpp
  src/platform/setup_sdl.cpp
  src/platform/screen_sdl.cpp
)
if(APPLE)
  target_link_libraries(opensarac PRIVATE "-framework AudioToolbox" "-framework CoreFoundation")
endif()
target_link_libraries(opensarac PRIVATE sarac_game sarac_net sarac_online SDL3::SDL3)
if(WIN32)
  target_link_libraries(opensarac PRIVATE winmm)
endif()
option(OPENSARAC_SOFT_MIDI "Use the built-in MIDI synth (game/midi) instead of the system synthesizer" OFF)
if(OPENSARAC_SOFT_MIDI)
  target_compile_definitions(opensarac PRIVATE OPENSARAC_SOFT_MIDI)
endif()

# Self test: decodes every asset and checks the game systems against the user's original game data; without it only
# the data-free sections run (tests/selftest_nodata.inc).
add_executable(sarac_selftest
  tests/selftest/main.cpp tests/selftest/assets.cpp tests/selftest/ship_city.cpp tests/selftest/sea.cpp
  tests/selftest/refineries.cpp tests/selftest/sea_features.cpp tests/selftest/sea_more.cpp
  tests/selftest/server_rules.cpp tests/selftest/front_end.cpp tests/selftest/server_basics.cpp
  tests/selftest/net_combat.cpp tests/selftest/net_mines.cpp tests/selftest/net_subs.cpp tests/selftest/net_cargo.cpp
  tests/selftest/net_cargo_refineries.cpp
  tests/selftest/net_outposts.cpp tests/selftest/net_animals.cpp tests/selftest/net_terrain.cpp
  tests/selftest/net_launch.cpp tests/selftest/net_sarac_info.cpp tests/selftest/net_police.cpp
  tests/selftest/net_tow.cpp tests/selftest/net_weapons.cpp tests/selftest/net_session.cpp tests/selftest/load.cpp
  tests/selftest/test_world.cpp
  tests/selftest/server_books.cpp tests/selftest/radio_install.cpp)
target_include_directories(sarac_selftest PRIVATE tests)
target_link_libraries(sarac_selftest PRIVATE sarac_server sarac_net sarac_online)  # sarac_game via sarac_server

enable_testing()
# The game directory of the full test: -DSARAC_DATA_DIR=<dir>, else OPENSARAC_DATA at configure time, else the
# developer default below the source tree. Without the game there, only the data-free test is registered.
if(DEFINED ENV{OPENSARAC_DATA})
  set(_sarac_data_default "$ENV{OPENSARAC_DATA}")
else()
  set(_sarac_data_default "${CMAKE_SOURCE_DIR}/assets/GameFiles/Sarac")
endif()
set(SARAC_DATA_DIR "${_sarac_data_default}" CACHE PATH "Original game directory (for the full self test)")
# data-free sections (label nodata; the CI runs "ctest -L nodata")
add_test(NAME selftest_nodata COMMAND sarac_selftest --no-data)
set_tests_properties(selftest_nodata PROPERTIES LABELS nodata)
# Split into shards (selftest --shard i/N) so that "ctest -j" runs them in parallel; for one system during work:
# build/sarac_selftest --only 'outpost*' <game dir>
set(SARAC_TEST_SHARDS 8 CACHE STRING "Number of selftest shards")
math(EXPR _last "${SARAC_TEST_SHARDS} - 1")
set(SARAC_HAVE_DATA OFF)
if(EXISTS "${SARAC_DATA_DIR}/DATA.ALL" OR EXISTS "${SARAC_DATA_DIR}/data.all")
  set(SARAC_HAVE_DATA ON)
  foreach(i RANGE ${_last})
    add_test(NAME selftest_${i} COMMAND sarac_selftest --require-data --shard ${i}/${SARAC_TEST_SHARDS} "${SARAC_DATA_DIR}")
    set_tests_properties(selftest_${i} PROPERTIES LABELS data)
  endforeach()
  # the program itself in its screenshot mode (the self test does not start it): an image of the game data (--asset,
  # also the list of --viewer) and a state with the world
  add_test(NAME shot_asset COMMAND opensarac --data "${SARAC_DATA_DIR}" --shot "${CMAKE_BINARY_DIR}/test_shot_asset.bmp"
           --asset "DLG\\PODLO.CCC")
  add_test(NAME shot_world COMMAND opensarac --data "${SARAC_DATA_DIR}" --shot "${CMAKE_BINARY_DIR}/test_shot_world.bmp"
           --state world)
  set_tests_properties(shot_asset shot_world PROPERTIES LABELS data)
else()
  message(STATUS "OpenSARAC: no game data in SARAC_DATA_DIR (${SARAC_DATA_DIR}) - only the data-free self test")
endif()
# MSVC mangles "class X" and "struct X" differently: a forward declaration with the other keyword links on clang/gcc
# and fails on Windows (unresolved external), so clang treats a mismatch as an error everywhere
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  foreach(t sarac_core sarac_game sarac_server sarac_net sarac_online sarac_server_bin opensarac sarac_selftest)
    target_compile_options(${t} PRIVATE -Werror=mismatched-tags)
  endforeach()
endif()
if(SARAC_SANITIZE)
  foreach(t sarac_core sarac_game sarac_server sarac_net sarac_online sarac_server_bin opensarac sarac_selftest)
    target_compile_options(${t} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(${t} PRIVATE -fsanitize=address,undefined)
  endforeach()
  # GameNetworkingSockets is built with -fno-rtti: its interface objects carry no type information, so UBSan's vptr
  # check reports every call into them ("invalid vptr"). Only the file that calls the library skips that one check.
  set_source_files_properties(src/net/gns_transport.cpp PROPERTIES COMPILE_OPTIONS -fno-sanitize=vptr)
endif()
if(SARAC_SANITIZE AND SARAC_HAVE_DATA)  # every sanitizer finding fails the shard (leak check off: SDL / GNS globals)
  foreach(i RANGE ${_last})
    set_tests_properties(selftest_${i} PROPERTIES ENVIRONMENT
      "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
  endforeach()
endif()
if(SARAC_SANITIZE)
  set_tests_properties(selftest_nodata PROPERTIES ENVIRONMENT
    "ASAN_OPTIONS=detect_leaks=0:halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
endif()

# installation (cmake --install <build> --prefix <dir>): the programs in bin, the server's rule files
# in share/opensarac/config/server (the server finds them next to its program), documentation and licence
include(GNUInstallDirs)
if(UNIX AND NOT APPLE)  # the installed programs find a fetched SDL3 in ../lib
  set_target_properties(opensarac sarac_server_bin PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()
if(WIN32)
  # the DLLs of the dependencies (vcpkg) and the Visual C++ runtime go along with the programs; system DLLs stay out
  install(TARGETS opensarac sarac_server_bin
          RUNTIME_DEPENDENCIES
            PRE_EXCLUDE_REGEXES "api-ms-.*" "ext-ms-.*"
            POST_EXCLUDE_REGEXES ".*[Ss]ystem32/.*\\.dll"
            DIRECTORIES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
          RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ${CMAKE_INSTALL_BINDIR})
  include(InstallRequiredSystemLibraries)
else()
  install(TARGETS opensarac sarac_server_bin RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
          BUNDLE DESTINATION .)
endif()
install(DIRECTORY config/server config/lang DESTINATION ${CMAKE_INSTALL_DATADIR}/opensarac/config)
foreach(_doc README.md LICENSE NOTICE.md CHANGELOG.md)
  if(EXISTS "${CMAKE_SOURCE_DIR}/${_doc}")
    install(FILES "${CMAKE_SOURCE_DIR}/${_doc}" DESTINATION ${CMAKE_INSTALL_DOCDIR})
  endif()
endforeach()
if(TARGET SDL3::SDL3-shared AND NOT APPLE)  # a fetched SDL3 goes along with the programs
  get_target_property(_sdl_imported SDL3::SDL3-shared IMPORTED)
  if(NOT _sdl_imported)
    install(TARGETS SDL3-shared RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
  endif()
endif()
