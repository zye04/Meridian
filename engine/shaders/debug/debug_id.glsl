#ifndef DEBUG_ID_GLSL
#define DEBUG_ID_GLSL

// The debug id (R32G32B32A32_UINT): what each pixel shows, for the debug views and the report's pixel
// pick (Renderer::pick). It is made only while a debug view or the report is on.
// x: kind << 24 | instance id, z: distance from the camera (float bits), w: material index (~0 where
// none). Must match PickKind in debug_view.h.
const uint kDebugSky = 0u;
const uint kDebugTriangles = 1u;
const uint kDebugTerrain = 2u;

#endif
