cmake_minimum_required(VERSION 3.20)

project(Glyph LANGUAGES CXX)
if(APPLE)
  set_source_files_properties(src/platform/AppleExport.mm src/platform/IOSHaptics.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()

# Match the stock exporters for standalone single-configuration builds.
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR AND NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build configuration" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(GLYPH_TARGET_IOS ON)
else()
  set(GLYPH_TARGET_IOS OFF)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Android")
  set(GLYPH_TARGET_ANDROID ON)
else()
  set(GLYPH_TARGET_ANDROID OFF)
endif()

if(GLYPH_VC_SDK)
  if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Use the x64 MSVC toolchain for GLYPH_VC_SDK")
  endif()
  add_compile_definitions(SDL_MAIN_HANDLED)
  foreach(lib SDL2 SDL2_image SDL2_ttf SDL2_mixer)
    string(TOUPPER "${lib}" key)
    set(${key}_FOUND TRUE)
    set(${key}_INCLUDE_DIRS "${GLYPH_VC_SDK}/include")
    set(${key}_LIBRARIES "${GLYPH_VC_SDK}/lib/x64/${lib}.lib")
    list(APPEND glyph_dlls "${GLYPH_VC_SDK}/lib/x64/${lib}.dll")
  endforeach()
  if(GLYPH_WINDOWS_BUNDLE)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
  endif()
elseif(NOT EMSCRIPTEN)
  find_package(PkgConfig QUIET)
endif()
if(NOT EMSCRIPTEN AND PkgConfig_FOUND AND NOT GLYPH_VC_SDK)
  pkg_check_modules(SDL2 QUIET sdl2)
  pkg_check_modules(SDL2_IMAGE QUIET SDL2_image)
  pkg_check_modules(SDL2_TTF QUIET SDL2_ttf)
  pkg_check_modules(SDL2_MIXER QUIET SDL2_mixer)
endif()

option(GLYPH_REQUIRE_MEDIA "Fail configuration if a production media backend is missing" OFF)
if(NOT EMSCRIPTEN AND NOT GLYPH_TARGET_IOS AND NOT GLYPH_TARGET_ANDROID)
  # vcpkg and native Windows installations expose CMake targets, not pkg-config.
  if(NOT GLYPH_VC_SDK)
    foreach(component SDL2 SDL2_image SDL2_ttf SDL2_mixer)
      find_package(${component} CONFIG QUIET)
    endforeach()
  endif()
  if(NOT SDL2_FOUND AND TARGET SDL2::SDL2)
    set(SDL2_FOUND TRUE)
    set(SDL2_LIBRARIES SDL2::SDL2)
  endif()
  foreach(pair "IMAGE|image" "TTF|ttf" "MIXER|mixer")
    string(REPLACE "|" ";" parts "${pair}")
    list(GET parts 0 upper)
    list(GET parts 1 lower)
    if(NOT SDL2_${upper}_FOUND AND TARGET SDL2_${lower}::SDL2_${lower})
      set(SDL2_${upper}_FOUND TRUE)
      set(SDL2_${upper}_LIBRARIES SDL2_${lower}::SDL2_${lower})
    endif()
  endforeach()
  # SDL2's config sets SDL2_FOUND itself; ensure it also supplies the link target.
  if(SDL2_FOUND AND NOT SDL2_LIBRARIES AND TARGET SDL2::SDL2)
    set(SDL2_LIBRARIES SDL2::SDL2)
  endif()
  if(GLYPH_REQUIRE_MEDIA AND NOT (SDL2_FOUND AND SDL2_IMAGE_FOUND AND SDL2_TTF_FOUND AND SDL2_MIXER_FOUND))
    message(FATAL_ERROR "Production builds require SDL2, SDL2_image, SDL2_ttf and SDL2_mixer.")
  endif()
endif()

add_library(glyph_script
  src/runtime/Resources.cpp
  src/runtime/Diagnostics.cpp
  src/core/StringInterner.cpp
  src/script/Lexer.cpp
  src/script/Parser.cpp
  src/script/Value.cpp
  src/script/Env.cpp
  src/script/ClosureCycles.cpp
  src/script/Native.cpp
  src/script/VM.cpp
  src/assets/AssetSource.cpp
  src/assets/ColorMap.cpp
  src/assets/AssetManager.cpp
  src/audio/AudioSystem.cpp
  src/input/InputSystem.cpp
  src/profile/ProfileStore.cpp
  src/profile/ImageStore.cpp
  src/media/PngExport.cpp
  src/render/ColorFilter.cpp
  src/render/RenderCompiler.cpp
  src/render/Renderer.cpp
  src/game/GameHost.cpp
  src/runtime/RuntimeShell.cpp
)

target_include_directories(glyph_script PUBLIC src)
if(WIN32)
  target_link_libraries(glyph_script PRIVATE psapi)
endif()
target_include_directories(glyph_script SYSTEM PRIVATE src/third_party)

if(MSVC)
  target_compile_options(glyph_script PRIVATE /W4)
else()
  target_compile_options(glyph_script PRIVATE -Wall -Wextra -Wpedantic)
endif()

# The desktop CLI and linked browser player use the same release metadata.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/engine.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/engine.json" GLYPH_INFO)
string(JSON GLYPH_VERSION GET "${GLYPH_INFO}" version)
string(JSON GLYPH_API GET "${GLYPH_INFO}" api)
find_package(Git QUIET)
function(glyph_identity player kind)
  get_filename_component(compiler "${CMAKE_CXX_COMPILER}" NAME)
  set(GLYPH_PLAYER_COMPILER "${compiler} ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
      CACHE INTERNAL "Compiler identity for the linked player")
  configure_file(platform/web/capabilities.json.in configured-features.json @ONLY)
  set(outputs "${CMAKE_CURRENT_BINARY_DIR}/glyph-features.json")
  if(kind STREQUAL "desktop")
    list(APPEND outputs "${CMAKE_CURRENT_BINARY_DIR}/generated/BuildInfo.h")
  endif()
  add_custom_target(glyph_identity
    COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
      "-DBINARY=${CMAKE_CURRENT_BINARY_DIR}" "-DGIT=${GIT_EXECUTABLE}" "-DKIND=${kind}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/BuildIdentity.cmake"
    BYPRODUCTS ${outputs} VERBATIM)
  add_dependencies(${player} glyph_identity)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_custom_command(TARGET ${player} POST_BUILD
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/build_record.py"
        "${kind}" "${CMAKE_CURRENT_BINARY_DIR}" "$<CONFIG>" "$<TARGET_FILE:${player}>"
      VERBATIM)
  endif()
endfunction()

function(glyph_features target)
  set(info "{\"version\":\"${GLYPH_VERSION}\",\"api\":${GLYPH_API},\"target\":\"${target}\"}")
  foreach(group common ${target})
    string(JSON count LENGTH "${GLYPH_INFO}" ${group})
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
      string(JSON feature GET "${GLYPH_INFO}" ${group} ${index})
      string(JSON info SET "${info}" "${feature}" true)
    endforeach()
  endforeach()
  set(GLYPH_FEATURES "${info}" PARENT_SCOPE)
endfunction()

# Shared adapter sources use the consuming target's SDL feature flags.
# Keep platform entry points and native bridges on their individual targets.
set(GLYPH_SDL_SOURCES
  src/platform/SDLDesktopApp.cpp
  src/platform/SDLPresentation.cpp
  src/platform/SDLResources.cpp
  src/platform/SDLInventory.cpp
  src/platform/SDLInput.cpp
  src/platform/SDLCapture.cpp
  src/platform/SDLImages.cpp
  src/platform/SDLAudio.cpp
  src/platform/SDLFeedback.cpp
  src/platform/SDLLifecycle.cpp
)

if(EMSCRIPTEN)
  add_executable(glyph_web src/platform/WebApp.cpp ${GLYPH_SDL_SOURCES})
  target_link_libraries(glyph_web PRIVATE glyph_script)
  option(GLYPH_WEB_WASM_EXCEPTIONS "Use native WebAssembly exception handling" ON)
  if(GLYPH_WEB_WASM_EXCEPTIONS)
    set(glyph_eh -fwasm-exceptions)
  else()
    set(glyph_eh -fexceptions)
  endif()
  target_compile_options(glyph_script PUBLIC ${glyph_eh})
  set(glyph_ports -sUSE_SDL=2 -sUSE_SDL_IMAGE=2 -sUSE_SDL_TTF=2 -sUSE_SDL_MIXER=2
      -sSDL2_IMAGE_FORMATS=png,jpg -sSDL2_MIXER_FORMATS=ogg)
  target_compile_options(glyph_web PRIVATE ${glyph_ports})
  target_compile_definitions(glyph_web PRIVATE GLYPH_HAS_SDL_IMAGE=1 GLYPH_HAS_SDL_TTF=1 GLYPH_HAS_SDL_MIXER=1)
  target_link_options(glyph_web PRIVATE ${glyph_ports} ${glyph_eh} --no-entry -lidbfs.js
      --pre-js "${CMAKE_CURRENT_SOURCE_DIR}/platform/web/lifecycle.js"
      "SHELL:--pre-js '${CMAKE_CURRENT_SOURCE_DIR}/platform/web/haptics.js'"
      "SHELL:--pre-js '${CMAKE_CURRENT_SOURCE_DIR}/platform/web/png.js'"
      "SHELL:--pre-js '${CMAKE_CURRENT_SOURCE_DIR}/platform/web/profile.js'"
      "SHELL:--pre-js '${CMAKE_CURRENT_SOURCE_DIR}/platform/web/bundle.js'"
      -sEXPORTED_FUNCTIONS=_malloc,_free
      -sMODULARIZE -sEXPORT_NAME=createGlyph -sENVIRONMENT=web -sALLOW_MEMORY_GROWTH
      -sSTACK_SIZE=1048576 -sEXPORTED_RUNTIME_METHODS=FS,IDBFS,ccall)
  set_target_properties(glyph_web PROPERTIES OUTPUT_NAME glyph SUFFIX ".js"
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/player")
  configure_file(platform/web/index.html player/index.html COPYONLY)
  glyph_features(web)
  # Publish capabilities only after a successful player link.
  set_property(TARGET glyph_web APPEND PROPERTY LINK_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/platform/web/lifecycle.js"
      "${CMAKE_CURRENT_SOURCE_DIR}/platform/web/haptics.js"
      "${CMAKE_CURRENT_SOURCE_DIR}/platform/web/png.js"
      "${CMAKE_CURRENT_SOURCE_DIR}/platform/web/profile.js"
      "${CMAKE_CURRENT_SOURCE_DIR}/platform/web/bundle.js"
      "${CMAKE_CURRENT_BINARY_DIR}/glyph-features.json")
  add_custom_command(TARGET glyph_web POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_BINARY_DIR}/glyph-features.json"
        "$<TARGET_FILE_DIR:glyph_web>/capabilities.json")
  glyph_identity(glyph_web web)
endif()

if(NOT EMSCRIPTEN AND NOT GLYPH_TARGET_IOS AND NOT GLYPH_TARGET_ANDROID)
  target_compile_definitions(glyph_script PRIVATE GLYPH_DESKTOP_PROFILE_LOCK=1)
  find_package(Threads REQUIRED)
  add_executable(glyph src/app/AllocationProfile.cpp src/app/Main.cpp src/app/TestRunner.cpp src/app/Benchmark.cpp)
  target_compile_definitions(glyph PRIVATE GLYPH_CONFIG="$<CONFIG>" GLYPH_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
  set(glyph_linux_export OFF)
  if(SDL2_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PkgConfig_FOUND)
    pkg_check_modules(GIO IMPORTED_TARGET gio-unix-2.0>=2.52)
    if(GIO_FOUND)
      set(glyph_linux_export ON)
      pkg_check_modules(WAYLAND QUIET IMPORTED_TARGET wayland-client>=1.14)
      pkg_get_variable(protocols wayland-protocols pkgdatadir)
      find_program(scanner wayland-scanner)
      set(foreign_xml "${protocols}/unstable/xdg-foreign/xdg-foreign-unstable-v2.xml")
      if(WAYLAND_FOUND AND scanner AND EXISTS "${foreign_xml}")
        enable_language(C)
        add_custom_command(OUTPUT glyph-foreign.h glyph-foreign.c
          COMMAND "${scanner}" client-header "${foreign_xml}" glyph-foreign.h
          COMMAND "${scanner}" private-code "${foreign_xml}" glyph-foreign.c
          DEPENDS "${foreign_xml}" VERBATIM)
        add_library(glyph_foreign STATIC glyph-foreign.c glyph-foreign.h)
        target_include_directories(glyph_foreign PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
        target_compile_definitions(glyph_foreign PUBLIC GLYPH_FOREIGN)
        target_link_libraries(glyph_foreign PUBLIC PkgConfig::WAYLAND)
      endif()
    endif()
  endif()
  glyph_features(desktop)
  if(NOT SDL2_FOUND)
    string(JSON GLYPH_FEATURES REMOVE "${GLYPH_FEATURES}" windowFps)
    string(JSON GLYPH_FEATURES REMOVE "${GLYPH_FEATURES}" gridLines)
    string(JSON GLYPH_FEATURES REMOVE "${GLYPH_FEATURES}" liveResize)
    string(JSON GLYPH_FEATURES REMOVE "${GLYPH_FEATURES}" gameplayCapture)
    string(JSON GLYPH_FEATURES REMOVE "${GLYPH_FEATURES}" captureTag)
    string(JSON GLYPH_FEATURES REMOVE "${GLYPH_FEATURES}" imagePreviews)
    string(JSON GLYPH_FEATURES REMOVE "${GLYPH_FEATURES}" privateImages)
    string(JSON GLYPH_FEATURES REMOVE "${GLYPH_FEATURES}" privateImageTags)
  endif()
  if(NOT SDL2_FOUND OR NOT (APPLE OR WIN32 OR glyph_linux_export))
    string(JSON GLYPH_FEATURES REMOVE "${GLYPH_FEATURES}" pngExport)
  endif()
  if(GLYPH_VC_SDK)
    add_custom_command(TARGET glyph POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${glyph_dlls} "$<TARGET_FILE_DIR:glyph>" VERBATIM)
  endif()
  glyph_identity(glyph desktop)
  target_include_directories(glyph PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(glyph PRIVATE glyph_script Threads::Threads)

  if(SDL2_FOUND)
    target_sources(glyph PRIVATE ${GLYPH_SDL_SOURCES})
    if(APPLE)
      enable_language(OBJCXX)
      target_sources(glyph PRIVATE src/platform/MacBundle.mm src/platform/MacFocus.mm src/platform/AppleExport.mm)
      set_target_properties(glyph PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
      target_link_libraries(glyph PRIVATE "-framework Foundation" "-framework AppKit")
      find_package(Python3 QUIET COMPONENTS Interpreter)
      if(Python3_Interpreter_FOUND)
        add_test(NAME glyph_mac_bundle_tests COMMAND "${Python3_EXECUTABLE}"
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/mac_bundle.py" $<TARGET_FILE:glyph>)
      endif()
    endif()
    target_compile_definitions(glyph PRIVATE GLYPH_HAS_SDL=1)
    target_include_directories(glyph PRIVATE
      ${SDL2_INCLUDE_DIRS}
      ${SDL2_IMAGE_INCLUDE_DIRS}
      ${SDL2_TTF_INCLUDE_DIRS}
      ${SDL2_MIXER_INCLUDE_DIRS}
    )
    target_link_directories(glyph PRIVATE
      ${SDL2_LIBRARY_DIRS}
      ${SDL2_IMAGE_LIBRARY_DIRS}
      ${SDL2_TTF_LIBRARY_DIRS}
      ${SDL2_MIXER_LIBRARY_DIRS}
    )
    # Glyph has its own console main and calls SDL_SetMainReady at startup.
    set(glyph_sdl_libraries ${SDL2_LIBRARIES})
    if(WIN32 AND TARGET SDL2::SDL2)
      set(glyph_sdl_libraries SDL2::SDL2)
    endif()
    target_link_libraries(glyph PRIVATE
      ${glyph_sdl_libraries}
      ${SDL2_IMAGE_LIBRARIES}
      ${SDL2_TTF_LIBRARIES}
      ${SDL2_MIXER_LIBRARIES}
    )
    target_compile_options(glyph PRIVATE
      ${SDL2_CFLAGS_OTHER}
      ${SDL2_IMAGE_CFLAGS_OTHER}
      ${SDL2_TTF_CFLAGS_OTHER}
      ${SDL2_MIXER_CFLAGS_OTHER}
    )
    if(SDL2_IMAGE_FOUND)
      target_compile_definitions(glyph PRIVATE GLYPH_HAS_SDL_IMAGE=1)
    else()
      target_compile_definitions(glyph PRIVATE GLYPH_HAS_SDL_IMAGE=0)
    endif()
    if(SDL2_TTF_FOUND)
      target_compile_definitions(glyph PRIVATE GLYPH_HAS_SDL_TTF=1)
    else()
      target_compile_definitions(glyph PRIVATE GLYPH_HAS_SDL_TTF=0)
    endif()
    if(SDL2_MIXER_FOUND)
      target_compile_definitions(glyph PRIVATE GLYPH_HAS_SDL_MIXER=1)
    else()
      target_compile_definitions(glyph PRIVATE GLYPH_HAS_SDL_MIXER=0)
    endif()
  else()
    target_compile_definitions(glyph PRIVATE GLYPH_HAS_SDL=0)
  endif()

  add_executable(glyph_script_tests
    tests/script/ScriptCoreTests.cpp
  )
  target_link_libraries(glyph_script_tests PRIVATE glyph_script)

  add_executable(glyph_render_tests
    tests/render/RenderCompilerTests.cpp
  )
  target_link_libraries(glyph_render_tests PRIVATE glyph_script)

  add_executable(glyph_game_tests
    tests/game/GameHostTests.cpp
  )
  target_link_libraries(glyph_game_tests PRIVATE glyph_script)

  add_executable(glyph_visual_snapshot_tests
    tests/integration/PixelSnapshotTests.cpp
  )
  target_link_libraries(glyph_visual_snapshot_tests PRIVATE glyph_script)
  if(SDL2_FOUND AND SDL2_IMAGE_FOUND)
    target_compile_definitions(glyph_visual_snapshot_tests PRIVATE GLYPH_VISUAL_SNAPSHOT_HAS_SDL=1)
    target_include_directories(glyph_visual_snapshot_tests PRIVATE
      ${SDL2_INCLUDE_DIRS}
      ${SDL2_IMAGE_INCLUDE_DIRS}
      ${SDL2_TTF_INCLUDE_DIRS}
    )
    target_link_directories(glyph_visual_snapshot_tests PRIVATE
      ${SDL2_LIBRARY_DIRS}
      ${SDL2_IMAGE_LIBRARY_DIRS}
      ${SDL2_TTF_LIBRARY_DIRS}
    )
    target_link_libraries(glyph_visual_snapshot_tests PRIVATE
      ${SDL2_LIBRARIES}
      ${SDL2_IMAGE_LIBRARIES}
      ${SDL2_TTF_LIBRARIES}
    )
    target_compile_options(glyph_visual_snapshot_tests PRIVATE
      ${SDL2_CFLAGS_OTHER}
      ${SDL2_IMAGE_CFLAGS_OTHER}
      ${SDL2_TTF_CFLAGS_OTHER}
    )
    if(SDL2_TTF_FOUND)
      target_compile_definitions(glyph_visual_snapshot_tests PRIVATE GLYPH_VISUAL_SNAPSHOT_HAS_TTF=1)
    else()
      target_compile_definitions(glyph_visual_snapshot_tests PRIVATE GLYPH_VISUAL_SNAPSHOT_HAS_TTF=0)
    endif()
  else()
    target_compile_definitions(glyph_visual_snapshot_tests PRIVATE GLYPH_VISUAL_SNAPSHOT_HAS_SDL=0)
    target_compile_definitions(glyph_visual_snapshot_tests PRIVATE GLYPH_VISUAL_SNAPSHOT_HAS_TTF=0)
  endif()

  add_executable(glyph_export_tests tests/platform/DesktopExportTests.cpp)
  target_link_libraries(glyph_export_tests PRIVATE glyph_script)
  add_test(NAME glyph_export_tests COMMAND glyph_export_tests)

  add_executable(glyph_runtime_tests
    tests/runtime/RuntimeShellTests.cpp
  )
  target_link_libraries(glyph_runtime_tests PRIVATE glyph_script)

  add_executable(glyph_arcade_tests tests/game/ArcadePlayTests.cpp)
  target_link_libraries(glyph_arcade_tests PRIVATE glyph_script)
  target_compile_definitions(glyph_arcade_tests PRIVATE GLYPH_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  if(SDL2_FOUND)
    add_executable(glyph_platform_tests tests/platform/SDLInputTests.cpp ${GLYPH_SDL_SOURCES})
    if(APPLE)
      target_sources(glyph_platform_tests PRIVATE src/platform/MacFocus.mm src/platform/AppleExport.mm)
      target_link_libraries(glyph_platform_tests PRIVATE "-framework AppKit")
      set_target_properties(glyph_platform_tests PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
    endif()
    target_link_libraries(glyph_platform_tests PRIVATE glyph_script ${SDL2_LIBRARIES} ${SDL2_IMAGE_LIBRARIES} ${SDL2_TTF_LIBRARIES} ${SDL2_MIXER_LIBRARIES})
    target_include_directories(glyph_platform_tests PRIVATE $<TARGET_PROPERTY:glyph,INCLUDE_DIRECTORIES>)
    target_link_directories(glyph_platform_tests PRIVATE $<TARGET_PROPERTY:glyph,LINK_DIRECTORIES>)
    target_compile_definitions(glyph_platform_tests PRIVATE $<TARGET_PROPERTY:glyph,COMPILE_DEFINITIONS> GLYPH_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(WIN32)
      add_executable(glyph_windows_export_tests tests/platform/WindowsExportTests.cpp)
      target_include_directories(glyph_windows_export_tests PRIVATE ${SDL2_INCLUDE_DIRS})
      target_link_directories(glyph_windows_export_tests PRIVATE ${SDL2_LIBRARY_DIRS})
      target_link_libraries(glyph_windows_export_tests PRIVATE glyph_script ${glyph_sdl_libraries})
      foreach(player glyph glyph_platform_tests glyph_windows_export_tests)
        target_compile_definitions(${player} PRIVATE GLYPH_DESKTOP_EXPORT)
        target_sources(${player} PRIVATE src/platform/WindowsExport.cpp)
        target_link_libraries(${player} PRIVATE ole32 uuid)
        if(MSVC)
          target_compile_definitions(${player} PRIVATE GLYPH_WINRT_SHARE)
          target_link_libraries(${player} PRIVATE windowsapp)
        endif()
      endforeach()
    endif()
    if(glyph_linux_export)
      foreach(player glyph glyph_platform_tests)
        target_compile_definitions(${player} PRIVATE GLYPH_DESKTOP_EXPORT)
        target_sources(${player} PRIVATE src/platform/LinuxExport.cpp)
        target_link_libraries(${player} PRIVATE PkgConfig::GIO)
        if(TARGET glyph_foreign)
          target_link_libraries(${player} PRIVATE glyph_foreign)
        endif()
      endforeach()
    endif()
    if(GLYPH_DRIVER_SOURCE OR GLYPH_WINDOWS_BUNDLE)
      if(GLYPH_WINDOWS_BUNDLE)
        enable_language(RC)
        add_executable(glyph_game WIN32 src/platform/WindowsBundle.cpp "${GLYPH_WINDOWS_BUNDLE}/Game.rc")
        target_include_directories(glyph_game PRIVATE "${GLYPH_WINDOWS_BUNDLE}")
        target_compile_options(glyph_game PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
        set(consumer glyph_game)
      else()
        add_executable(glyph_driver "${GLYPH_DRIVER_SOURCE}")
        target_compile_definitions(glyph_driver PRIVATE ${GLYPH_DRIVER_DEFINITIONS})
        set(consumer glyph_driver)
      endif()
      # Share platform bridges and media settings. A driver includes the session unit itself.
      get_target_property(player_sources glyph SOURCES)
      list(FILTER player_sources INCLUDE REGEX "^src/platform/")
      list(REMOVE_ITEM player_sources src/platform/MacBundle.mm)
      if(GLYPH_DRIVER_SOURCE)
        list(REMOVE_ITEM player_sources src/platform/SDLDesktopApp.cpp)
      endif()
      target_sources(${consumer} PRIVATE ${player_sources})
      target_link_libraries(${consumer} PRIVATE $<TARGET_PROPERTY:glyph,LINK_LIBRARIES>)
      target_include_directories(${consumer} PRIVATE $<TARGET_PROPERTY:glyph,INCLUDE_DIRECTORIES>)
      target_link_directories(${consumer} PRIVATE $<TARGET_PROPERTY:glyph,LINK_DIRECTORIES>)
      target_compile_definitions(${consumer} PRIVATE $<TARGET_PROPERTY:glyph,COMPILE_DEFINITIONS>)
      target_compile_options(${consumer} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:$<TARGET_PROPERTY:glyph,COMPILE_OPTIONS>>")
      set_target_properties(${consumer} PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
      add_dependencies(${consumer} glyph)
    endif()
    add_test(NAME glyph_software_frame_tests COMMAND glyph_platform_tests --frames software)
    add_test(NAME glyph_pixel_lighting_tests COMMAND glyph_platform_tests --lighting software)
    add_test(NAME glyph_cadence COMMAND glyph_platform_tests --cadence)
    add_test(NAME glyph_residency COMMAND glyph_platform_tests --residency)
    add_test(NAME glyph_platform_tests COMMAND glyph_platform_tests)
    add_test(NAME glyph_simulation_parity COMMAND "${CMAKE_COMMAND}"
      "-DGLYPH=$<TARGET_FILE:glyph>" "-DADAPTER=$<TARGET_FILE:glyph_platform_tests>"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/parity/compare.cmake")
  endif()
  enable_testing()
  add_test(NAME glyph_test_runner COMMAND glyph test
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/runner")
  add_test(NAME glyph_test_example COMMAND glyph test)
  set_tests_properties(glyph_test_example PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/examples/moving-rect")
  add_test(NAME glyph_test_cli COMMAND "${CMAKE_COMMAND}"
    "-DGLYPH=$<TARGET_FILE:glyph>" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/cli.cmake")
  add_test(NAME glyph_arcade_tests COMMAND glyph_arcade_tests)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME glyph_benchmark COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/benchmark.py" "$<TARGET_FILE:glyph>")
    if(SDL2_FOUND)
      add_test(NAME glyph_grid_lines COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/grid_lines.py" "$<TARGET_FILE:glyph_platform_tests>" software)
      add_test(NAME glyph_benchmark_sdl COMMAND glyph benchmark
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/benchmarks/scenarios/idle.bench.glyph" --sdl)
      set_tests_properties(glyph_benchmark_sdl PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy"
        PASS_REGULAR_EXPRESSION "sdl/software")
    endif()
    add_test(NAME glyph_diagnostics COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/benchmarks/Diagnostics.py" "$<TARGET_FILE:glyph>"
      $<$<BOOL:${SDL2_FOUND}>:--sdl>)
    add_test(NAME glyph_headless_audio COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/headless_audio.py" "$<TARGET_FILE:glyph>")
  endif()
  set(dots_game "${CMAKE_CURRENT_SOURCE_DIR}/tests/benchmarks/dots/game.glyph")
  add_test(NAME glyph_profile_cli COMMAND glyph --profile "${dots_game}" --frames 2)
  set_tests_properties(glyph_profile_cli PROPERTIES PASS_REGULAR_EXPRESSION "2,[0-9.]+,[0-9.]+,[0-9.]+,1,[0-9]+,[0-9]+,121,1")
  add_test(NAME glyph_profile_invalid COMMAND glyph --profile "${dots_game}" --frames 0)
  set_tests_properties(glyph_profile_invalid PROPERTIES WILL_FAIL TRUE)
  if(NOT BUILD_SHARED_LIBS)
    add_executable(glyph_profiler_tests tests/benchmarks/Profiler.cpp src/app/AllocationProfile.cpp)
    target_link_libraries(glyph_profiler_tests PRIVATE glyph_script)
    add_test(NAME glyph_profiler_tests COMMAND glyph_profiler_tests "${dots_game}")
    add_executable(glyph_allocation_tests tests/benchmarks/Allocations.cpp)
    target_link_libraries(glyph_allocation_tests PRIVATE glyph_script)
    add_test(NAME glyph_allocation_tests COMMAND glyph_allocation_tests "${dots_game}")
  endif()
  add_test(NAME glyph_script_tests COMMAND glyph_script_tests)
  add_test(NAME glyph_render_tests COMMAND glyph_render_tests)
  add_test(NAME glyph_game_tests COMMAND glyph_game_tests)
  add_test(NAME glyph_visual_snapshot_tests COMMAND glyph_visual_snapshot_tests)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND GLYPH_LINUX_TEST_MEDIA)
    # Isolate reference libraries to these two tests. The player and the
    # remaining integration tests exercise the system media stack.
    set_tests_properties(glyph_platform_tests PROPERTIES
      ENVIRONMENT "LD_LIBRARY_PATH=${GLYPH_LINUX_TEST_MEDIA}/adapter")
    set_tests_properties(glyph_visual_snapshot_tests PROPERTIES
      ENVIRONMENT "LD_LIBRARY_PATH=${GLYPH_LINUX_TEST_MEDIA}/snapshots")
  endif()
  if(APPLE AND GLYPH_SNAPSHOT_SDL_DIR)
    if(NOT EXISTS "${GLYPH_SNAPSHOT_SDL_DIR}/libSDL2-2.0.0.dylib")
      message(FATAL_ERROR "Missing snapshot SDL. Run python3 tools/desktop.py test to build it.")
    endif()
    set_tests_properties(glyph_visual_snapshot_tests PROPERTIES
      ENVIRONMENT "DYLD_LIBRARY_PATH=${GLYPH_SNAPSHOT_SDL_DIR}")
  endif()
  add_test(NAME glyph_runtime_tests COMMAND glyph_runtime_tests)
endif()

if(GLYPH_TARGET_ANDROID)
  set(GLYPH_ANDROID_SDL2_ROOT "" CACHE PATH
      "SDL2 source checkout or Android distribution root used for the Android host.")
  set(GLYPH_ANDROID_SDL2_IMAGE_ROOT "" CACHE PATH
      "Optional SDL2_image source checkout or Android distribution root used for PNG/JPG assets.")

  if(NOT GLYPH_ANDROID_SDL2_ROOT AND DEFINED ENV{SDL2_ANDROID_ROOT})
    set(GLYPH_ANDROID_SDL2_ROOT "$ENV{SDL2_ANDROID_ROOT}")
  endif()
  if(NOT GLYPH_ANDROID_SDL2_ROOT AND DEFINED ENV{SDL2_ROOT})
    set(GLYPH_ANDROID_SDL2_ROOT "$ENV{SDL2_ROOT}")
  endif()
  if(NOT GLYPH_ANDROID_SDL2_IMAGE_ROOT AND DEFINED ENV{SDL2_IMAGE_ANDROID_ROOT})
    set(GLYPH_ANDROID_SDL2_IMAGE_ROOT "$ENV{SDL2_IMAGE_ANDROID_ROOT}")
  endif()
  if(NOT GLYPH_ANDROID_SDL2_IMAGE_ROOT AND DEFINED ENV{SDL2_IMAGE_ROOT})
    set(GLYPH_ANDROID_SDL2_IMAGE_ROOT "$ENV{SDL2_IMAGE_ROOT}")
  endif()

  function(glyph_import_android_sdl out_target root library_name)
    if(NOT root)
      set(${out_target} "" PARENT_SCOPE)
      return()
    endif()

    set(include_candidates
      "${root}/include"
      "${root}/include/SDL2"
      "${root}/android-project/app/jni/${library_name}/include"
      "${root}/android-project/app/jni/SDL/include"
    )
    set(include_dir "")
    foreach(candidate IN LISTS include_candidates)
      if(EXISTS "${candidate}/SDL.h" OR EXISTS "${candidate}/SDL_image.h" OR EXISTS "${candidate}/SDL_ttf.h" OR EXISTS "${candidate}/SDL_mixer.h")
        set(include_dir "${candidate}")
        break()
      endif()
    endforeach()

    set(library_candidates
      "${root}/lib/${ANDROID_ABI}/lib${library_name}.so"
      "${root}/lib/android/${ANDROID_ABI}/lib${library_name}.so"
      "${root}/android-project/app/src/main/jniLibs/${ANDROID_ABI}/lib${library_name}.so"
    )
    set(library_path "")
    foreach(candidate IN LISTS library_candidates)
      if(EXISTS "${candidate}")
        set(library_path "${candidate}")
        break()
      endif()
    endforeach()

    if(include_dir AND library_path)
      set(imported_target "${library_name}_android_imported")
      add_library(${imported_target} SHARED IMPORTED)
      set_target_properties(${imported_target} PROPERTIES
        IMPORTED_LOCATION "${library_path}"
        INTERFACE_INCLUDE_DIRECTORIES "${include_dir}"
      )
      set(${out_target} "${imported_target}" PARENT_SCOPE)
    else()
      set(${out_target} "" PARENT_SCOPE)
    endif()
  endfunction()

  if(NOT GLYPH_ANDROID_SDL2_ROOT)
    message(FATAL_ERROR
      "SDL2 Android root not configured. Set glyph.sdl2Root in platform/android/local.properties, "
      "or pass -DGLYPH_ANDROID_SDL2_ROOT=/path/to/SDL2.")
  endif()

  if(EXISTS "${GLYPH_ANDROID_SDL2_ROOT}/CMakeLists.txt")
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    add_subdirectory("${GLYPH_ANDROID_SDL2_ROOT}" "${CMAKE_BINARY_DIR}/SDL2" EXCLUDE_FROM_ALL)
    if(TARGET SDL2::SDL2)
      set(GLYPH_ANDROID_SDL2_TARGET SDL2::SDL2)
    elseif(TARGET SDL2)
      set(GLYPH_ANDROID_SDL2_TARGET SDL2)
    endif()
  endif()
  if(NOT GLYPH_ANDROID_SDL2_TARGET)
    glyph_import_android_sdl(GLYPH_ANDROID_SDL2_TARGET "${GLYPH_ANDROID_SDL2_ROOT}" SDL2)
  endif()
  if(NOT GLYPH_ANDROID_SDL2_TARGET)
    message(FATAL_ERROR
      "Unable to find or build SDL2 for Android from ${GLYPH_ANDROID_SDL2_ROOT}. "
      "Use an SDL2 source checkout with CMake support or an Android distribution containing "
      "include/ and lib/<abi>/libSDL2.so.")
  endif()

  set(GLYPH_ANDROID_SDL2_IMAGE_OPTIONS
    SDL2IMAGE_INSTALL
    SDL2IMAGE_SAMPLES
    SDL2IMAGE_TESTS
    SDL2IMAGE_AVIF
    SDL2IMAGE_GIF
    SDL2IMAGE_JXL
    SDL2IMAGE_LBM
    SDL2IMAGE_PCX
    SDL2IMAGE_PNM
    SDL2IMAGE_QOI
    SDL2IMAGE_SVG
    SDL2IMAGE_TGA
    SDL2IMAGE_TIF
    SDL2IMAGE_WEBP
    SDL2IMAGE_XCF
    SDL2IMAGE_XPM
    SDL2IMAGE_XV
  )
  foreach(option IN LISTS GLYPH_ANDROID_SDL2_IMAGE_OPTIONS)
    set(${option} OFF CACHE BOOL "" FORCE)
  endforeach()
  set(SDL2IMAGE_BACKEND_STB ON CACHE BOOL "" FORCE)
  set(SDL2IMAGE_PNG ON CACHE BOOL "" FORCE)
  set(SDL2IMAGE_JPG ON CACHE BOOL "" FORCE)

  set(GLYPH_ANDROID_HAS_SDL_IMAGE OFF)
  if(GLYPH_ANDROID_SDL2_IMAGE_ROOT)
    if(EXISTS "${GLYPH_ANDROID_SDL2_IMAGE_ROOT}/CMakeLists.txt")
      add_subdirectory("${GLYPH_ANDROID_SDL2_IMAGE_ROOT}" "${CMAKE_BINARY_DIR}/SDL2_image" EXCLUDE_FROM_ALL)
      if(TARGET SDL2_image::SDL2_image)
        set(GLYPH_ANDROID_SDL2_IMAGE_TARGET SDL2_image::SDL2_image)
      elseif(TARGET SDL2_image)
        set(GLYPH_ANDROID_SDL2_IMAGE_TARGET SDL2_image)
      endif()
    endif()
    if(NOT GLYPH_ANDROID_SDL2_IMAGE_TARGET)
      glyph_import_android_sdl(GLYPH_ANDROID_SDL2_IMAGE_TARGET "${GLYPH_ANDROID_SDL2_IMAGE_ROOT}" SDL2_image)
    endif()
    if(GLYPH_ANDROID_SDL2_IMAGE_TARGET)
      set(GLYPH_ANDROID_HAS_SDL_IMAGE ON)
    else()
      message(WARNING
        "SDL2_image Android root was set but no usable SDL2_image target/library was found; "
        "PNG/JPG textures will use fallback sprites.")
    endif()
  endif()

  foreach(component TTF MIXER)
    string(TOLOWER "${component}" lower)
    set(GLYPH_ANDROID_SDL2_${component}_ROOT "" CACHE PATH "SDL2_${lower} Android source or prebuilt root")
    set(root "${GLYPH_ANDROID_SDL2_${component}_ROOT}")
    if(root AND EXISTS "${root}/CMakeLists.txt")
      add_subdirectory("${root}" "${CMAKE_BINARY_DIR}/SDL2_${lower}" EXCLUDE_FROM_ALL)
      if(TARGET SDL2_${lower}::SDL2_${lower})
        set(GLYPH_ANDROID_SDL2_${component}_TARGET SDL2_${lower}::SDL2_${lower})
      elseif(TARGET SDL2_${lower})
        set(GLYPH_ANDROID_SDL2_${component}_TARGET SDL2_${lower})
      endif()
    endif()
    if(NOT GLYPH_ANDROID_SDL2_${component}_TARGET)
      glyph_import_android_sdl(GLYPH_ANDROID_SDL2_${component}_TARGET "${root}" SDL2_${lower})
    endif()
    set(GLYPH_ANDROID_HAS_SDL_${component} OFF)
    if(GLYPH_ANDROID_SDL2_${component}_TARGET)
      set(GLYPH_ANDROID_HAS_SDL_${component} ON)
    endif()
  endforeach()
  if(GLYPH_REQUIRE_MEDIA AND NOT (GLYPH_ANDROID_HAS_SDL_IMAGE AND GLYPH_ANDROID_HAS_SDL_TTF AND GLYPH_ANDROID_HAS_SDL_MIXER))
    message(FATAL_ERROR "Android production builds require PNG, TTF and mixer targets; configure all three dependency roots.")
  endif()

  add_library(glyph SHARED
    src/platform/AndroidApp.cpp
    src/platform/AndroidExport.cpp
    src/platform/AndroidHaptics.cpp
    ${GLYPH_SDL_SOURCES}
  )
  target_link_libraries(glyph PRIVATE
    glyph_script
    ${GLYPH_ANDROID_SDL2_TARGET}
  )
  if(GLYPH_ANDROID_HAS_SDL_IMAGE)
    target_link_libraries(glyph PRIVATE ${GLYPH_ANDROID_SDL2_IMAGE_TARGET})
  endif()
  foreach(component TTF MIXER)
    if(GLYPH_ANDROID_SDL2_${component}_TARGET)
      target_link_libraries(glyph PRIVATE ${GLYPH_ANDROID_SDL2_${component}_TARGET})
    endif()
  endforeach()
  target_compile_definitions(glyph PRIVATE
    GLYPH_HAS_SDL=1
    GLYPH_HAS_SDL_IMAGE=$<BOOL:${GLYPH_ANDROID_HAS_SDL_IMAGE}>
    GLYPH_HAS_SDL_TTF=$<BOOL:${GLYPH_ANDROID_HAS_SDL_TTF}>
    GLYPH_HAS_SDL_MIXER=$<BOOL:${GLYPH_ANDROID_HAS_SDL_MIXER}>
  )
endif()

if(GLYPH_TARGET_IOS)
  enable_language(C OBJC)
  set(GLYPH_IOS_FRAMEWORK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/ios/Frameworks" CACHE PATH
      "Directory containing SDL2 iOS .framework or .xcframework bundles.")
  set(GLYPH_IOS_SDL2_ROOT "" CACHE PATH
      "Optional SDL2 iOS distribution root. Checked before common repository locations.")
  set(GLYPH_IOS_SDL2_IMAGE_ROOT "" CACHE PATH
      "Optional SDL2_image iOS distribution root. Checked before common repository locations.")

  if(GLYPH_IOS_SDL2_ROOT AND EXISTS "${GLYPH_IOS_SDL2_ROOT}/CMakeLists.txt")
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
    add_subdirectory("${GLYPH_IOS_SDL2_ROOT}" "${CMAKE_BINARY_DIR}/SDL2-ios" EXCLUDE_FROM_ALL)
    if(TARGET SDL2::SDL2)
      set(GLYPH_IOS_SDL2_TARGET SDL2::SDL2)
    elseif(TARGET SDL2-static)
      set(GLYPH_IOS_SDL2_TARGET SDL2-static)
    elseif(TARGET SDL2)
      set(GLYPH_IOS_SDL2_TARGET SDL2)
    endif()
  endif()

  if(GLYPH_IOS_SDL2_IMAGE_ROOT AND EXISTS "${GLYPH_IOS_SDL2_IMAGE_ROOT}/CMakeLists.txt")
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(SDL2IMAGE_INSTALL OFF CACHE BOOL "" FORCE)
    set(SDL2IMAGE_SAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL2IMAGE_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL2IMAGE_BACKEND_STB ON CACHE BOOL "" FORCE)
    set(SDL2IMAGE_BACKEND_IMAGEIO OFF CACHE BOOL "" FORCE)
    set(SDL2IMAGE_PNG ON CACHE BOOL "" FORCE)
    set(SDL2IMAGE_JPG ON CACHE BOOL "" FORCE)
    set(GLYPH_IOS_SDL2_IMAGE_OPTIONS
      SDL2IMAGE_AVIF
      SDL2IMAGE_GIF
      SDL2IMAGE_JXL
      SDL2IMAGE_LBM
      SDL2IMAGE_PCX
      SDL2IMAGE_PNM
      SDL2IMAGE_QOI
      SDL2IMAGE_SVG
      SDL2IMAGE_TGA
      SDL2IMAGE_TIF
      SDL2IMAGE_WEBP
      SDL2IMAGE_XCF
      SDL2IMAGE_XPM
      SDL2IMAGE_XV
    )
    foreach(option IN LISTS GLYPH_IOS_SDL2_IMAGE_OPTIONS)
      set(${option} OFF CACHE BOOL "" FORCE)
    endforeach()
    add_subdirectory("${GLYPH_IOS_SDL2_IMAGE_ROOT}" "${CMAKE_BINARY_DIR}/SDL2_image-ios" EXCLUDE_FROM_ALL)
    if(TARGET SDL2_image::SDL2_image)
      set(GLYPH_IOS_SDL2_IMAGE_TARGET SDL2_image::SDL2_image)
    elseif(TARGET SDL2_image)
      set(GLYPH_IOS_SDL2_IMAGE_TARGET SDL2_image)
    endif()
  endif()

  function(glyph_resolve_ios_framework out_var framework_name)
    set(search_roots)
    string(TOUPPER "${framework_name}" upper_name)
    if(GLYPH_IOS_${upper_name}_ROOT)
      list(APPEND search_roots "${GLYPH_IOS_${upper_name}_ROOT}")
    endif()
    if(framework_name STREQUAL "SDL2_image" AND GLYPH_IOS_SDL2_IMAGE_ROOT)
      list(APPEND search_roots
        "${GLYPH_IOS_SDL2_IMAGE_ROOT}"
        "${GLYPH_IOS_SDL2_IMAGE_ROOT}/lib"
        "${GLYPH_IOS_SDL2_IMAGE_ROOT}/Frameworks"
      )
    elseif(GLYPH_IOS_SDL2_ROOT)
      list(APPEND search_roots
        "${GLYPH_IOS_SDL2_ROOT}"
        "${GLYPH_IOS_SDL2_ROOT}/lib"
        "${GLYPH_IOS_SDL2_ROOT}/Frameworks"
      )
    endif()
    list(APPEND search_roots
      "${GLYPH_IOS_FRAMEWORK_DIR}"
      "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
      "${CMAKE_CURRENT_SOURCE_DIR}/vendor"
    )

    if(CMAKE_OSX_SYSROOT MATCHES "simulator")
      set(xc_slices ios-arm64_x86_64-simulator ios-arm64-simulator ios-x86_64-simulator)
    else()
      set(xc_slices ios-arm64)
    endif()

    foreach(root IN LISTS search_roots)
      if(EXISTS "${root}/${framework_name}.framework")
        set(${out_var} "${root}/${framework_name}.framework" PARENT_SCOPE)
        return()
      endif()

      foreach(xcframework
          "${root}/${framework_name}.xcframework"
          "${root}/${framework_name}/${framework_name}.xcframework")
        if(EXISTS "${xcframework}")
          foreach(slice IN LISTS xc_slices)
            if(EXISTS "${xcframework}/${slice}/${framework_name}.framework")
              set(${out_var} "${xcframework}/${slice}/${framework_name}.framework" PARENT_SCOPE)
              return()
            endif()
          endforeach()
        endif()
      endforeach()
    endforeach()

    set(${out_var} "" PARENT_SCOPE)
  endfunction()

  if(NOT GLYPH_IOS_SDL2_TARGET)
    glyph_resolve_ios_framework(GLYPH_IOS_SDL2_FRAMEWORK SDL2)
  endif()
  if(NOT GLYPH_IOS_SDL2_IMAGE_TARGET)
    glyph_resolve_ios_framework(GLYPH_IOS_SDL2_IMAGE_FRAMEWORK SDL2_image)
  endif()

  if(NOT GLYPH_IOS_SDL2_TARGET AND NOT GLYPH_IOS_SDL2_FRAMEWORK)
    message(FATAL_ERROR
      "SDL2 iOS framework not found. Put SDL2.framework or SDL2.xcframework under "
      "ios/Frameworks, or configure with -DGLYPH_IOS_SDL2_ROOT=/path/to/SDL2.")
  endif()
  if(NOT GLYPH_IOS_SDL2_IMAGE_TARGET AND NOT GLYPH_IOS_SDL2_IMAGE_FRAMEWORK)
    message(FATAL_ERROR
      "SDL2_image iOS framework not found. The bundled arcade sample uses PNG assets. Put "
      "SDL2_image.framework or SDL2_image.xcframework under ios/Frameworks, or configure "
      "with -DGLYPH_IOS_SDL2_IMAGE_ROOT=/path/to/SDL2_image.")
  endif()

  foreach(component TTF MIXER)
    string(TOLOWER "${component}" lower)
    set(GLYPH_IOS_SDL2_${component}_ROOT "" CACHE PATH "SDL2_${lower} iOS framework root")
    set(root "${GLYPH_IOS_SDL2_${component}_ROOT}")
    set(GLYPH_IOS_HAS_SDL_${component} OFF)
    if(EXISTS "${root}/CMakeLists.txt")
      set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
      if(component STREQUAL "TTF")
        set(SDL2TTF_VENDORED ON CACHE BOOL "" FORCE)
        set(SDL2TTF_HARFBUZZ OFF CACHE BOOL "" FORCE)
        set(SDL2TTF_SAMPLES OFF CACHE BOOL "" FORCE)
      else()
        foreach(feature CMD FLAC GME MOD MP3 MIDI OPUS WAVPACK SAMPLES)
          set(SDL2MIXER_${feature} OFF CACHE STRING "" FORCE)
        endforeach()
        set(SDL2MIXER_VORBIS STB CACHE STRING "" FORCE)
        set(SDL2MIXER_WAVE ON CACHE BOOL "" FORCE)
      endif()
      add_subdirectory("${root}" "${CMAKE_BINARY_DIR}/SDL2_${lower}-ios" EXCLUDE_FROM_ALL)
      set(GLYPH_IOS_SDL2_${component}_TARGET SDL2_${lower})
    else()
      glyph_resolve_ios_framework(GLYPH_IOS_SDL2_${component}_FRAMEWORK SDL2_${lower})
    endif()
    if(GLYPH_IOS_SDL2_${component}_FRAMEWORK OR GLYPH_IOS_SDL2_${component}_TARGET)
      set(GLYPH_IOS_HAS_SDL_${component} ON)
    endif()
  endforeach()
  if(GLYPH_REQUIRE_MEDIA AND NOT (GLYPH_IOS_HAS_SDL_TTF AND GLYPH_IOS_HAS_SDL_MIXER))
    message(FATAL_ERROR "iOS production builds require SDL2_ttf and SDL2_mixer source or framework roots.")
  endif()

  option(GLYPH_IOS_EXTERNAL_BUNDLE "Stage game resources with the simulator exporter" OFF)
  if(NOT GLYPH_IOS_EXTERNAL_BUNDLE)
    file(GLOB_RECURSE GLYPH_IOS_ARCADE_RESOURCE_CANDIDATES CONFIGURE_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/arcade/*"
    )
    set(GLYPH_IOS_ARCADE_RESOURCES)
    foreach(resource IN LISTS GLYPH_IOS_ARCADE_RESOURCE_CANDIDATES)
      if(IS_DIRECTORY "${resource}")
        continue()
      endif()
      get_filename_component(resource_name "${resource}" NAME)
      if(resource_name MATCHES "^\\.")
        continue()
      endif()

      file(RELATIVE_PATH resource_relative "${CMAKE_CURRENT_SOURCE_DIR}/examples/arcade" "${resource}")
      get_filename_component(resource_directory "${resource_relative}" DIRECTORY)
      if(resource_directory STREQUAL "")
        set(resource_location "Resources/examples/arcade")
      else()
        set(resource_location "Resources/examples/arcade/${resource_directory}")
      endif()
      set_source_files_properties("${resource}" PROPERTIES MACOSX_PACKAGE_LOCATION "${resource_location}")
      list(APPEND GLYPH_IOS_ARCADE_RESOURCES "${resource}")
    endforeach()

  endif()
  enable_language(OBJCXX)
  add_executable(glyph_ios MACOSX_BUNDLE
    src/platform/AppleExport.mm
    src/platform/IOSApp.cpp
    src/platform/IOSHaptics.mm
    ${GLYPH_SDL_SOURCES}
    ${GLYPH_IOS_ARCADE_RESOURCES}
  )
  set_target_properties(glyph_ios PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON)
  set(GLYPH_IOS_BUNDLE_DEVELOPMENT_LANGUAGE "en")
  set(GLYPH_IOS_BUNDLE_EXECUTABLE "glyph_ios")
  set(GLYPH_IOS_BUNDLE_IDENTIFIER "com.glyph.runtime")
  target_link_libraries(glyph_ios PRIVATE glyph_script)
  if(GLYPH_IOS_SDL2_TARGET)
    target_link_libraries(glyph_ios PRIVATE ${GLYPH_IOS_SDL2_TARGET})
  else()
    target_include_directories(glyph_ios PRIVATE "${GLYPH_IOS_SDL2_FRAMEWORK}/Headers")
    target_link_libraries(glyph_ios PRIVATE "${GLYPH_IOS_SDL2_FRAMEWORK}")
  endif()
  if(GLYPH_IOS_SDL2_IMAGE_TARGET)
    target_link_libraries(glyph_ios PRIVATE ${GLYPH_IOS_SDL2_IMAGE_TARGET})
  else()
    target_include_directories(glyph_ios PRIVATE "${GLYPH_IOS_SDL2_IMAGE_FRAMEWORK}/Headers")
    target_link_libraries(glyph_ios PRIVATE "${GLYPH_IOS_SDL2_IMAGE_FRAMEWORK}")
  endif()
  foreach(component TTF MIXER)
    if(GLYPH_IOS_SDL2_${component}_TARGET)
      target_link_libraries(glyph_ios PRIVATE ${GLYPH_IOS_SDL2_${component}_TARGET})
    elseif(GLYPH_IOS_SDL2_${component}_FRAMEWORK)
      target_include_directories(glyph_ios PRIVATE "${GLYPH_IOS_SDL2_${component}_FRAMEWORK}/Headers")
      target_link_libraries(glyph_ios PRIVATE "${GLYPH_IOS_SDL2_${component}_FRAMEWORK}")
    endif()
  endforeach()
  target_compile_definitions(glyph_ios PRIVATE
    GLYPH_IOS_EXTERNAL_BUNDLE=$<BOOL:${GLYPH_IOS_EXTERNAL_BUNDLE}>
    GLYPH_HAS_SDL=1
    GLYPH_HAS_SDL_IMAGE=1
    GLYPH_HAS_SDL_TTF=$<BOOL:${GLYPH_IOS_HAS_SDL_TTF}>
    GLYPH_HAS_SDL_MIXER=$<BOOL:${GLYPH_IOS_HAS_SDL_MIXER}>
  )
  target_link_libraries(glyph_ios PRIVATE
    "-framework AudioToolbox"
    "-framework AVFoundation"
    "-framework CoreAudio"
    "-framework CoreGraphics"
    "-framework CoreMotion"
    "-framework CoreHaptics"
    "-framework Foundation"
    "-framework GameController"
    "-framework ImageIO"
    "-framework Metal"
    "-framework OpenGLES"
    "-framework QuartzCore"
    "-framework UIKit"
  )
  set_target_properties(glyph_ios PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/ios/Info.plist.in"
    XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
    XCODE_ATTRIBUTE_ENABLE_BITCODE "NO"
    XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET "13.0"
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.glyph.runtime"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
    XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY TRUE
  )
  if(GLYPH_IOS_SDL2_FRAMEWORK OR GLYPH_IOS_SDL2_IMAGE_FRAMEWORK)
    set_target_properties(glyph_ios PROPERTIES
      XCODE_EMBED_FRAMEWORKS "${GLYPH_IOS_SDL2_FRAMEWORK};${GLYPH_IOS_SDL2_IMAGE_FRAMEWORK};${GLYPH_IOS_SDL2_TTF_FRAMEWORK};${GLYPH_IOS_SDL2_MIXER_FRAMEWORK}"
    )
  endif()
endif()

if(NOT EMSCRIPTEN AND NOT GLYPH_TARGET_IOS AND NOT GLYPH_TARGET_ANDROID AND SDL2_FOUND)
  install(TARGETS glyph RUNTIME DESTINATION .)
  install(FILES examples/arcade/demo.glyph DESTINATION arcade)
  install(DIRECTORY examples/arcade/assets/original examples/arcade/assets/fonts examples/arcade/assets/audio DESTINATION arcade/assets)
  install(DIRECTORY examples/arcade/comet-courier examples/arcade/ski-slalom DESTINATION arcade
    PATTERN "prototype*" EXCLUDE
    PATTERN ".DS_Store" EXCLUDE)
endif()
