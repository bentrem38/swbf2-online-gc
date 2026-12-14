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
)
target_link_libraries(gct PRIVATE bcrypt)
