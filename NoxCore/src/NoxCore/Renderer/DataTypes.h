#pragma once
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include "GeometryArena.h"
#include <glm/glm.hpp>
#include <glm/detail/type_quat.hpp>

namespace shaderio // Shader IO namespace -- shared layout between C++ and shaders
{
    using namespace glm; // GLSL-style types without the glm:: prefix inside the namespace
    #include "shaderIO.h"
}

namespace Nox
{
    // A submesh's morph targets as the renderer keeps them: their names and default weights (an entity's weights are by name), shared
    // by every instance of the submesh.
    struct MorphTargetInfo
    {
        std::vector<std::string> Names;
        std::vector<float> DefaultWeights;
    };

    struct MeshHandle
    {
        GeometryRange vertices;
        GeometryRange meshletDraws;
        GeometryRange meshletBounds; // one per meshlet, in draw order
        GeometryRange meshletVertices;
        GeometryRange meshletTriangles;
        GeometryRange rtIndices; // flat triangle list for the BLAS build and hit shading
        uint32_t blasId = UINT32_MAX;
        uint32_t gpuSceneMesh = UINT32_MAX; // GPU scene mesh slot
        // Geometry streaming (§5.7.2): the mesh's range of the page table, and its GeometryStreamer id (UINT32_MAX: not streamed).
        GeometryRange geometryPages;
        uint32_t streamingId = UINT32_MAX;
        // Skinned (bone weights): its bone influences in the skin stream, at the same element range as its vertices (§5.8.2).
        bool skin = false;
        // Vertex colors (MeshData::VertexColors): in the color stream at the same element range as its vertices.
        bool colors = false;
        bool colorOcclusion = false; // MeshData::VertexColorOcclusion

        // Morph targets: per vertex a GpuMorphRange in the morph range stream (the vertices' element range), the deltas they point
        // at in their own range of the morph delta stream; null when it has none.
        std::shared_ptr<const MorphTargetInfo> morphs;
        bool morphRanges = false;
        GeometryRange morphDeltas;
        // Local axis-aligned bounds of the vertices, worked out at upload (not saved): the editor's size readout and measuring use them.
        glm::vec3 boundsMin{ 0.0f };
        glm::vec3 boundsMax{ 0.0f };
        bool hasBounds = false;
        
        uint32_t GetFirstMeshlet() const { return meshletDraws.offset; }
        uint32_t GetMeshletCount() const { return meshletDraws.count; }
        bool IsValid() const { return vertices.count > 0; }
    };
    
    enum class AlphaMode : uint32_t
    {
        Opaque = 0,
        Mask   = 1,
        Blend  = 2
    };

    // How a material is lit (Unreal's Shading Model; docs/plans/Stylized_Rendering_And_Material_Graph_Plan_2026-11.md): physically
    // (Default Lit), not at all (Unlit: its base colour and emissive as they are), with toon lighting (bands or a ramp, a sharp
    // highlight, a rim), or by a lighting function of the project's own (Custom Lit: a Material Shader, MaterialData::CustomShader;
    // Renderer/CustomLitShaders.h). One byte in the .nmat / cooked layouts, where 0 / 1 were the old Unlit flag.
    enum class MaterialShadingModel : uint8_t
    {
        DefaultLit = 0,
        Unlit = 1,
        Toon = 2,
        CustomLit = 3,
        Subsurface = 4
    };
    inline constexpr int32_t MaterialCustomParameterCount = 4;

    // A texture a material reads: its file (empty: none) and the UV channel it is sampled with (MaterialData::UVChannels).
    struct MaterialTexture
    {
        std::string Path;
        int32_t Set = 0;
    };

    // A material's value for a parameter of its material graph (MaterialData::GraphParameters): a scalar's in x, a vector's in xyzw, or a
    // texture's path in the project's Assets (IsTexture).
    struct MaterialGraphParameterValue
    {
        std::string Name;
        bool IsTexture = false;
        glm::vec4 Value = glm::vec4(0.0f);
        std::string Texture;
    };

    // A material's UV channel: the mesh UV set it reads and the transform applied to it (glTF KHR_texture_transform: offset, rotation
    // counter-clockwise in radians, scale; uv' = T x R x S x uv). A texture names the channel it reads (its Set), so two textures on
    // one UV set with different transforms read two channels -- each texture its own transform, as Unreal's per-texture UVs.
    inline constexpr int32_t MaxMaterialUVChannels = 4;
    static_assert(MaxMaterialUVChannels == static_cast<int32_t>(shaderio::MaterialUVChannels), "GpuMaterial carries every UV channel");
    struct MaterialUVChannel
    {
        int32_t Source = 0;
        glm::vec2 Offset = glm::vec2(0.0f);
        float Rotation = 0.0f;
        glm::vec2 Scale = glm::vec2(1.0f);

