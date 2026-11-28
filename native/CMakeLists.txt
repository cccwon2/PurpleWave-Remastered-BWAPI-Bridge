cmake_minimum_required(VERSION 3.20)
project(jbwapi_bridge LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Host inject DLL requires MSVC Win32 (SCR 1.23.10.13515 x86). Offline contract
# tests configure/build on any platform that can compile the BWAPI Client headers.
set(JBWAPI_HOST_OK FALSE)
if(WIN32 AND MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
  set(JBWAPI_HOST_OK TRUE)
endif()

set(BW "${CMAKE_CURRENT_SOURCE_DIR}/vendor/bwapi")
set(SRC "${CMAKE_CURRENT_SOURCE_DIR}/src")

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
  target_compile_options(bwapi_client PRIVATE /W0 /permissive-)

  add_library(minhook STATIC
    vendor/minhook/src/buffer.c
    vendor/minhook/src/hook.c
    vendor/minhook/src/trampoline.c
    vendor/minhook/src/hde/hde32.c)
  target_include_directories(minhook PUBLIC vendor/minhook/include)

  add_library(command_translation STATIC src/commands.cpp)
  target_include_directories(command_translation PUBLIC src)

  add_library(jbwapi-scr SHARED
    src/bridge.cpp
    src/snapshot.cpp
    src/jbwapi_server.cpp)
  target_link_libraries(jbwapi-scr PRIVATE bwapi_client minhook command_translation bcrypt user32 gdi32)
  target_compile_options(jbwapi-scr PRIVATE /W4 /permissive- /utf-8)
  set_target_properties(jbwapi-scr PROPERTIES OUTPUT_NAME "pluto-scr")

  add_executable(scr-loader src/loader.cpp)
  target_compile_definitions(scr-loader PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(scr-loader PRIVATE bcrypt)
  target_compile_options(scr-loader PRIVATE /W4 /permissive-)

  install(TARGETS jbwapi-scr scr-loader RUNTIME DESTINATION bin)
else()
  message(STATUS "Host DLL/loader skipped (need MSVC Win32). Offline contract tests only.")
endif()

# ---- Offline contract / related tests (no live SCR) ----
include(CTest)
if(BUILD_TESTING)
  # One-island region shim (hasPath / canBuildHere); header-only GameData.
  add_executable(region-shim-contract-test tests/region_shim_contract_test.cpp)
  target_include_directories(region-shim-contract-test PRIVATE "${BW}/include")
  target_compile_definitions(region-shim-contract-test PRIVATE NOMINMAX)
  if(MSVC)
    target_compile_options(region-shim-contract-test PRIVATE /W4 /permissive-)
  else()
    target_compile_options(region-shim-contract-test PRIVATE -Wall -Wextra)
  endif()
  add_test(NAME region-shim-contract COMMAND region-shim-contract-test)

  # Gameless UnitCommand → legacy packet encoder.
  add_executable(jbwapi-unit-commands-test tests/jbwapi_unit_commands_test.cpp)
  target_include_directories(jbwapi-unit-commands-test PRIVATE "${SRC}")
  if(MSVC)
    target_compile_options(jbwapi-unit-commands-test PRIVATE /W4 /permissive- /utf-8)
  else()
    target_compile_options(jbwapi-unit-commands-test PRIVATE -Wall -Wextra)
  endif()
  add_test(NAME jbwapi-unit-commands COMMAND jbwapi-unit-commands-test)

  # Snapshot default/external lifetime (heap GameData; no SCR).
  add_executable(snapshot-lifetime-test tests/snapshot_lifetime_test.cpp)
  target_include_directories(snapshot-lifetime-test PRIVATE "${SRC}" "${BW}/include")
  target_compile_definitions(snapshot-lifetime-test PRIVATE NOMINMAX)
  if(MSVC)
    target_compile_options(snapshot-lifetime-test PRIVATE /W4 /permissive-)
  else()
    target_compile_options(snapshot-lifetime-test PRIVATE -Wall -Wextra)
  endif()
  add_test(NAME snapshot-lifetime COMMAND snapshot-lifetime-test)

  # ABI sizeof/offsetof vs JBWAPI d6003b0 (layout is stable on g++/MSVC here).
  add_executable(jbwapi-layout-test tests/jbwapi_layout_test.cpp)
  target_include_directories(jbwapi-layout-test PRIVATE "${SRC}" "${BW}/include")
  target_compile_definitions(jbwapi-layout-test PRIVATE NOMINMAX)
  if(MSVC)
    target_compile_options(jbwapi-layout-test PRIVATE /W4 /permissive-)
  else()
    target_compile_options(jbwapi-layout-test PRIVATE -Wall -Wextra)
  endif()
  add_test(NAME jbwapi-gamedata-layout COMMAND jbwapi-layout-test)

  if(JBWAPI_HOST_OK)
    # MOCK IPC (named pipes); Windows-only.
    add_executable(jbwapi-server-mock-test tests/jbwapi_server_mock_test.cpp src/jbwapi_server.cpp)
    target_include_directories(jbwapi-server-mock-test PRIVATE "${SRC}")
    target_link_libraries(jbwapi-server-mock-test PRIVATE bwapi_client)
    target_compile_definitions(jbwapi-server-mock-test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(jbwapi-server-mock-test PRIVATE /W4 /permissive- /utf-8)
    add_test(NAME jbwapi-server-mock-ipc COMMAND jbwapi-server-mock-test)
  endif()
endif()
