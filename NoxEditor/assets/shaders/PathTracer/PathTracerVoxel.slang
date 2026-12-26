#pragma once
// The path tracer's hit group for the voxel world's boxes (hit group 2: Renderer::rayTracingPassDesc, only while the scene has voxel boxes):
// the intersection shader walks the box's voxels (VoxelRays.slang), the closest hit shades the voxel as every other surface
// (PathTracerHit.slang). The compute path tracer and the ray queries do the same in their loops (NOX_RAY_BOX_CANDIDATE).

#ifndef NOX_VOXEL_RAYS
#define NOX_VOXEL_RAYS
#endif
#include "PathTracerHit.slang"

// Renderer::rayTracingPassDesc maxAttributeSize: 12 bytes.
struct VoxelHitAttributes
{
    float2 onFace;    // 0..1 along the face's axes: what a triangle's barycentrics are
    uint cellAndFace; // the voxel in its brick and its face (VoxelRayBox)
};

[shader("intersection")]
void voxelIntersectionMain()
{
    UniformBufferObject ubo = loadUbo(pushConstant.matrixReference);
    VoxelRayBox box = voxel_ray_box(RayTCurrent());
    if (!voxel_ray_candidate(ubo.voxelWorldReference, InstanceID(), PrimitiveIndex(), ObjectRayOrigin(), ObjectRayDirection(), RayTMin(), false, box))
        return;
    VoxelHitAttributes attributes;
    attributes.onFace = box.onFace;
    attributes.cellAndFace = box.cellAndFace;
    ReportHit(box.t, 0, attributes);
}

[shader("closesthit")]
void voxelClosestHitMain(inout PathPayload payload, in VoxelHitAttributes attributes)
{
    PathState path = PathPayload::unpack(payload);
    PathTracerHitInfo hit;
    hit.instanceID = InstanceID();
    hit.primitiveIndex = PrimitiveIndex() | attributes.cellAndFace;
    hit.barycentrics = attributes.onFace;
    hit.rayT = RayTCurrent();
    hit.rayOrigin = WorldRayOrigin();
    hit.rayDir = WorldRayDirection();
    hit.objectToWorld = ObjectToWorld3x4();
    pathTracerClosestHit(path, hit);
    payload = PathPayload::pack(path);
}
