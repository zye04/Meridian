find_package(glfw3 REQUIRED)
find_package(Vulkan REQUIRED COMPONENTS glslc)

include(FetchContent)
FetchContent_Declare(vk-bootstrap
    GIT_REPOSITORY https://github.com/charles-lunarg/vk-bootstrap.git
    GIT_TAG v1.4.363)
FetchContent_Declare(VulkanMemoryAllocator
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG v3.5.0
    SYSTEM)
# Basis Universal: KTX2 textures. The engine only uses the transcoder; the
# encoder (in the same static library, linked only where used) is for tools.
set(BASISU_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(basis_universal
    URL https://github.com/BinomialLLC/basis_universal/archive/refs/tags/v2_50.tar.gz
    URL_HASH SHA256=216e49e1f4213d4bfa4afaa07527e16bac28533dddd444197d3aa19230ac130c
    EXCLUDE_FROM_ALL
    SYSTEM)
FetchContent_Declare(fastgltf
    GIT_REPOSITORY https://github.com/spnda/fastgltf.git
    GIT_TAG v1.0.1
    SYSTEM)
# MikkTSpace: the standard tangent basis that normal-map bakers use.
FetchContent_Declare(mikktspace
    GIT_REPOSITORY https://github.com/mmikk/MikkTSpace.git
    GIT_TAG 3e895b49d05ea07e4c2133156cfa94369e19e409)
# meshoptimizer: simplification and clustering; its demo/clusterlod.h (cluster
# LOD hierarchies, Nanite-style) is vendored in third_party/clusterlod.
FetchContent_Declare(meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG v1.3
    SYSTEM)
# Dear ImGui: the in-game overlay and the editor. It has no CMake; the
# library is built here. The docking branch: the editor docks its panels.
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.93.0-docking
    GIT_SHALLOW TRUE
    SYSTEM)
# glaze: JSON for the settings registry (presets, --list-settings --json).
# Header-only, C++23; included only by src/control/json_io.cpp,
# src/terrain/land_json.h and the settings test, so it never reaches a public header.
FetchContent_Declare(glaze
    GIT_REPOSITORY https://github.com/stephenberry/glaze.git
    GIT_TAG v9.1.0
    GIT_SHALLOW TRUE
    SYSTEM)
# Jolt: physics, the version that the trials of 2026-12-24 were run with (after 5.7.0). Known to
# src/physics/physics.cpp alone. In double precision: a world some kilometres wide loses
# falling trunks without it. It is built for processors with AVX2 (since 2013 and 2015).
set(DOUBLE_PRECISION ON CACHE BOOL "" FORCE)
foreach(off OVERRIDE_CXX_FLAGS GENERATE_DEBUG_SYMBOLS INTERPROCEDURAL_OPTIMIZATION ENABLE_ALL_WARNINGS ENABLE_INSTALL ENABLE_OBJECT_STREAM
        DEBUG_RENDERER_IN_DEBUG_AND_RELEASE PROFILER_IN_DEBUG_AND_RELEASE JPH_USE_DX12 JPH_USE_VK JPH_USE_MTL JPH_USE_WGPU JPH_USE_CPU_COMPUTE)
  set(${off} OFF CACHE BOOL "" FORCE)
endforeach()
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
FetchContent_Declare(jolt
    URL https://github.com/jrouwe/JoltPhysics/archive/f1b2b0a1291ab81529ebe2d1cb1e5783036a4475.tar.gz
    URL_HASH SHA256=32917618b3c78f5b09184c243c9dbdc8d7f86f9460ea245948a330137742b0ef
    SOURCE_SUBDIR Build
    EXCLUDE_FROM_ALL
    SYSTEM)
FetchContent_MakeAvailable(vk-bootstrap VulkanMemoryAllocator basis_universal
                           fastgltf mikktspace meshoptimizer imgui glaze jolt)
