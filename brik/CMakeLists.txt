# Brik: one engine library, two executables.
#   BrikPlayer  windowed: standalone, host-and-play (--server), or join (--connect)
#   BrikServer  headless dedicated server; no raylib, builds on Linux
#   BrikBot     headless test client for checking and load-testing servers
cmake_minimum_required(VERSION 3.20)
project(brik LANGUAGES C CXX)

option(BRIK_BUILD_PLAYER "Build BrikPlayer (needs raylib)" ON)
option(BRIK_BUILD_SERVER "Build BrikServer" ON)
# Gen8 ProLiants (Sandy/Ivy Bridge) and many weak client PCs have no AVX2.
# ON keeps the binaries to SSE4.2 so they run on anything from 2009 onwards.
option(BRIK_STATIC_SERVER "Link BrikServer statically on Linux" ON)
option(BRIK_PORTABLE_CPU "Target SSE4.2 instead of AVX2" ON)

if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
endif()
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(PROJ_ROOT "${CMAKE_SOURCE_DIR}")
set(VENDOR_DIR "${PROJ_ROOT}/third_party/vendor")
set(RAYLIB_INSTALL_DIR "${VENDOR_DIR}/raylib")

# ---------- Luau ----------
# Windows uses the prebuilt library from build_dependencies.bat; elsewhere
# Luau builds from the source in ./luau.
set(LUAU_INSTALL_DIR "${VENDOR_DIR}/luau")
find_library(LUAU_PREBUILT NAMES Luau PATHS "${LUAU_INSTALL_DIR}/lib" NO_DEFAULT_PATH)
add_library(luau_runtime INTERFACE)
if(WIN32 AND LUAU_PREBUILT)
  message(STATUS "Luau: prebuilt ${LUAU_PREBUILT}")
  target_link_libraries(luau_runtime INTERFACE ${LUAU_PREBUILT})
  target_include_directories(luau_runtime INTERFACE
    "${LUAU_INSTALL_DIR}/include/luau/Common/include"
    "${LUAU_INSTALL_DIR}/include/luau/Ast/include"
    "${LUAU_INSTALL_DIR}/include/luau/Compiler/include"
    "${LUAU_INSTALL_DIR}/include/luau/Config/include"
    "${LUAU_INSTALL_DIR}/include/luau/VM/include")
else()
  message(STATUS "Luau: building from ${PROJ_ROOT}/luau")
  # luau/CMakeLists.txt is Brik's own: one static "Luau" target.
  add_subdirectory("${PROJ_ROOT}/luau" luau_build EXCLUDE_FROM_ALL)
  target_link_libraries(luau_runtime INTERFACE Luau)
endif()

# ---------- ENet (UDP networking, vendored source) ----------
set(ENET_DIR "${PROJ_ROOT}/third_party/enet")
set(ENET_SOURCES
  "${ENET_DIR}/callbacks.c" "${ENET_DIR}/compress.c" "${ENET_DIR}/host.c"
  "${ENET_DIR}/list.c" "${ENET_DIR}/packet.c" "${ENET_DIR}/peer.c"
  "${ENET_DIR}/protocol.c")
if(WIN32)
  list(APPEND ENET_SOURCES "${ENET_DIR}/win32.c")
else()
  list(APPEND ENET_SOURCES "${ENET_DIR}/unix.c")
endif()
add_library(enet STATIC ${ENET_SOURCES})
target_include_directories(enet PUBLIC "${ENET_DIR}/include")
if(WIN32)
  target_link_libraries(enet PUBLIC ws2_32 winmm)
else()
  target_compile_definitions(enet PRIVATE HAS_SOCKLEN_T=1 HAS_POLL=1 HAS_FCNTL=1
    HAS_GETADDRINFO=1 HAS_GETNAMEINFO=1 HAS_INET_PTON=1 HAS_INET_NTOP=1 HAS_MSGHDR_FLAGS=1)
endif()