        bool operator==(const MaterialUVChannel&) const = default;
        // The transform's rows (u' = row0 . (u, v, 1), v' = row1 . (u, v, 1)), as the shaders apply it (uv_transform).
        glm::vec3 Row0() const { return glm::vec3(std::cos(Rotation) * Scale.x, -std::sin(Rotation) * Scale.y, Offset.x); }
        glm::vec3 Row1() const { return glm::vec3(std::sin(Rotation) * Scale.x, std::cos(Rotation) * Scale.y, Offset.y); }
    };

    struct MaterialData
    {
        std::string Name;
        
        // Workflow: 0.0f = Metallic-Roughness, 1.0f = Specular-Glossiness
        float Workflow = 0.0f;
        
        // Specular-Glossiness Properties
        glm::vec4 DiffuseFactor = glm::vec4(1.0f);
        glm::vec4 SpecularFactor = glm::vec4(1.0f); // rgb: Specular Factor, a: Glossiness Factor
        
        // Base Color
        glm::vec4 BaseColorFactor = glm::vec4(1.0f);
        std::string BaseColorTexturePath;
        int32_t BaseColorTextureSet = 0;
        
        // PBR Properties (Metallic-Roughness). MeshImporter only reads a primitive's actual glTF material when one is
        // assigned (primitive.material >= 0); a primitive with none stays at these defaults. RoughnessFactor = 0.0
        // used to mean every such primitive rendered as a perfect mirror instead of a plain matte surface -- any mesh
        // exported without an explicit material (an easy thing to miss in Blender) turned into a "disco ball"
        // reflecting the environment. 1.0 (fully rough) is glTF's own spec default for roughnessFactor and the sane
        // fallback either way. MetallicFactor stays 0 (a non-metal fallback, also matching RTXPT/Donut's convention);
        // MeshImporter also corrects the vendored parser's synthetic 1/1 values for textureless transmission-only
        // materials without changing the vendor library.
        float MetallicFactor = 0.0f;
        float RoughnessFactor = 1.0f;
        std::string MetallicRoughnessTexturePath;
        int32_t PhysicalDescriptorTextureSet = 0;
        
        // Additional Maps
        std::string NormalTexturePath;
        int32_t NormalTextureSet = 0;
        float NormalScale = 1.0f;       // glTF normalTextureInfo.scale: the tangent-space X and Y scaled by it (the strength)
        
        std::string OcclusionTexturePath;
        int32_t OcclusionTextureSet = 0;
        float OcclusionStrength = 1.0f; // glTF occlusionTextureInfo.strength: 1 + strength x (occlusion - 1)
        
        // Emission
        glm::vec3 EmissiveFactor = glm::vec3(0.0f);
        std::string EmissiveTexturePath;
        int32_t EmissiveTextureSet = 0;
        float emissiveStrength = 1.0f;
        
        // Transmission (KHR_materials_transmission)
        float TransmissionFactor = 0.0f;
        std::string TransmissionTexturePath;
        int32_t TransmissionTextureSet = 0;

        // Index of Refraction (KHR_materials_ior), glTF spec default is 1.5
        float IOR = 1.5f;

        // Volume thickness (KHR_materials_volume), glTF spec default is 0 (infinitely thin).
        // Used by the hybrid RT transmission path to model this material as a thin slab of this
        // depth along the refracted ray instead of ray-tracing the mesh's own real back-face/bevel
        // geometry as the exit surface - the real geometry is fine for a plain box's flat faces but
        // breaks down near beveled/rounded edges, where the local surface isn't parallel to the
        // entry face and can bend or total-internal-reflect the ray in unintended directions.
        float Thickness = 0.0f;
        // Volume absorption (KHR_materials_volume): light crossing AttenuationDistance (world units) of the volume keeps
        // AttenuationColor of itself (Beer-Lambert). Distance 0 = infinite: no absorption, the glTF default.
        glm::vec3 AttenuationColor = glm::vec3(1.0f);
        float AttenuationDistance = 0.0f;
        // Diffuse transmission (KHR_materials_diffuse_transmission; RTXPT's DiffuseTransmissionFactor): how much of the diffuse
        // light goes through a thin surface to its other side -- leaves and cloth lit from behind. 0: none.
        float DiffuseTransmission = 0.0f;
        // shaderio::PathTracer* flags (thin surface, excluded from shadow rays, from an RTXPT material file).
        uint32_t PathTracerFlags = 0;
        // Depth bias (as HDRP's Mesh Decal View Bias, the decal materials' depth offset of the engine the Bistro came from): the
        // rasterizer draws the surface this much closer to the camera along the view ray, in world units, so geometry modelled onto
        // another surface (decals, trims, overlay layers lying in its plane) shows over it instead of z-fighting. Where it lands on
        // screen does not change. Tiny: just past the rounding between the two (~0.05 mm) -- the Bistro's edge decals have other
        // details 1.7 mm in front of them, which a millimetre of bias jumped over. 0: none.
        float DepthBias = 0.0f;