target_compile_options(Jolt PRIVATE -w -fno-sanitize=all)

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends)
target_link_libraries(imgui PUBLIC glfw Vulkan::Vulkan)
target_compile_options(imgui PRIVATE -w)

add_library(mikktspace STATIC ${mikktspace_SOURCE_DIR}/mikktspace.c)
target_include_directories(mikktspace SYSTEM PUBLIC ${mikktspace_SOURCE_DIR})
target_compile_options(mikktspace PRIVATE -w)
target_compile_options(fastgltf PRIVATE -w)
if(TARGET fastgltf_simdutf) # absent when fastgltf finds a system simdutf
  target_compile_options(fastgltf_simdutf PRIVATE -w)
endif()
# Third-party code: no warnings, and always optimized and unsanitized. The
# encoder is unusably slow in Debug, and its UB reports are upstream bugs we
# can't act on.
target_compile_options(basisu_encoder PRIVATE -w -O2 -fno-sanitize=all)
target_compile_options(meshoptimizer PRIVATE -w -O2 -fno-sanitize=all)
target_include_directories(basisu_encoder SYSTEM INTERFACE
    ${basis_universal_SOURCE_DIR}/transcoder
    ${basis_universal_SOURCE_DIR}/encoder)

set(SHADER_DIR ${CMAKE_BINARY_DIR}/shaders)
# Shaders live in one folder per topic (shaders/sky, shaders/terrain, ...).
# File names are unique across the folders, so a shader includes another by
# bare name and add_shader finds its source by name.
file(GLOB SHADER_TOPICS LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*)
set(SHADER_INCLUDE_FLAGS "")
foreach(topic ${SHADER_TOPICS})
  if(IS_DIRECTORY ${topic})
    list(APPEND SHADER_INCLUDE_FLAGS -I${topic})
  endif()
endforeach()

# Compiles shaders/<source> to <output>.spv; extra arguments become -D
# defines, so one source can produce several variants.
function(add_shader source output)
  set(defines "")
  foreach(define ${ARGN})
    list(APPEND defines -D${define})
  endforeach()
  set(spv ${SHADER_DIR}/${output}.spv)
  file(GLOB path ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*/${source})
  list(LENGTH path matches)
  if(NOT matches EQUAL 1)
    message(FATAL_ERROR "shader ${source}: expected one file in shaders/*/, found ${matches}")
  endif()
  add_custom_command(
    OUTPUT ${spv}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_DIR}
    # The .d file lists the includes, so an edit recompiles only what uses it.
    COMMAND Vulkan::glslc --target-env=vulkan1.3 -O ${defines} ${SHADER_INCLUDE_FLAGS}
            -MD -MF ${spv}.d -MT ${spv} ${path} -o ${spv}
    DEPENDS ${path}
    DEPFILE ${spv}.d
    VERBATIM)
  set_property(GLOBAL APPEND PROPERTY MERIDIAN_SHADERS ${spv})
endfunction()

# Swaps the terrain shadow march for a brute-force linear one, for A/B
# checks.
option(MERIDIAN_TERRAIN_MARCH_BRUTE_FORCE "Brute-force terrain shadow march" OFF)
set(MARCH_DEFINES "")
if(MERIDIAN_TERRAIN_MARCH_BRUTE_FORCE)
  set(MARCH_DEFINES TERRAIN_MARCH_BRUTE_FORCE)
endif()

