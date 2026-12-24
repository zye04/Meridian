include(FetchContent)
FetchContent_Declare(doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG v2.5.3)
FetchContent_MakeAvailable(doctest)

add_executable(tests vec3_test.cpp mat4_test.cpp texture_test.cpp terrain_test.cpp land_test.cpp
    cluster_test.cpp model_test.cpp tree_cook_test.cpp placement_test.cpp
    grade_test.cpp upscaler_test.cpp frame_stats_test.cpp weather_test.cpp heavens_test.cpp night_test.cpp
    clouds_test.cpp
    cloud_cover_test.cpp cloud_volume_test.cpp farfield_test.cpp gi_test.cpp shadow_cascades_test.cpp
    voxel_shape_test.cpp voxelize_test.cpp camera_route_test.cpp leaf_trace_test.cpp geo_test.cpp geo_cook_test.cpp
    vertex_pack_test.cpp visibility_test.cpp forest_patch_test.cpp settings_test.cpp app_test.cpp moving_parts_test.cpp wind_field_test.cpp log_test.cpp cook_store_test.cpp place_test.cpp stands_test.cpp physics_test.cpp store_test.cpp world_test.cpp)
target_link_libraries(tests PRIVATE meridian meridian-cook-lib basisu_encoder fastgltf
    glaze::glaze doctest::doctest_with_main)
# Tests that check a shader's copy of a C++ constant read the sources.
target_compile_definitions(tests PRIVATE MERIDIAN_SHADER_DIR="${PROJECT_SOURCE_DIR}/engine/shaders"
    MERIDIAN_CONTENT_DIR="${PROJECT_SOURCE_DIR}/content")
target_include_directories(tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/src) # shader_watcher.h
add_test(NAME tests COMMAND tests)