        // Alpha properties
        AlphaMode Mode = AlphaMode::Opaque;
        float AlphaMaskCutoff = 0.5f;
        bool DoubleSided = false;
        MaterialShadingModel ShadingModel = MaterialShadingModel::DefaultLit;
        bool IsUnlit() const { return ShadingModel == MaterialShadingModel::Unlit; }

        // The UV channels the textures read (their Set): by default channels 0 and 1 are UV sets 0 and 1 untransformed.
        MaterialUVChannel UVChannels[MaxMaterialUVChannels] = { MaterialUVChannel{ 0 }, MaterialUVChannel{ 1 }, MaterialUVChannel{ 0 }, MaterialUVChannel{ 0 } };

        // The lobes past the core metallic-roughness model, one slab as UE5 Substrate's (each glTF extension's names and defaults;
        // a factor of 0 turns its lobe off). Textures multiply their factor; the channel each reads is noted.
        // Clear coat (KHR_materials_clearcoat): a smooth dielectric layer over everything else (car paint, varnish).
        float ClearcoatFactor = 0.0f;
        MaterialTexture ClearcoatTexture;          // R
        float ClearcoatRoughnessFactor = 0.0f;
        MaterialTexture ClearcoatRoughnessTexture; // G
        MaterialTexture ClearcoatNormalTexture;    // none: the coat is flat (the base's normal map stays below it)
        float ClearcoatNormalScale = 1.0f;
        // Sheen (KHR_materials_sheen): the back-scatter of fibers at grazing angles (velvet, cloth).
        glm::vec3 SheenColorFactor = glm::vec3(0.0f);
        MaterialTexture SheenColorTexture;         // RGB, sRGB
        float SheenRoughnessFactor = 0.0f;
        MaterialTexture SheenRoughnessTexture;     // A
        // Specular (KHR_materials_specular): the dielectric reflection's strength and F0 tint (with IOR's F0).
        float SpecularStrength = 1.0f;
        MaterialTexture SpecularStrengthTexture;   // A
        glm::vec3 SpecularColorFactor = glm::vec3(1.0f);
        MaterialTexture SpecularColorTexture;      // RGB, sRGB
        // Iridescence (KHR_materials_iridescence): a thin film over the surface (soap bubbles, oil, heat-tinted metal).
        float IridescenceFactor = 0.0f;
        MaterialTexture IridescenceTexture;        // R
        float IridescenceIOR = 1.3f;
        float IridescenceThicknessMinimum = 100.0f; // nanometers
        float IridescenceThicknessMaximum = 400.0f;
        MaterialTexture IridescenceThicknessTexture; // G: from minimum (0) to maximum (1); none: the maximum
        // Anisotropy (KHR_materials_anisotropy): highlights stretched along a direction (brushed metal).
        float AnisotropyStrength = 0.0f;
        float AnisotropyRotation = 0.0f;           // radians, counter-clockwise from the tangent
        MaterialTexture AnisotropyTexture;         // RG: direction in tangent space, B: strength
        // Dispersion (KHR_materials_dispersion): 20 / Abbe number, how far refraction splits the colors apart (0: none).
        float Dispersion = 0.0f;

        // The Toon shading model's settings (ShadingModel Toon; ToonShading.slang). Diffuse: the light (times its shadow) in Bands
        // steps -- 1: lit / unlit, two tones -- with edges ToonBandSoftness wide; a Ramp texture, when set, replaces the bands (read
        // left to right by the light amount: dark to lit). Highlight: a sharp spot ToonSpecularSize big (0: none). Rim: a band at
        // grazing angles on the lit side, ToonRimWidth wide, in its colour (ToonRimIntensity 0: none). Stored in .nmat files only
        // (a cooked mesh's glTF materials are never toon).
        int32_t ToonBands = 2;
        float ToonBandSoftness = 0.05f;
        MaterialTexture ToonRampTexture;           // RGB, sRGB: left = unlit, right = fully lit
        float ToonSpecularSize = 0.1f;
        float ToonSpecularSoftness = 0.02f;
        float ToonSpecularIntensity = 1.0f;
        glm::vec3 ToonRimColor = glm::vec3(1.0f);
        float ToonRimWidth = 0.3f;
        float ToonRimIntensity = 0.0f;

        // The Custom Lit shading model's settings (ShadingModel CustomLit): the Material Shader that lights the surface (a .slang file
        // in the project's Assets, its light() and ambient() functions: CustomLit.slang) and what the material gives it -- four
        // parameters (Parameter 1-4: colours or numbers, as the shader reads them) and two textures (1: colour, sRGB; 2: data,
        // linear). Stored in .nmat files only ("NMA5").
        std::string CustomShader;                  // the Material Shader's path in the project's Assets (empty: none)
        glm::vec4 CustomParameters[MaterialCustomParameterCount] = { glm::vec4(1.0f), glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f) };
        MaterialTexture CustomTexture1;            // RGBA, sRGB
        MaterialTexture CustomTexture2;            // RGBA, linear