foreach(source
    mesh.vert fullscreen.vert tonemap.frag taa.comp histogram.comp
    exposure.comp local_light.comp sky.vert sky.frag transmittance_lut.comp
    multiscattering_lut.comp sky_view_lut.comp aerial_perspective_lut.comp
    sky_irradiance.comp dfg_lut.comp cull.comp depth_pyramid.comp
    cluster_traverse.comp mesh.mesh terrain_select.comp
    terrain.mesh terrain_normals.comp scan.comp cell_cull.comp tlas_fill.comp
    grade_lut.comp sharpen.comp contact_shadows.comp gi_screen.comp gi_screen_filter.comp
    cloud_noise.comp weather_map.comp cloud_light.comp cloud_light_filter.comp
    cloud_light_air.comp cloud_room.comp cloud_shade.comp
    clouds_plan.comp clouds_march.comp clouds_resolve.comp clouds_composite.comp stars.comp cloud_rays.comp cloud_shadow.comp
    cloud_shadow_blur.comp sky_capture.comp voxel.mesh voxel_instance.mesh reference.comp
    path_trace.vert path_trace.frag path_depth.frag
    radiance_cache_resolve.comp land_tile.comp land_stands.comp land_gusts.comp land_press.comp micromap.comp
    debug_view.frag grass_patches.comp grass.mesh)
  add_shader(${source} ${source})
endforeach()
add_shader(local_light.comp local_light_blur.comp LOCAL_LIGHT_BLUR)
add_shader(land_tile.comp land_corners.comp CORNERS)
add_shader(land_tile.comp land_texels.comp FINISH)
add_shader(land_tile.comp land_growth.comp STANDS)
add_shader(moving_pose.comp moving_select.comp SELECT)
add_shader(clouds_march.comp clouds_march_grown.comp CLOUDS_GROWN)
add_shader(sky_capture.comp sky_capture_grown.comp CLOUDS_GROWN)
# Light is remembered with grown clouds only (Renderer::Impl::radianceCacheNow).
add_shader(path_trace.frag path_trace_first.frag PATH_FIRST CLOUDS_GROWN)
add_shader(path_trace.frag path_trace_many.frag MANY_SAMPLES)
add_shader(path_trace.frag path_trace_first_many.frag PATH_FIRST CLOUDS_GROWN MANY_SAMPLES)
add_shader(path_trace.rgen path_trace.rgen PATH_FIRST CLOUDS_GROWN)
add_shader(path_trace.rgen path_trace_sorted.rgen PATH_FIRST CLOUDS_GROWN SORTED)
add_shader(path_bounce.comp path_bounce.comp CLOUDS_GROWN)
add_shader(radiance_cache_update.comp radiance_cache_update.comp CLOUDS_GROWN)
# For GPUs with opacity micromaps (renderer_micromap.cpp), if the compiler knows them.
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/micromap_check.comp "#version 460
#extension GL_EXT_ray_query : require
#extension GL_EXT_opacity_micromap : require
#extension GL_EXT_opacity_micromap_ray_query_mode : require
layout(constant_id = 90) gl_EnableOpacityMicromapEXT;
void main() {}
")
get_target_property(GLSLC Vulkan::glslc IMPORTED_LOCATION)
execute_process(COMMAND ${GLSLC} --target-env=vulkan1.3 ${CMAKE_CURRENT_BINARY_DIR}/micromap_check.comp -o ${CMAKE_CURRENT_BINARY_DIR}/micromap_check.spv
  RESULT_VARIABLE MICROMAP_CHECK OUTPUT_QUIET ERROR_QUIET)
if(MICROMAP_CHECK EQUAL 0)
  add_shader(path_trace.frag path_trace_maps.frag MICROMAPS)
  add_shader(path_trace.frag path_trace_first_maps.frag PATH_FIRST CLOUDS_GROWN MICROMAPS)
  add_shader(path_trace.frag path_trace_many_maps.frag MICROMAPS MANY_SAMPLES)
  add_shader(path_trace.frag path_trace_first_many_maps.frag PATH_FIRST CLOUDS_GROWN MICROMAPS MANY_SAMPLES)
  add_shader(path_trace.rgen path_trace_maps.rgen PATH_FIRST CLOUDS_GROWN MICROMAPS)
  add_shader(path_trace.rgen path_trace_sorted_maps.rgen PATH_FIRST CLOUDS_GROWN MICROMAPS SORTED)
  add_shader(path_bounce.comp path_bounce_maps.comp CLOUDS_GROWN MICROMAPS)
  add_shader(radiance_cache_update.comp radiance_cache_update_maps.comp CLOUDS_GROWN MICROMAPS)
