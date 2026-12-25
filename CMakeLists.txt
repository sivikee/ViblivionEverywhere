# ViblivionEverywhere: the launcher for viblivion on Windows, Linux and macOS.
#   python3 -I tools/get_deps.py && cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release && ninja -C build
# Release builds put SDL2 inside the binary: tools/get_deps.py --sdl, tools/build_sdl.py, then -DVE_STATIC_SDL=ON.
cmake_minimum_required(VERSION 3.20)
project(ViblivionEverywhere C CXX)

option(VE_STATIC_SDL "link the static SDL2 from tools/build_sdl.py (build/sdl2)" OFF)
if(MSVC AND VE_STATIC_SDL)   # the C runtime inside the exe too: no Visual C++ redistributable needed
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(DEPS ${CMAKE_CURRENT_SOURCE_DIR}/deps)
set(FONT ${DEPS}/uncialantiqua/UncialAntiqua-Regular.ttf)
if(NOT EXISTS ${DEPS}/stb/stb_truetype.h OR NOT EXISTS ${FONT})
    message(FATAL_ERROR "Run tools/get_deps.py first (stb_truetype and the Uncial Antiqua font)")
endif()

# The font as a C array, so the binary is one file.
set(FONT_C ${CMAKE_CURRENT_BINARY_DIR}/LauncherFont.c)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${FONT})
if(NOT EXISTS ${FONT_C} OR ${FONT} IS_NEWER_THAN ${FONT_C})
    file(READ ${FONT} HEX HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," HEX "${HEX}")
    file(WRITE ${FONT_C} "/* Uncial Antiqua (SIL OFL 1.1), from tools/get_deps.py */\n"
         "const unsigned char kLauncherFont[] = {${HEX}};\n"
         "const unsigned int kLauncherFontSize = sizeof(kLauncherFont);\n")
endif()

# Install to iPhone's script (src/install-ios.sh) as a C array too.
set(IOS_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/src/install-ios.sh)
set(IOS_SCRIPT_C ${CMAKE_CURRENT_BINARY_DIR}/InstallIosScript.c)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${IOS_SCRIPT})
if(NOT EXISTS ${IOS_SCRIPT_C} OR ${IOS_SCRIPT} IS_NEWER_THAN ${IOS_SCRIPT_C})
    file(READ ${IOS_SCRIPT} HEX HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," HEX "${HEX}")
    file(WRITE ${IOS_SCRIPT_C} "/* src/install-ios.sh */\n"
         "const unsigned char kInstallIosScript[] = {${HEX}};\n"
         "const unsigned int kInstallIosScriptSize = sizeof(kInstallIosScript);\n")
endif()

# The icon as well, for the window and the Dock; Windows takes the exe's own from ViblivionEverywhere.rc.
set(ICON ${CMAKE_CURRENT_SOURCE_DIR}/src/ViblivionEverywhere.ico)
set(ICON_C ${CMAKE_CURRENT_BINARY_DIR}/LauncherIcon.c)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${ICON})
if(NOT EXISTS ${ICON_C} OR ${ICON} IS_NEWER_THAN ${ICON_C})
    file(READ ${ICON} HEX HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," HEX "${HEX}")
    file(WRITE ${ICON_C} "/* src/ViblivionEverywhere.ico */\n"
         "const unsigned char kLauncherIcon[] = {${HEX}};\n"
         "const unsigned int kLauncherIconSize = sizeof(kLauncherIcon);\n")
endif()

add_executable(ViblivionEverywhere src/Launcher.cpp src/GogInstall.cpp src/Net.cpp src/SaveServer.cpp
               src/Announce.cpp ${FONT_C} ${IOS_SCRIPT_C} ${ICON_C})
# The release tag this build is for (the release workflow passes it); a build of one's own is "dev" and never offers to
# update itself.
set(VE_VERSION "dev" CACHE STRING "The launcher's version: its release tag")
target_compile_definitions(ViblivionEverywhere PRIVATE VE_VERSION="${VE_VERSION}")
set_target_properties(ViblivionEverywhere PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
# build/ViblivionEverywhere(.exe) with every generator, Visual Studio's per-configuration folders included.
set_target_properties(ViblivionEverywhere PROPERTIES RUNTIME_OUTPUT_DIRECTORY $<1:${CMAKE_BINARY_DIR}>)
if(WIN32)
    target_sources(ViblivionEverywhere PRIVATE src/ViblivionEverywhere.manifest src/ViblivionEverywhere.rc)
    set_target_properties(ViblivionEverywhere PROPERTIES WIN32_EXECUTABLE ON)
    target_compile_definitions(ViblivionEverywhere PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(ViblivionEverywhere PRIVATE ole32 shell32 uuid ws2_32 iphlpapi)
    if(MSVC)
        target_compile_options(ViblivionEverywhere PRIVATE /utf-8)
    endif()
endif()
target_include_directories(ViblivionEverywhere PRIVATE ${DEPS}/stb)

if(VE_STATIC_SDL)
    find_package(SDL2 CONFIG REQUIRED PATHS ${CMAKE_CURRENT_SOURCE_DIR}/build/sdl2 NO_DEFAULT_PATH)
    if(WIN32)
        target_link_libraries(ViblivionEverywhere PRIVATE SDL2::SDL2main)
    endif()
    target_link_libraries(ViblivionEverywhere PRIVATE SDL2::SDL2-static)
    if(NOT APPLE AND NOT WIN32)   # nothing beyond glibc on players' PCs
        target_link_options(ViblivionEverywhere PRIVATE -static-libstdc++ -static-libgcc -Wl,-z,noexecstack)
    endif()
else()
    find_package(SDL2 REQUIRED)
    if(WIN32 AND TARGET SDL2::SDL2main)
        target_link_libraries(ViblivionEverywhere PRIVATE SDL2::SDL2main)
    endif()
    if(TARGET SDL2::SDL2)
        target_link_libraries(ViblivionEverywhere PRIVATE SDL2::SDL2)
    else()
        target_include_directories(ViblivionEverywhere SYSTEM PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(ViblivionEverywhere PRIVATE ${SDL2_LIBRARIES})
    endif()
endif()
if(APPLE)   # the Mac's name, for save sync
    target_link_libraries(ViblivionEverywhere PRIVATE "-framework SystemConfiguration" "-framework CoreFoundation")
endif()
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(ViblivionEverywhere PRIVATE Threads::Threads)
endif()
