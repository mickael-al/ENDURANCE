// Deferred gColor.a metadata, in the existing RGBA16F attachment:
// negative values encode foliage transmission; [0,1] remains legacy coverage.
// Exactly 2 marks an opaque camera-relative surface. No new target or pass.
#ifndef GE_RELATIVE_MATERIAL_GLSL
#define GE_RELATIVE_MATERIAL_GLSL
const float GE_CAMERA_RELATIVE_MATERIAL = 2.0;
bool geCameraRelativeMaterial(float materialAlpha)
{
    return materialAlpha == GE_CAMERA_RELATIVE_MATERIAL;
}
#endif
