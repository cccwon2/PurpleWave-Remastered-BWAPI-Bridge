cmake_minimum_required(VERSION 3.20)
project(jbwapi_bridge LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Reproducible MSVC CRT (/MD Release, /MDd Debug). No libstdc++ path here —
# host inject targets are MSVC-only; offline tests use the host compiler.
if(MSVC)
  cmake_policy(SET CMP0091 NEW)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

# Host inject DLL requires MSVC Win32 (SCR 1.23.10.13515 x86). Offline contract
# tests configure/build on any platform that can compile the BWAPI Client headers.
set(JBWAPI_HOST_OK FALSE)
if(WIN32 AND MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
  set(JBWAPI_HOST_OK TRUE)
elseif(WIN32 AND MSVC)
  message(STATUS
    "Host DLL/loader skipped: need cmake -A Win32 (got "
    "${CMAKE_SIZEOF_VOID_P}-byte pointers). Offline contract tests only.")
elseif(WIN32)
  message(STATUS
    "Host DLL/loader skipped: need MSVC (got non-MSVC). Offline contract tests only.")
else()
  message(STATUS
    "Host DLL/loader skipped (need MSVC Win32). Offline contract tests only.")
endif()

set(BW "${CMAKE_CURRENT_SOURCE_DIR}/vendor/bwapi")
set(SRC "${CMAKE_CURRENT_SOURCE_DIR}/src")

# Shared MSVC warning / encoding flags (clean Win32 path; no GCC/libstdc++ flags).
macro(jbwapi_msvc_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra)
  endif()
endmacro()

# ---- Vendored BWAPI client (needed by host DLL + Windows mock IPC) ----
if(JBWAPI_HOST_OK)
  file(GLOB LIB_SOURCES CONFIGURE_DEPENDS "${BW}/BWAPILIB/Source/*.cpp")
  file(GLOB CLIENT_SOURCES CONFIGURE_DEPENDS "${BW}/BWAPIClient/Source/*.cpp")
  file(GLOB SHARED_SOURCES CONFIGURE_DEPENDS "${BW}/Shared/*.cpp")
  add_library(bwapi_client STATIC ${LIB_SOURCES} ${CLIENT_SOURCES} ${SHARED_SOURCES}
    "${BW}/BWAPILIB/UnitCommand.cpp")
  target_include_directories(bwapi_client PUBLIC "${BW}/include" PRIVATE
    "${BW}/include/BWAPI/Client" "${BW}/BWAPIClient/Source" "${BW}/Shared")
  target_compile_definitions(bwapi_client PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS _SCL_SECURE_NO_WARNINGS)
  # Vendored BWAPI is noisy; silence it. Still force UTF-8 source charset.
  target_compile_options(bwapi_client PRIVATE /W0 /permissive- /utf-8)

  add_library(minhook STATIC
    vendor/minhook/src/buffer.c
    vendor/minhook/src/hook.c
    vendor/minhook/src/trampoline.c
    vendor/minhook/src/hde/hde32.c)
  target_include_directories(minhook PUBLIC vendor/minhook/include)
  target_compile_options(minhook PRIVATE /W0 /utf-8)

  add_library(command_translation STATIC src/commands.cpp)
  target_include_directories(command_translation PUBLIC src)
  jbwapi_msvc_warnings(command_translation)

  # Inject DLL: LoadLibrary entry is DllMain only — no .def / named exports needed
  # (same model as Pluto pluto-scr.dll). Keep WINDOWS_EXPORT_ALL_SYMBOLS off.
  set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS OFF)
  add_library(jbwapi-scr SHARED
    src/bridge.cpp
    src/snapshot.cpp
    src/isattackframe_diag.cpp
    src/bullets_diag.cpp
    src/bullets_reader.cpp
    src/jbwapi_server.cpp)
  target_link_libraries(jbwapi-scr PRIVATE bwapi_client minhook command_translation bcrypt user32 gdi32)
  jbwapi_msvc_warnings(jbwapi-scr)
  set_target_properties(jbwapi-scr PROPERTIES
    OUTPUT_NAME "pluto-scr"
    WINDOWS_EXPORT_ALL_SYMBOLS OFF)

  add_executable(scr-loader src/loader.cpp)
  target_compile_definitions(scr-loader PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(scr-loader PRIVATE bcrypt)
  jbwapi_msvc_warnings(scr-loader)

  # Shared AIModule DLL client host (Stardust / BananaBrain / any BWAPI 4.4 DLL).
  add_executable(bwapi-dll-host src/bwapi_dll_host.cpp)
  target_compile_definitions(bwapi-dll-host PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(bwapi-dll-host PRIVATE bwapi_client)
  jbwapi_msvc_warnings(bwapi-dll-host)
  set_target_properties(bwapi-dll-host PROPERTIES OUTPUT_NAME "bwapi-dll-host")

  install(TARGETS jbwapi-scr scr-loader bwapi-dll-host RUNTIME DESTINATION bin)
endif()

# ---- Offline contract / related tests (no live SCR) ----
# Offline tests always (region/mapclear/encode/id-tables/snapshot/layout);
# mock IPC is an extra when host OK.
include(CTest)
if(BUILD_TESTING)
  # One-island region shim (hasPath / canBuildHere); header-only GameData.
  add_executable(region-shim-contract-test tests/region_shim_contract_test.cpp)
  target_include_directories(region-shim-contract-test PRIVATE "${BW}/include")
  target_compile_definitions(region-shim-contract-test PRIVATE NOMINMAX)
  jbwapi_msvc_warnings(region-shim-contract-test)
  add_test(NAME region-shim-contract COMMAND region-shim-contract-test)

  # Rematch must clear startLocationCount / GameData before first map fill.
  add_executable(rematch-mapclear-contract-test tests/rematch_mapclear_contract_test.cpp)
  target_include_directories(rematch-mapclear-contract-test PRIVATE "${BW}/include")
  target_compile_definitions(rematch-mapclear-contract-test PRIVATE NOMINMAX)
  jbwapi_msvc_warnings(rematch-mapclear-contract-test)
  add_test(NAME rematch-mapclear-contract COMMAND rematch-mapclear-contract-test)

  # Late rematch connect at frame>0 must reissue MatchStart + unit birth events.
  add_executable(late-connect-matchstart-contract-test
      tests/late_connect_matchstart_contract_test.cpp)
  target_include_directories(late-connect-matchstart-contract-test PRIVATE "${SRC}" "${BW}/include")
  target_compile_definitions(late-connect-matchstart-contract-test PRIVATE NOMINMAX)
  jbwapi_msvc_warnings(late-connect-matchstart-contract-test)
  add_test(NAME late-connect-matchstart-contract COMMAND late-connect-matchstart-contract-test)

  # Gameless UnitCommand → legacy packet encoder.
  add_executable(jbwapi-unit-commands-test tests/jbwapi_unit_commands_test.cpp)
  target_include_directories(jbwapi-unit-commands-test PRIVATE "${SRC}")
  jbwapi_msvc_warnings(jbwapi-unit-commands-test)
  add_test(NAME jbwapi-unit-commands COMMAND jbwapi-unit-commands-test)

  # Verbosity-0 unit_commands_result accumulate / periodic / match_end flush.
  add_executable(unit-commands-result-log-test tests/unit_commands_result_log_test.cpp)
  target_include_directories(unit-commands-result-log-test PRIVATE "${SRC}")
  jbwapi_msvc_warnings(unit-commands-result-log-test)
  add_test(NAME unit-commands-result-log COMMAND unit-commands-result-log-test)

  # Offline command_translation (encode → Remaster translate) for boundary/fuzz.
  # Host builds already have command_translation; otherwise compile commands.cpp here.
  if(NOT TARGET command_translation)
    add_library(command_translation STATIC src/commands.cpp)
    target_include_directories(command_translation PUBLIC "${SRC}")
    jbwapi_msvc_warnings(command_translation)
  endif()

  # Remaster encode/translate boundary: extreme coords, bad IDs, select overflow.
  add_executable(remaster-encode-boundary-test tests/remaster_encode_boundary_test.cpp)
  target_include_directories(remaster-encode-boundary-test PRIVATE "${SRC}")
  target_link_libraries(remaster-encode-boundary-test PRIVATE command_translation)
  jbwapi_msvc_warnings(remaster-encode-boundary-test)
  add_test(NAME remaster-encode-boundary COMMAND remaster-encode-boundary-test)

  # Dedup / hot rate-limit stress (hundreds/frame, window edge, distinct units).
  add_executable(command-dedup-rate-stress-test tests/command_dedup_rate_stress_test.cpp)
  target_include_directories(command-dedup-rate-stress-test PRIVATE "${SRC}")
  jbwapi_msvc_warnings(command-dedup-rate-stress-test)
  add_test(NAME command-dedup-rate-stress COMMAND command-dedup-rate-stress-test)

  # Combat micro short windows: Move→Attack_Unit→Move not dropped at 4–8f.
  add_executable(combat-micro-rate-window-test tests/combat_micro_rate_window_test.cpp)
  target_include_directories(combat-micro-rate-window-test PRIVATE "${SRC}")
  jbwapi_msvc_warnings(combat-micro-rate-window-test)
  add_test(NAME combat-micro-rate-window COMMAND combat-micro-rate-window-test)

  # Build→Gather/Return_Cargo within 2–10f must encode (short worker windows).
  add_executable(build-then-gather-rate-window-test tests/build_then_gather_rate_window_test.cpp)
  target_include_directories(build-then-gather-rate-window-test PRIVATE "${SRC}")
  jbwapi_msvc_warnings(build-then-gather-rate-window-test)
  add_test(NAME build-then-gather-rate-window COMMAND build-then-gather-rate-window-test)

  # Idle worker Gather/Return/RC retries bypass dedup (SCR may ignore first).
  add_executable(idle-worker-reengage-test tests/idle_worker_reengage_test.cpp)
  target_include_directories(idle-worker-reengage-test PRIVATE "${SRC}")
  jbwapi_msvc_warnings(idle-worker-reengage-test)
  add_test(NAME idle-worker-reengage COMMAND idle-worker-reengage-test)

  # Move/Gather→Build(Pylon) within 1–10f must encode (short Build windows).
  add_executable(move-then-build-rate-window-test tests/move_then_build_rate_window_test.cpp)
  target_include_directories(move-then-build-rate-window-test PRIVATE "${SRC}")
  jbwapi_msvc_warnings(move-then-build-rate-window-test)
  add_test(NAME move-then-build-rate-window COMMAND move-then-build-rate-window-test)

  # Build/Land TilePosition: no 32px quantize; tile sentinel (1000,1000) filtered.
  add_executable(build-tile-coord-dedup-test tests/build_tile_coord_dedup_test.cpp)
  target_include_directories(build-tile-coord-dedup-test PRIVATE "${SRC}")
  jbwapi_msvc_warnings(build-tile-coord-dedup-test)
  add_test(NAME build-tile-coord-dedup COMMAND build-tile-coord-dedup-test)

  # Deterministic fuzz seed=1337, 10k random UnitCommands through encode+translate.
  add_executable(unit-command-fuzz-test tests/unit_command_fuzz_test.cpp)
  target_include_directories(unit-command-fuzz-test PRIVATE "${SRC}")
  target_link_libraries(unit-command-fuzz-test PRIVATE command_translation)
  jbwapi_msvc_warnings(unit-command-fuzz-test)
  add_test(NAME unit-command-fuzz COMMAND unit-command-fuzz-test)

  # Mirrored UCT/UT/Ord/Tech/Upgrade ids vs vendored BWAPI 4.4 headers.
  add_executable(bwapi44-id-tables-test tests/bwapi44_id_tables_test.cpp)
  target_include_directories(bwapi44-id-tables-test PRIVATE "${SRC}" "${BW}/include")
  target_compile_definitions(bwapi44-id-tables-test PRIVATE NOMINMAX)
  jbwapi_msvc_warnings(bwapi44-id-tables-test)
  add_test(NAME bwapi44-id-tables COMMAND bwapi44-id-tables-test)

  # Snapshot default/external lifetime (heap GameData; no SCR).
  add_executable(snapshot-lifetime-test tests/snapshot_lifetime_test.cpp)
  target_include_directories(snapshot-lifetime-test PRIVATE "${SRC}" "${BW}/include")
  target_compile_definitions(snapshot-lifetime-test PRIVATE NOMINMAX)
  jbwapi_msvc_warnings(snapshot-lifetime-test)
  add_test(NAME snapshot-lifetime COMMAND snapshot-lifetime-test)

  # Remaster CUnit/CBullet → BWAPI 4.4 Client *Data conversion (no SCR).
  add_executable(snapshot-conversion-test tests/snapshot_conversion_test.cpp)
  target_include_directories(snapshot-conversion-test PRIVATE "${SRC}" "${BW}/include")
  target_compile_definitions(snapshot-conversion-test PRIVATE NOMINMAX)
  jbwapi_msvc_warnings(snapshot-conversion-test)
  add_test(NAME snapshot-conversion COMMAND snapshot-conversion-test)

  # GameData::bullets[100] mapping + Case B diag helpers (no SCR).
  add_executable(bullet-snapshot-test tests/bullet_snapshot_test.cpp)
  target_include_directories(bullet-snapshot-test PRIVATE "${SRC}" "${BW}/include")
  target_compile_definitions(bullet-snapshot-test PRIVATE NOMINMAX)
  jbwapi_msvc_warnings(bullet-snapshot-test)
  add_test(NAME bullet-snapshot COMMAND bullet-snapshot-test)

  # Event emit order + map/vision tile decode vs BWAPI 4.4 (no SCR).
  add_executable(snapshot-events-map-test tests/snapshot_events_map_test.cpp)
  target_include_directories(snapshot-events-map-test PRIVATE "${SRC}" "${BW}/include")
  target_compile_definitions(snapshot-events-map-test PRIVATE NOMINMAX)
  jbwapi_msvc_warnings(snapshot-events-map-test)
  add_test(NAME snapshot-events-map COMMAND snapshot-events-map-test)

  # ABI sizeof/offsetof vs JBWAPI d6003b0 (MSVC Win32 is authoritative for inject).
  add_executable(jbwapi-layout-test tests/jbwapi_layout_test.cpp)
  target_include_directories(jbwapi-layout-test PRIVATE "${SRC}" "${BW}/include")
  target_compile_definitions(jbwapi-layout-test PRIVATE NOMINMAX)
  jbwapi_msvc_warnings(jbwapi-layout-test)
  add_test(NAME jbwapi-gamedata-layout COMMAND jbwapi-layout-test)

  # Session admission: One on One / Top vs Bottom / multiplayer / team flags.
  add_executable(session-admission-test tests/session_admission_test.cpp)
  target_include_directories(session-admission-test PRIVATE "${SRC}")
  jbwapi_msvc_warnings(session-admission-test)
  add_test(NAME session-admission COMMAND session-admission-test)

  if(JBWAPI_HOST_OK)
    # MOCK IPC (named pipes); Windows MSVC Win32 only.
    add_executable(jbwapi-server-mock-test tests/jbwapi_server_mock_test.cpp src/jbwapi_server.cpp)
    target_include_directories(jbwapi-server-mock-test PRIVATE "${SRC}")
    target_link_libraries(jbwapi-server-mock-test PRIVATE bwapi_client)
    target_compile_definitions(jbwapi-server-mock-test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    jbwapi_msvc_warnings(jbwapi-server-mock-test)
    add_test(NAME jbwapi-server-mock-ipc COMMAND jbwapi-server-mock-test)
  endif()

  # Standalone-include checks: each platform-independent header must compile
  # alone (no transitive includes from other TUs). Catches missing
  # <cstddef>/<cstdint>/… before MSVC. Skip Windows-only headers
  # (file_hash.h, jbwapi_server.h, scr_profile_13515_x86.h).
  set(JBWAPI_STANDALONE_HEADERS
    bullets_diag.h
    commands.h
    isattackframe_diag.h
    jbwapi_late_connect.h
    jbwapi_unit_commands.h
    native_fault.h
    native_fault_layout.h
    pluto_bindings.h
    scr_layout.h
    session.h
    snapshot_map.h
    team_view.h
    unit_commands_result_log.h
    worker_timing.h)
  set(JBWAPI_STANDALONE_BWAPI_HEADERS
    bullet_snapshot.h
    bullets_reader.h
    snapshot.h
    snapshot_convert.h
    snapshot_events.h)
  foreach(hdr IN LISTS JBWAPI_STANDALONE_HEADERS JBWAPI_STANDALONE_BWAPI_HEADERS)
    get_filename_component(stem "${hdr}" NAME_WE)
    set(tu "${CMAKE_CURRENT_SOURCE_DIR}/tests/standalone_include/${stem}.cpp")
    set(tgt "standalone-include-${stem}")
    add_executable(${tgt} "${tu}")
    target_include_directories(${tgt} PRIVATE "${SRC}")
    if(hdr IN_LIST JBWAPI_STANDALONE_BWAPI_HEADERS)
      target_include_directories(${tgt} PRIVATE "${BW}/include")
      target_compile_definitions(${tgt} PRIVATE NOMINMAX)
    endif()
    jbwapi_msvc_warnings(${tgt})
    add_test(NAME standalone-include-${stem} COMMAND ${tgt})
  endforeach()
endif()