else()
  message(STATUS "glslc knows no opacity micromaps: every leaf is tested")
endif()
add_shader(moving_pose.comp moving_pose.comp)
add_shader(wind_cover.comp wind_cover.comp)
add_shader(mesh.frag mesh.frag ${MARCH_DEFINES})
add_shader(mesh.frag mesh_masked.frag ALPHA_MASK ${MARCH_DEFINES})
add_shader(mesh.frag mesh_masked_depth.frag ALPHA_MASK DEPTH_ONLY)
add_shader(mesh.frag mesh_blended.frag ALPHA_BLEND ${MARCH_DEFINES})
add_shader(mesh.frag terrain.frag TERRAIN ${MARCH_DEFINES})
# The ground-cover generator's blades (grass.mesh), shaded on the terrain's
# path; the _vt variant writes id 0 under the visibility buffer.
add_shader(mesh.frag grass.frag TERRAIN GRASS ${MARCH_DEFINES})
add_shader(mesh.frag grass_vt.frag TERRAIN GRASS VISIBILITY_TARGET ${MARCH_DEFINES})
add_shader(grass.mesh grass_debug.mesh DEBUG_ID)
add_shader(mesh.frag grass_debug.frag TERRAIN GRASS DEBUG_ID ${MARCH_DEFINES})
# The visibility buffer (--visibility on): id + depth for the cluster lists,
# id 0 from the forward passes that share the scene pass.
add_shader(mesh.mesh mesh_visibility.mesh VISIBILITY)
add_shader(voxel_instance.mesh voxel_instance_visibility.mesh VISIBILITY)
add_shader(visibility.frag visibility.frag)
add_shader(visibility.frag visibility_masked.frag VISIBILITY_MASKED)
add_shader(visibility_resolve.frag visibility_resolve.frag ${MARCH_DEFINES})
add_shader(mesh.frag terrain_vt.frag TERRAIN VISIBILITY_TARGET ${MARCH_DEFINES})
add_shader(voxel.frag voxel_vt.frag VISIBILITY_TARGET ${MARCH_DEFINES})
# Debug id variants (debug_id.glsl), for the scene pipelines made while a
# debug view or the report is on.
add_shader(mesh.mesh mesh_debug.mesh DEBUG_ID)
add_shader(terrain.mesh terrain_debug.mesh DEBUG_ID)
add_shader(voxel_instance.mesh voxel_instance_debug.mesh DEBUG_ID)
add_shader(mesh.frag mesh_debug.frag DEBUG_ID ${MARCH_DEFINES})
add_shader(mesh.frag mesh_masked_debug.frag ALPHA_MASK DEBUG_ID ${MARCH_DEFINES})
add_shader(mesh.frag terrain_debug.frag TERRAIN DEBUG_ID ${MARCH_DEFINES})
add_shader(voxel.frag voxel_debug.frag DEBUG_ID ${MARCH_DEFINES})
add_shader(voxel_instance.frag voxel_instance_debug.frag DEBUG_ID ${MARCH_DEFINES})
add_shader(sky.frag sky_debug.frag DEBUG_ID)
add_shader(shadow.mesh shadow.mesh)
add_shader(shadow_masked.frag shadow_masked.frag)
add_shader(voxel.frag voxel.frag ${MARCH_DEFINES})
add_shader(voxel.frag voxel_shadow.frag SHADOW ${MARCH_DEFINES})
add_shader(gi_probes.comp gi_probes.comp ${MARCH_DEFINES})
add_shader(gi_probes.comp gi_probes_half.comp GI_HALF_RAYS ${MARCH_DEFINES})
add_shader(gi_ground.comp gi_ground.comp ${MARCH_DEFINES})
add_shader(gi_albedo.comp gi_albedo_scatter.comp SCATTER ${MARCH_DEFINES})
add_shader(gi_albedo.comp gi_albedo_resolve.comp ${MARCH_DEFINES})
add_shader(cluster_cull.comp cluster_cull.comp ${MARCH_DEFINES})
add_shader(voxel_instance.frag voxel_instance.frag ${MARCH_DEFINES})
add_shader(voxel_bricks.comp voxel_bricks.comp ${MARCH_DEFINES})
add_shader(placement.comp placement_count.comp PLACEMENT_COUNT)
add_shader(placement.comp placement_write.comp PLACEMENT_WRITE)
add_shader(placement.comp placement_stream.comp PLACEMENT_STREAM)
add_shader(placement.comp placement_forest.comp PLACEMENT_FOREST)
add_shader(placement.comp placement_density8.comp PLACEMENT_FOREST PLACEMENT_BYTES)
add_shader(bloom.comp bloom_down.comp)
add_shader(bloom.comp bloom_up.comp BLOOM_UPSAMPLE)
add_shader(bloom.comp bloom_composite.comp BLOOM_COMPOSITE)
add_shader(farfield_splat.comp farfield_occupancy.comp FARFIELD_OCCUPANCY)
add_shader(farfield_splat.comp farfield_accumulate.comp FARFIELD_ACCUMULATE)
add_shader(farfield_splat.comp farfield_mask.comp FARFIELD_MASK)
add_shader(farfield_splat.comp farfield_pack.comp FARFIELD_PACK)
add_shader(farfield_check.comp farfield_check.comp)
add_shader(farfield_shadow.comp farfield_shadow.comp)
add_shader(terrain_shadow.comp terrain_shadow.comp)

