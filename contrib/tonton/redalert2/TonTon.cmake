# Use -DCMAKE_PROJECT_ra2_INCLUDE=/absolute/path/to/TonTon.cmake in a clean host build.
if(NOT APPLE OR NOT PROJECT_NAME STREQUAL "ra2")
  return()
endif()

enable_language(OBJC)
function(tonton_ra2_input)
  # Keep generated code and toolkit sources in the private build. Only replace
  # the SDL translation unit in this target, never the toolkit on disk.
  set(source "${PCRECOMP}/runtime/win32hle/screen.c")
  file(SHA256 "${source}" digest)
  if(NOT digest STREQUAL "0f8b282323993d441bc00bca767ac35e92d182e28cc2534d42e4a9bca4818b62")
    message(FATAL_ERROR "Use the reviewed pcrecomp ef3f0da6 screen.c for TonTon direct touch")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
  file(READ "${source}" screen)
  string(REPLACE "    if (SDL_InitSubSystem(SDL_INIT_VIDEO)"
    "    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, \"0\");\n    if (SDL_InitSubSystem(SDL_INIT_VIDEO)"
    screen "${screen}")
  string(REPLACE "    SDL_ShowCursor(SDL_DISABLE);"
    "    extern int TTInstallDirect(SDL_Window *);\n    fprintf(stderr, \"[TonTon] native touchscreen: %s\\n\", TTInstallDirect(g_win) ? \"ready\" : \"unavailable\");\n    SDL_ShowCursor(SDL_DISABLE);"
    screen "${screen}")
  set(overlay "${CMAKE_CURRENT_BINARY_DIR}/tonton_screen.c")
  file(CONFIGURE OUTPUT "${overlay}" CONTENT "${screen}" @ONLY)
  get_target_property(sources ra2 SOURCES)
  if(NOT source IN_LIST sources)
    message(FATAL_ERROR "Could not locate the original SDL unit in the ra2 target")
  endif()
  list(REMOVE_ITEM sources "${source}")
  set_property(TARGET ra2 PROPERTY SOURCES "${sources}")
  set(bridge "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/TTDirect.m")
  set_source_files_properties("${bridge}" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_sources(ra2 PRIVATE "${overlay}" "${bridge}")
  target_link_libraries(ra2 PRIVATE "-framework Cocoa")
  if(TONTON_RA2_LAUNCHER)
    if(RA2_TARGET STREQUAL "game")
      set(edition redalert2)
    elseif(RA2_TARGET STREQUAL "gamemd")
      set(edition yurisrevenge)
    else()
      message(FATAL_ERROR "Unrecognized RA2_TARGET")
    endif()
    set(generator "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Covers.swift")
    set(output "${CMAKE_CURRENT_BINARY_DIR}/TonTonResources")
    add_custom_command(
      OUTPUT "${output}/TonTonBanner.jpg" "${output}/TonTonHero.jpg"
      COMMAND xcrun swift "${generator}" "${TONTON_RA2_LAUNCHER}" "${edition}" "${output}"
      DEPENDS "${generator}" "${TONTON_RA2_LAUNCHER}"
      VERBATIM)
    add_custom_target(tonton_covers DEPENDS "${output}/TonTonBanner.jpg" "${output}/TonTonHero.jpg")
    add_dependencies(ra2 tonton_covers)
  endif()
endfunction()
cmake_language(DEFER CALL tonton_ra2_input)
