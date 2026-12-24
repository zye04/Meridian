# The game itself: its world, look, weather and flags, as a library the game
# and the editor both run.
add_library(meridian_game STATIC src/config.cpp src/haze.cpp src/meridian_game.cpp src/options.cpp
    src/overlay.cpp src/world.cpp)
target_include_directories(meridian_game PUBLIC src)
target_link_libraries(meridian_game PUBLIC meridian)
# geo_channels.h: what the geo channels mean (header only, shared with the cook).
target_include_directories(meridian_game PRIVATE ${CMAKE_SOURCE_DIR}/tools/cook)
target_compile_definitions(meridian_game PRIVATE MERIDIAN_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets"
    MERIDIAN_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content")

# The game, without any editor code.
add_executable(game src/main.cpp)
target_link_libraries(game PRIVATE meridian_game)

# The editor around it, beside the game's binary: they share the runtime files.
add_executable(meridian-editor editor/main.cpp editor/game_panels.cpp)
target_link_libraries(meridian-editor PRIVATE meridian_game meridian_editor)

set(game_runtime_files ${CMAKE_CURRENT_SOURCE_DIR}/credits.txt)
if(MERIDIAN_DLSS)
  target_link_libraries(meridian_game PRIVATE meridian_dlss)
  target_compile_definitions(meridian_game PRIVATE MERIDIAN_HAS_DLSS)
  list(APPEND game_runtime_files ${MERIDIAN_DLSS_RUNTIME_FILES})
endif()
# NGX loads the DLSS snippets from the binary's directory. One target copies
# them, so the two programs' builds don't write the same files at once.
add_custom_target(game_runtime
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${game_runtime_files} ${CMAKE_CURRENT_BINARY_DIR})
add_dependencies(game game_runtime)
add_dependencies(meridian-editor game_runtime)