get_property(SHADER_OUTPUTS GLOBAL PROPERTY MERIDIAN_SHADERS)
add_custom_target(shaders DEPENDS ${SHADER_OUTPUTS})

# What everything else may use and that uses nothing of the engine's itself, Vulkan least of all.
add_library(meridian_core STATIC src/core/cook_store.cpp src/core/files.cpp src/core/log.cpp)
target_include_directories(meridian_core PUBLIC include)
target_compile_features(meridian_core PUBLIC cxx_std_23)
target_compile_definitions(meridian_core PRIVATE MERIDIAN_SHADER_DIR="${SHADER_DIR}")

# The land: what it is, for all who ask. It doesn't link Vulkan or the renderer, and never may.
add_library(meridian_land STATIC
    src/terrain/ground_cover.cpp
    src/terrain/land.cpp
    src/terrain/land_tiles.cpp
    src/terrain/place.cpp
    src/terrain/rock.cpp
    src/terrain/solid_ground.cpp
    src/terrain/stands.cpp
    src/terrain/stone.cpp
    src/terrain/surface_scan.cpp
    src/terrain/terrain.cpp
    src/terrain/terrain_channels.cpp)
target_link_libraries(meridian_land PUBLIC meridian_core PRIVATE glaze::glaze)

# What is solid and what moves by its weight. No renderer here either.
add_library(meridian_physics STATIC
    src/physics/physics.cpp
    src/physics/walk.cpp)
target_link_libraries(meridian_physics PUBLIC meridian_land PRIVATE Jolt meshoptimizer)

# What moves in a place, or has been moved: things and their components. No renderer here either.
add_library(meridian_world STATIC src/world/world.cpp)
target_link_libraries(meridian_world PUBLIC meridian_physics)