# ---------- Jolt Physics (vendored source, core library only) ----------
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(CPP_EXCEPTIONS_ENABLED ON CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
if(BRIK_PORTABLE_CPU)
  # SSE4.2 is the newest set every Sandy Bridge-era Xeon has; AVX is skipped
  # too because some low-end Pentium/Celeron chips lack it.
  foreach(feature AVX512 AVX2 AVX LZCNT TZCNT F16C FMADD)
    set(USE_${feature} OFF CACHE BOOL "" FORCE)
  endforeach()
  set(USE_SSE4_1 ON CACHE BOOL "" FORCE)
  set(USE_SSE4_2 ON CACHE BOOL "" FORCE)
endif()
add_subdirectory("${PROJ_ROOT}/third_party/jolt/Build" jolt_build EXCLUDE_FROM_ALL)

# ---------- Engine library (everything but the window and renderer) ----------
file(GLOB_RECURSE ENGINE_SOURCES
  "${PROJ_ROOT}/bootstrap/*.cpp"
  "${PROJ_ROOT}/core/*.cpp"
  "${PROJ_ROOT}/subsystems/*.cpp")
list(REMOVE_ITEM ENGINE_SOURCES
  "${PROJ_ROOT}/bootstrap/main.cpp"
  "${PROJ_ROOT}/bootstrap/server_main.cpp"
  "${PROJ_ROOT}/bootstrap/bot_main.cpp"
  "${PROJ_ROOT}/bootstrap/Renderer.cpp")

# OBJECT, not STATIC: instance classes register themselves from static
# initialisers that nothing references, which a static library would drop.
add_library(brik_engine OBJECT ${ENGINE_SOURCES})
target_compile_features(brik_engine PUBLIC cxx_std_20)
# raylib's headers are used for plain structs (Vector3, Color) and the inline
# raymath; the library itself is only linked into the player.
target_include_directories(brik_engine PUBLIC "${PROJ_ROOT}" "${RAYLIB_INSTALL_DIR}/include")
target_link_libraries(brik_engine PUBLIC luau_runtime enet Jolt)
if(MSVC)
  target_compile_options(brik_engine PUBLIC /EHsc /O2 /DNOMINMAX /Zi)
  target_compile_definitions(brik_engine PUBLIC _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(brik_engine PUBLIC dbghelp)
else()
  # -g keeps crash backtraces readable; stripped copies can be made for shipping.
  target_compile_options(brik_engine PUBLIC -O2 -g)
  if(BRIK_PORTABLE_CPU)
    target_compile_options(brik_engine PUBLIC -msse4.2 -mpopcnt)
  endif()
  find_package(Threads REQUIRED)
  # -rdynamic exports symbols so backtrace_symbols_fd can name functions.
  target_link_libraries(brik_engine PUBLIC Threads::Threads ${CMAKE_DL_LIBS} -rdynamic)
endif()

function(brik_executable target output_name)
  set_target_properties(${target} PROPERTIES OUTPUT_NAME "${output_name}")
  if(MSVC)
    # Keep symbols in Release so crash reports have readable stack traces
    target_link_options(${target} PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    install(FILES $<TARGET_PDB_FILE:${target}> DESTINATION . OPTIONAL)
  endif()
  install(TARGETS ${target} RUNTIME DESTINATION .)
endfunction()

# ---------- BrikServer ----------
if(BRIK_BUILD_SERVER)
  add_executable(brik_server "${PROJ_ROOT}/bootstrap/server_main.cpp")
  target_link_libraries(brik_server PRIVATE brik_engine)
  if(UNIX AND NOT APPLE AND BRIK_STATIC_SERVER)
    # One self-contained file that runs in any x86-64 container, whatever its
    # distro's glibc. The server never resolves host names, so static glibc's
    # NSS limitation doesn't apply.
    target_link_options(brik_server PRIVATE -static)
  endif()
  brik_executable(brik_server "BrikServer")
endif()

# ---------- BrikBot (headless test client) ----------
if(BRIK_BUILD_SERVER)
  add_executable(brik_bot "${PROJ_ROOT}/bootstrap/bot_main.cpp")
  target_link_libraries(brik_bot PRIVATE brik_engine)
  brik_executable(brik_bot "BrikBot")
endif()

# ---------- BrikPlayer ----------
if(BRIK_BUILD_PLAYER)
  find_library(RAYLIB_LIB NAMES raylib raylib_static PATHS "${RAYLIB_INSTALL_DIR}/lib" NO_DEFAULT_PATH)
  if(NOT RAYLIB_LIB)
    message(FATAL_ERROR "raylib not found in ${RAYLIB_INSTALL_DIR}/lib (run build_dependencies.bat, "
                        "or configure with -DBRIK_BUILD_PLAYER=OFF for a server-only build)")
  endif()
  add_executable(brik_player
    "${PROJ_ROOT}/bootstrap/main.cpp"
    "${PROJ_ROOT}/bootstrap/Renderer.cpp")
  target_link_libraries(brik_player PRIVATE brik_engine ${RAYLIB_LIB})
  if(WIN32)
    target_sources(brik_player PRIVATE "${PROJ_ROOT}/brik.rc")
    target_link_libraries(brik_player PRIVATE opengl32 gdi32 winmm user32 shell32)
  endif()
  brik_executable(brik_player "BrikPlayer")
endif()

# ---------- Content shipped next to the executables ----------
set(CONTENT_SRC "${PROJ_ROOT}/content/dist")
if(EXISTS "${CONTENT_SRC}")
  install(DIRECTORY "${CONTENT_SRC}/" DESTINATION .)
endif()
