cmake_minimum_required(VERSION 3.21)
project(swbf2_online_gc LANGUAGES CXX)

# The game is a 32-bit program, so both DLLs must be 32-bit.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
   message(FATAL_ERROR "Configure a 32-bit build: cmake -S . -B build -A Win32")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Link the C++ runtime statically, so players need no Visual C++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

# Put every built DLL in build/<Config>/ next to each other.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)

# --- Microsoft Detours (MIT), git submodule in third_party/Detours ----------
# Same hooking library BF2GameExt uses, so hooks on the same function stack.
set(DETOURS_SRC ${CMAKE_SOURCE_DIR}/third_party/Detours/src)
if(NOT EXISTS ${DETOURS_SRC}/detours.cpp)
   message(FATAL_ERROR "Detours is missing. Run: git submodule update --init")
endif()
add_library(detours STATIC
   ${DETOURS_SRC}/detours.cpp
   ${DETOURS_SRC}/modules.cpp
   ${DETOURS_SRC}/disasm.cpp
   ${DETOURS_SRC}/image.cpp
   ${DETOURS_SRC}/creatwth.cpp
   ${DETOURS_SRC}/disolx86.cpp
)
target_include_directories(detours PUBLIC ${DETOURS_SRC})
# Detours predates C++20's stricter rules; build it the way its own makefile does.
set_target_properties(detours PROPERTIES CXX_STANDARD 14)

# --- dsound.dll: the small loader the game picks up automatically -----------
add_library(proxy_loader SHARED
   src/loader/dllmain.cpp
   src/loader/proxy.def
)
set_target_properties(proxy_loader PROPERTIES OUTPUT_NAME dsound)

# --- gct.dll: the mod -------------------------------------------------------
add_library(gct SHARED
   src/gct/gct_main.cpp
   src/gct/log.cpp
   src/gct/exe_check.cpp
   src/gct/hooks.cpp
   src/gct/lua_bridge.cpp
   src/gct/gc_sync.cpp
   src/gc/value.cpp
   src/net/wire.cpp
   src/net/local_transport.cpp
   src/net/steam_transport.cpp
   src/net/net.cpp
)
target_link_libraries(gct PRIVATE bcrypt detours ws2_32)

# --- gct_peer.exe: stand-in second player for the network tests ------------
add_executable(gct_peer
   tools/peer/gct_peer.cpp
   src/net/wire.cpp
   src/net/local_transport.cpp
)
target_link_libraries(gct_peer PRIVATE ws2_32)