add_library(meridian STATIC
    src/cluster_lod/cluster.cpp
    src/cluster_lod/visibility_buffer.cpp
    src/cluster_lod/clusterlod_impl.cpp
    src/core/frame_stats.cpp
    src/far_forest/far_forest.cpp
    src/voxels/voxelize.cpp
    src/far_forest/forest_patch.cpp
    src/post/grade.cpp
    src/geometry/model.cpp src/geometry/moving_parts.cpp src/geometry/stray.cpp src/geometry/far_shape.cpp src/geometry/kind_shape.cpp src/geometry/leaf_width.cpp
    src/placement/placement.cpp
    src/lighting/shadow_cascades.cpp
    src/renderer/pipeline_registry.cpp
    src/renderer/renderer_clouds.cpp
    src/renderer/renderer_cloud_volume.cpp
    src/renderer/renderer_reference.cpp src/renderer/renderer_path_tracing.cpp
    src/renderer/renderer_micromap.cpp
    src/renderer/memory_book.cpp
    src/renderer/renderer_records.cpp
    src/renderer/renderer_loose.cpp
    src/renderer/renderer_stands.cpp
    src/renderer/renderer_debug.cpp src/renderer/renderer_film.cpp
    src/renderer/renderer_global_illumination.cpp
    src/renderer/renderer_visibility.cpp
    src/renderer/renderer_wind.cpp
    src/renderer/renderer_land.cpp
    src/renderer/renderer_shadows.cpp
    src/renderer/renderer_far_forest.cpp
    src/renderer/renderer_far_shadow.cpp
    src/renderer/renderer_frame.cpp
    src/renderer/renderer_placement.cpp
    src/renderer/renderer_resources.cpp
    src/renderer/renderer_setup.cpp
    src/renderer/renderer_terrain.cpp
    src/renderer/renderer_terrain_shadow.cpp
    src/renderer/taa_upscaler.cpp
    src/renderer/vulkan_util.cpp
    src/lighting/global_illumination.cpp
    src/geometry/texture.cpp
    src/sky/cloud_cover.cpp src/sky/cloud_families.cpp src/sky/cloud_volume.cpp src/sky/heavens.cpp src/sky/night.cpp src/sky/weather.cpp src/sky/wind_field.cpp
    src/core/vulkan_memory_allocator.cpp
    src/core/window.cpp
    src/control/settings.cpp
    src/control/renderer_settings.cpp
    src/control/json_io.cpp
    src/control/inspector.cpp
    src/control/commands.cpp
    src/app/app.cpp
    src/app/app_commands.cpp
    src/app/arguments.cpp
    src/app/nr_panel.cpp
    src/app/live_world.cpp
    src/app/perf_overlay.cpp
    src/app/report.cpp
    src/app/run_options.cpp
    src/app/shader_watcher.cpp)
add_dependencies(meridian shaders)

target_include_directories(meridian PUBLIC include)
target_compile_features(meridian PUBLIC cxx_std_23)
if(MICROMAP_CHECK EQUAL 0)
  target_compile_definitions(meridian PRIVATE MERIDIAN_MICROMAPS)
endif()
target_compile_definitions(meridian PRIVATE
    # For live shader reload (app/shader_watcher.cpp).
    MERIDIAN_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    MERIDIAN_BUILD_DIR="${CMAKE_BINARY_DIR}"
    MERIDIAN_CMAKE="${CMAKE_COMMAND}")
target_link_libraries(meridian PUBLIC meridian_core meridian_land meridian_physics meridian_world imgui)
target_link_libraries(meridian PRIVATE
    glfw
    Vulkan::Vulkan
    vk-bootstrap::vk-bootstrap
    GPUOpen::VulkanMemoryAllocator
    basisu_encoder
    fastgltf
    mikktspace
    meshoptimizer
    glaze::glaze)
target_include_directories(meridian SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/clusterlod)
set_source_files_properties(src/cluster_lod/clusterlod_impl.cpp PROPERTIES
    COMPILE_OPTIONS "-w;-O2;-fno-sanitize=all")

# The editor's interface, which only the editor program links.
add_library(meridian_editor STATIC
    src/editor/editor.cpp
    src/editor/editor_shell.cpp
    src/editor/panels.cpp)
target_link_libraries(meridian_editor PUBLIC meridian)