        // A material graph (Renderer/MaterialGraph.h; a .nmatgraph in the project's Assets): computes the surface -- what its Material Output
        // connects replaces the values above, the rest stay -- with the material's values for its parameters (Scalar / Vector Parameter
        // nodes, Texture Samples with a parameter name; by name, the graph's defaults where the material sets none: Unreal's material
        // instances). Stored in .nmat files only ("NMA6").
        std::string SurfaceGraph;                  // the graph's path in the project's Assets (empty: none)
        std::vector<MaterialGraphParameterValue> GraphParameters;

        // The Subsurface shading model's settings (ShadingModel Subsurface; SubsurfaceShading.slang, step R1):
        // light scattered beneath the surface (skin, wax, marble, jade). Stored in .nmat files ("NMA7").
        glm::vec3 SubsurfaceColor = glm::vec3(0.95f, 0.28f, 0.18f);
        float SubsurfaceOpacity = 0.5f;            // 0 = thin / strong backlit glow, 1 = thick / subtle wrap only
        float SubsurfaceRadius = 0.5f;             // 0..2: wrap scattering softness across the light terminator
        MaterialTexture SubsurfaceColorTexture;    // RGB, sRGB (multiplies SubsurfaceColor)
    };

    // The lobe textures of a material, with how each is read: sRGB color, or a tangent-space normal map.
    struct MaterialLobeTextureSlot
    {
        MaterialTexture MaterialData::* Member;
        bool SRGB;
        bool NormalMap;
    };
    inline constexpr MaterialLobeTextureSlot MaterialLobeTextures[] = {
        { &MaterialData::ClearcoatTexture, false, false },
        { &MaterialData::ClearcoatRoughnessTexture, false, false },
        { &MaterialData::ClearcoatNormalTexture, false, true },
        { &MaterialData::SheenColorTexture, true, false },
        { &MaterialData::SheenRoughnessTexture, false, false },
        { &MaterialData::SpecularStrengthTexture, false, false },
        { &MaterialData::SpecularColorTexture, true, false },
        { &MaterialData::IridescenceTexture, false, false },
        { &MaterialData::IridescenceThicknessTexture, false, false },
        { &MaterialData::AnisotropyTexture, false, false },
        { &MaterialData::ToonRampTexture, true, false },
        { &MaterialData::CustomTexture1, true, false },
        { &MaterialData::CustomTexture2, false, false },
    };
    
    enum class GltfLightType : uint32_t
    {
        Directional = 0,
        Point = 1,
        Spot = 2
    };

    struct LightNodeData
    {
        std::string Name;
        GltfLightType Type = GltfLightType::Point;
        int32_t NodeIndex = -1;
        glm::vec3 Color = glm::vec3(1.0f);
        float Intensity = 1.0f;
        float Range = 10.0f;
        float InnerConeAngle = 0.0f;  // in degrees
        float OuterConeAngle = 45.0f; // in degrees

        glm::vec3 Translation = glm::vec3(0.0f);
        glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        glm::vec3 Scale = glm::vec3(1.0f);
    };

    enum class GltfCameraType : uint32_t
    {
        Perspective = 0,
        Orthographic = 1
    };

    // glTF camera attached to a node. The aspect ratio is not stored: scene cameras follow the viewport aspect.
    struct CameraNodeData
    {
        std::string Name;
        GltfCameraType Type = GltfCameraType::Perspective;
        int32_t NodeIndex = -1;
        float VerticalFov = 0.785398f;  // radians (glTF perspective.yfov)
        float OrthographicSize = 10.0f; // full height (2 * glTF orthographic.ymag)
        float NearClip = 0.1f;
        float FarClip = 1000.0f;        // glTF zfar; infinite perspective cameras keep this default

        glm::vec3 Translation = glm::vec3(0.0f);
        glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        glm::vec3 Scale = glm::vec3(1.0f);
    };

    // glTF physics on a node (KHR_physics_rigid_bodies with KHR_implicit_shapes shapes), as Nox's components: a body
    // (RigidBody3DComponent) where the file has a motion, a collider (Box / Sphere / Capsule Collider 3D) where it has a collider or a
    // trigger. A collider without a body of its own is part of the nearest body above it (JoltPhysics3DScene builds the compound), or
    // gets a static body when there is none.
    struct NodePhysics
    {
        enum class BodyType : uint8_t { None = 0, Static, Dynamic, Kinematic };
        enum class ShapeType : uint8_t { None = 0, Box, Sphere, Capsule, Cylinder, Plane, Mesh };

        BodyType Body = BodyType::None;
        float Mass = 0.0f;        // kg; 0 = from the colliders' volume (RigidBody3DComponent::Mass)
        float GravityFactor = 1.0f;
        bool Trigger = false;     // the collider senses overlaps without pushing back (RigidBody3DComponent::IsSensor)
        ShapeType Shape = ShapeType::None;
        // Box: half extents. Sphere: radius in x. Capsule: (top) radius in x, half height of the straight part in y, bottom radius in z
        // (0: the same). Cylinder: top radius in x, half height in y, bottom radius in z (0: the same). Plane: half sizes in x and z
        // (0: unbounded).
        glm::vec3 Size{ 0.0f };
        float Friction = 0.5f;    // the physics material's dynamic friction
        float Restitution = 0.0f;
        // Mesh: the glTF mesh whose triangles (or convex hull) collide, and its submeshes in the asset that holds this node (resolved
        // when the asset is cooked; a count of 0: no node of that asset draws the mesh).
        int32_t ColliderMesh = -1;
        uint32_t ColliderFirstSubmesh = 0;
        uint32_t ColliderSubmeshCount = 0;
        bool Convex = false;
        // The collision filter (CollisionFilter3DComponent): empty lists, none.
        std::vector<std::string> Systems, CollideWith, NotCollideWith;

        // A joint on this node (PhysicsJoint3DComponent); ConnectedNode -1: none.
        struct Joint
        {
            int32_t ConnectedNode = -1;
            bool EnableCollision = false;
            uint8_t Axes[6] = {};          // PhysicsJoint3DComponent::Motion
            float Min[6] = {}, Max[6] = {}; // translation in the file's units (scaled with it), rotation in radians
            float LimitStiffness[3] = {}, LimitDamping[3] = {};
            struct Drive
            {
                bool Enabled = false;
                float PositionTarget = 0.0f, VelocityTarget = 0.0f, Stiffness = 0.0f, Damping = 0.0f, MaxForce = 0.0f;
            } Drives[6];
        } JointData;

        bool Any() const { return Body != BodyType::None || Shape != ShapeType::None || JointData.ConnectedNode >= 0; }
    };

    struct MeshNodeData
    {
        std::string Name;
        // -1: a root. FileLayoutParent: a per-mesh asset's "where the file put this mesh" instance (world transform); those
        // nodes only spawn when the model instance asks for the file layout (ModelInstanceComponent::AtFileLayout).
        static constexpr int32_t FileLayoutParent = -2;
        // A node of the file that the imported glTF scene does not reach (another scene's): kept so node indices stay the file's
        // (skins, clips, lights point at them), never spawned, no geometry.
        static constexpr int32_t OutsideScene = -3;
        int32_t Parent = -1;

        glm::vec3 Translation = glm::vec3(0.0f);
        glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        glm::vec3 Scale = glm::vec3(1.0f);

        uint32_t FirstSubmesh = UINT32_MAX;
        uint32_t SubmeshCount = 0;
        bool Skinned = false; // import time only (not cooked): the node's mesh is skinned by a glTF skin
        int32_t MeshIndex = -1;  // import time only: the glTF mesh this node instances
        int32_t SkinIndex = -1;  // import time only: the glTF skin of a skinned node
        int32_t RigidJoint = -1; // import time only: an unskinned mesh node's nearest joint above it (a rigid part of the character)
        std::string MeshName;    // import time only: that mesh's name
        // glTF extras (Blender's custom properties), flattened: key, value as text (strings as they are, the rest as JSON).
        std::vector<std::pair<std::string, std::string>> Extras;
        NodePhysics Physics;
    };
    
    // A streaming page of a mesh's cluster DAG (§5.7.2, Nanite's pages): whole groups of clusters with their own vertices, the
    // unit geometry is loaded and evicted in. A page's clusters, vertex block and cluster vertex/triangle lists are contiguous
    // ranges of the MeshData arrays, in page order; its clusters index its own vertex block (MeshletDraw::globalVertexOffset is
    // the block's first vertex). Saved as is in the cooked file (MeshSerializer).
    struct MeshPage
    {
        static constexpr uint32_t Root = 1u << 0; // always resident: holds groups nothing coarser replaces
        static constexpr uint32_t Colors = 1u << 1; // its mesh has vertex colors: a color block follows the vertex block

        uint32_t FirstCluster = 0;
        uint32_t ClusterCount = 0;
        uint32_t FirstVertex = 0;
        uint32_t VertexCount = 0;
        uint32_t FirstMeshletVertex = 0;
        uint32_t MeshletVertexCount = 0;
        uint32_t FirstMeshletTriangle = 0; // bytes
        uint32_t MeshletTriangleCount = 0;
        // Pages that must be resident while this one is: those holding the coarser clusters its groups were simplified into.
        uint32_t FirstDependency = 0;
        uint32_t DependencyCount = 0;
        // Conservative LOD bounds of its groups: a sphere around each group's simplified bounds and the largest error. The page
        // is wanted wherever that error projects above the LOD threshold (it can only over-ask).
        glm::vec3 LodCenter{ 0.0f };
        float LodRadius = 0.0f;
        float LodError = 0.0f;
        uint32_t Flags = 0;
        // Where its data starts in the cooked file: the vertex block (shaderio::PackedVertex), the color block (one packed RGBA8 per
        // vertex, only with Colors), the cluster vertex lists and the triangles, each padded to 16 bytes (PayloadBytes). Absolute once
        // read.
        uint64_t PayloadOffset = 0;

        bool IsRoot() const { return (Flags & Root) != 0; }
        bool HasColors() const { return (Flags & Colors) != 0; }
        static uint64_t Align16(uint64_t bytes) { return (bytes + 15) / 16 * 16; }
        uint64_t VertexBlockBytes() const { return Align16(sizeof(shaderio::PackedVertex) * uint64_t(VertexCount)); }
        uint64_t ColorBlockBytes() const { return HasColors() ? Align16(sizeof(uint32_t) * uint64_t(VertexCount)) : 0; }
        uint64_t MeshletVertexBlockBytes() const { return Align16(sizeof(uint32_t) * uint64_t(MeshletVertexCount)); }
        // Where each block starts in the payload.
        uint64_t ColorBlockOffset() const { return VertexBlockBytes(); }
        uint64_t MeshletVertexBlockOffset() const { return VertexBlockBytes() + ColorBlockBytes(); }
        uint64_t TriangleBlockOffset() const { return MeshletVertexBlockOffset() + MeshletVertexBlockBytes(); }
        uint64_t PayloadBytes() const { return TriangleBlockOffset() + Align16(MeshletTriangleCount); }
    };
    static_assert(sizeof(MeshPage) == 72, "MeshPage is written to the cooked file as is");

    // A morph target (glTF's primitive targets; Unreal's morph targets, Blender's shape keys): how far each vertex's position and
    // normal move at weight 1. The weighted targets are added to the vertices before skinning (ComputeSkinning.slang).
    struct MorphTarget
    {
        std::string Name;
        float DefaultWeight = 0.0f;       // the glTF mesh's weights: the shape it is drawn with when nothing sets the weight
        std::vector<glm::vec3> Positions; // per vertex of the mesh (MeshData::Vertices, same order), zero for an unmoved one
        std::vector<glm::vec3> Normals;
    };

    // A material value an entity can set for itself (MaterialComponent::Parameters; Unreal's dynamic material instance parameters,
    // Unity's MaterialPropertyBlock), over the material it draws with, without a material asset of its own.
    enum class MaterialParameter : uint8_t { BaseColor = 0, EmissiveColor, EmissiveStrength, Metallic, Roughness, Count };

    namespace MaterialParameters
    {
        inline const char* Name(MaterialParameter parameter)
        {
            switch (parameter)
            {
            case MaterialParameter::BaseColor: return "Base Color";
            case MaterialParameter::EmissiveColor: return "Emissive Color";
            case MaterialParameter::EmissiveStrength: return "Emissive Strength";
            case MaterialParameter::Metallic: return "Metallic";
            case MaterialParameter::Roughness: return "Roughness";
            default: return "Unknown";
            }
        }
        // MaterialParameter::Count when no parameter has that name.
        inline MaterialParameter FromName(std::string_view name)
        {
            for (uint8_t index = 0; index < static_cast<uint8_t>(MaterialParameter::Count); ++index)
                if (name == Name(static_cast<MaterialParameter>(index)))
                    return static_cast<MaterialParameter>(index);
            return MaterialParameter::Count;
        }
        // 3 for colors (RGB; base color keeps the material's alpha), 1 for numbers (x).
        inline int ComponentCount(MaterialParameter parameter)
        {
            return parameter == MaterialParameter::BaseColor || parameter == MaterialParameter::EmissiveColor ? 3 : 1;
        }
        inline void Apply(MaterialData& material, MaterialParameter parameter, const glm::vec4& value)
        {
            switch (parameter)
            {
            case MaterialParameter::BaseColor:
                material.BaseColorFactor = glm::vec4(glm::vec3(value), material.BaseColorFactor.a);
                material.DiffuseFactor = glm::vec4(glm::vec3(value), material.DiffuseFactor.a); // the specular-glossiness workflow's
                break;
            case MaterialParameter::EmissiveColor: material.EmissiveFactor = glm::vec3(value); break;
            case MaterialParameter::EmissiveStrength: material.emissiveStrength = value.x; break;
            case MaterialParameter::Metallic: material.MetallicFactor = value.x; break;
            case MaterialParameter::Roughness: material.RoughnessFactor = value.x; break;
            default: break;
            }
        }
        inline glm::vec4 Read(const MaterialData& material, MaterialParameter parameter)
        {
            switch (parameter)
            {
            case MaterialParameter::BaseColor: return material.BaseColorFactor;
            case MaterialParameter::EmissiveColor: return glm::vec4(material.EmissiveFactor, 0.0f);
            case MaterialParameter::EmissiveStrength: return glm::vec4(material.emissiveStrength);
            case MaterialParameter::Metallic: return glm::vec4(material.MetallicFactor);
            case MaterialParameter::Roughness: return glm::vec4(material.RoughnessFactor);
            default: return glm::vec4(0.0f);
            }
        }
    }

    // KHR_materials_variants: the material a submesh draws with while the named variant is selected (a submesh without an entry
    // for a variant keeps its own). VariantIndex is the variant's place in the file's list, what orders the variants.
    struct MaterialVariantMapping
    {
        std::string Variant;
        uint32_t VariantIndex = 0;
        MaterialData Material;
    };

    struct MeshData
    {
        std::string Name;
        std::vector<shaderio::Vertex> Vertices;
        std::vector<shaderio::MeshletBounds> Bounds;
        std::vector<shaderio::MeshletDraw> Draws;
        std::vector<uint32_t> MeshletVertices;
        std::vector<uint8_t> MeshletTriangles;

        // Streaming pages (§5.7.2), empty for geometry without a cluster DAG (one level, every cluster always resident). The
        // root pages come first.
        std::vector<MeshPage> Pages;
        std::vector<uint32_t> PageDependencies;
        uint32_t RootPageCount = 0;
        // Local bounds of all the vertices (paged geometry: the vertex arrays may hold only the root pages).
        glm::vec3 BoundsMin{ 0.0f };
        glm::vec3 BoundsMax{ 0.0f };
        // Vertex colors (glTF COLOR_0, Vertex::color): kept, in the color stream, only when set; the vertices' colors are ignored
        // (white) otherwise.
        bool VertexColors = false;
        // The vertex colours' alpha is ambient occlusion (the voxel chunk meshes' corner AO), not opacity: the G-buffer's occlusion, which
        // darkens the ambient and indirect light only.
        bool VertexColorOcclusion = false;
        // Geometry replaced often (VX7: a streamed voxel world's chunk meshes): its BLAS built for a fast build, not compacted -- a
        // fast-trace build with compaction cost several ms of GPU a frame while a 1 m world streamed (the user's ray tracing profile).
        bool FastBuildBlas = false;
        // Land far away (VoxelFarLandMeshes): left out of shadow maps and light probes. BoundsMin / BoundsMax are set, it has no skin.
        bool Distant = false;
        // Distant geometry only: with ray tracing indices and a BLAS too (while something ray traces the scene).
        bool DistantRayTraced = false;
        // Morph targets: a mesh with them is one level (no cluster LOD, as skinned geometry: a simplified surface would move wrongly).
        std::vector<MorphTarget> Morphs;
        // Material variants of this submesh (empty for most meshes).
        std::vector<MaterialVariantMapping> MaterialVariants;
        // Set when only the root pages were read: Vertices, MeshletVertices and MeshletTriangles hold just those, the other pages
        // stream from this cooked file (MeshPage::PayloadOffset).
        std::filesystem::path StreamedFrom;

        bool IsStreamed() const { return !StreamedFrom.empty() && RootPageCount < Pages.size(); }
    };

    // The geometry stream's vertex format (shaderio::PackedVertex, §5.8.2): packed when a mesh is cooked (version 4) or uploaded,
    // unpacked when a cook is read (the importer, HLOD bake and editor tools work on shaderio::Vertex). Mirrors unpackVertex in
    // shaderIO.h.
    namespace VertexPacking
    {
        // Octahedral: the unit vector onto |x| + |y| + |z| = 1, the lower half folded over the upper (each component in [-1, 1]).
        inline glm::vec2 OctEncode(glm::vec3 n)
        {
            const float sum = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
            if (sum <= 0.0f)
                return glm::vec2(0.0f, 0.0f); // a zero vector: decodes as +Z
            n /= sum;
            if (n.z < 0.0f)
            {
                const glm::vec2 folded((1.0f - std::abs(n.y)) * (n.x >= 0.0f ? 1.0f : -1.0f), (1.0f - std::abs(n.x)) * (n.y >= 0.0f ? 1.0f : -1.0f));
                return folded;
            }
            return glm::vec2(n.x, n.y);
        }
        inline glm::vec3 OctDecode(glm::vec2 e)
        {
            glm::vec3 n(e.x, e.y, 1.0f - std::abs(e.x) - std::abs(e.y));
            const float t = std::clamp(-n.z, 0.0f, 1.0f);
            n.x += n.x >= 0.0f ? -t : t;
            n.y += n.y >= 0.0f ? -t : t;
            return glm::normalize(n);
        }
        // [-1, 1] to an unsigned integer of `bits` bits, rounded.
        inline uint32_t Quantize(float value, uint32_t bits)
        {
            const float scale = float((1u << bits) - 1u);
            return static_cast<uint32_t>(std::lround(std::clamp(value * 0.5f + 0.5f, 0.0f, 1.0f) * scale));
        }
        inline float Dequantize(uint32_t value, uint32_t bits) { return float(value) * (2.0f / float((1u << bits) - 1u)) - 1.0f; }

        inline shaderio::PackedVertex Pack(const shaderio::Vertex& vertex)
        {
            shaderio::PackedVertex packed{};
            packed.pos = vertex.pos;
            const glm::vec2 normal = OctEncode(vertex.normal);
            packed.normal = Quantize(normal.x, 16) | (Quantize(normal.y, 16) << 16);
            packed.uv0 = vertex.uv0;
            packed.uv1 = vertex.uv1;
            const glm::vec2 tangent = OctEncode(glm::vec3(vertex.tangent));
            packed.tangent = Quantize(tangent.x, 15) | (Quantize(tangent.y, 15) << 15) | (vertex.tangent.w < 0.0f ? 0x80000000u : 0u);
            return packed;
        }
        inline shaderio::Vertex Unpack(const shaderio::PackedVertex& packed)
        {
            shaderio::Vertex vertex{};
            vertex.pos = packed.pos;
            vertex.normal = OctDecode(glm::vec2(Dequantize(packed.normal & 0xFFFFu, 16), Dequantize(packed.normal >> 16, 16)));
            vertex.uv0 = packed.uv0;
            vertex.uv1 = packed.uv1;
            vertex.tangent = glm::vec4(OctDecode(glm::vec2(Dequantize(packed.tangent & 0x7FFFu, 15), Dequantize((packed.tangent >> 15) & 0x7FFFu, 15))),
                                       (packed.tangent & 0x80000000u) != 0 ? -1.0f : 1.0f);
            return vertex;
        }

        // Bone influences: 16-bit indices, 16-bit unorm weights (renormalized so they still sum to 1 after rounding).
        inline shaderio::SkinVertex PackSkin(const shaderio::Vertex& vertex)
        {
            const glm::vec4 weights = vertex.boneWeights;
            const float sum = weights.x + weights.y + weights.z + weights.w;
            const glm::vec4 normalized = sum > 0.0f ? weights / sum : glm::vec4(0.0f);
            uint32_t q[4];
            uint32_t total = 0;
            for (int i = 0; i < 4; ++i)
            {
                q[i] = static_cast<uint32_t>(std::lround(std::clamp(normalized[i], 0.0f, 1.0f) * 65535.0f));
                total += q[i];
            }
            if (sum > 0.0f && total != 65535u)
            {
                // The rounding error onto the largest weight.
                int largest = 0;
                for (int i = 1; i < 4; ++i)
                    largest = q[i] > q[largest] ? i : largest;
                q[largest] = static_cast<uint32_t>(std::clamp<int64_t>(int64_t(q[largest]) + 65535 - int64_t(total), 0, 65535));
            }
            shaderio::SkinVertex skin{};
            skin.boneIDs01 = (vertex.boneIDs.x & 0xFFFFu) | ((vertex.boneIDs.y & 0xFFFFu) << 16);
            skin.boneIDs23 = (vertex.boneIDs.z & 0xFFFFu) | ((vertex.boneIDs.w & 0xFFFFu) << 16);
            skin.boneWeights01 = q[0] | (q[1] << 16);
            skin.boneWeights23 = q[2] | (q[3] << 16);
            return skin;
        }
        inline void UnpackSkin(const shaderio::SkinVertex& skin, shaderio::Vertex& vertex)
        {
            vertex.boneIDs = glm::uvec4(skin.boneIDs01 & 0xFFFFu, skin.boneIDs01 >> 16, skin.boneIDs23 & 0xFFFFu, skin.boneIDs23 >> 16);
            vertex.boneWeights = glm::vec4(float(skin.boneWeights01 & 0xFFFFu), float(skin.boneWeights01 >> 16), float(skin.boneWeights23 & 0xFFFFu),
                                           float(skin.boneWeights23 >> 16)) / 65535.0f;
        }
        // Vertex colors as the color stream holds them: RGB sRGB-encoded 8 bits each (precision where the eye sees it, as a texture's),
        // A linear 8 bits. Mirrors unpackVertexColor in shaderIO.h.
        inline uint32_t PackColor(const glm::vec4& color)
        {
            auto encode = [](float linear)
            {
                linear = std::clamp(linear, 0.0f, 1.0f);
                const float srgb = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
                return static_cast<uint32_t>(std::lround(srgb * 255.0f));
            };
            const uint32_t alpha = static_cast<uint32_t>(std::lround(std::clamp(color.a, 0.0f, 1.0f) * 255.0f));
            return encode(color.r) | (encode(color.g) << 8) | (encode(color.b) << 16) | (alpha << 24);
        }
        inline glm::vec4 UnpackColor(uint32_t packed)
        {
            auto decode = [](uint32_t value)
            {
                const float srgb = float(value) / 255.0f;
                return srgb <= 0.04045f ? srgb / 12.92f : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
            };
            return glm::vec4(decode(packed & 0xFFu), decode((packed >> 8) & 0xFFu), decode((packed >> 16) & 0xFFu), float(packed >> 24) / 255.0f);
        }

        // Whether any vertex has a bone influence (a skinned mesh: its influences go to the skin stream).
        inline bool HasSkin(const std::vector<shaderio::Vertex>& vertices)
        {
            for (const shaderio::Vertex& vertex : vertices)
            {
                if (vertex.boneWeights.x + vertex.boneWeights.y + vertex.boneWeights.z + vertex.boneWeights.w > 0.0f)
                    return true;
            }
            return false;
        }
    }
}
