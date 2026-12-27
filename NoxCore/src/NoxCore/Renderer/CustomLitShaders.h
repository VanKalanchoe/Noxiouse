#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Custom Lit (MaterialShadingModel::CustomLit; docs/plans/Stylized_Rendering_And_Material_Graph_Plan_2026-11.md step 3): the project's Material
// Shaders -- .slang files in its Assets, each with a light() and an ambient() function (NoxEditor/assets/shaders/CustomLit.slang) -- as the
// renderer compiles them. Every Material Shader goes into one generated file, each in a namespace of its own, with two functions that call
// the one a pixel's material names by its slot (custom_lit_light / custom_lit_ambient). Two small generated files then compile the
// deferred lighting and the forward shader with them (NOX_CUSTOM_LIT): the Custom Lit pass and the forward passes' Custom Lit variant.
//
// The project's material graphs (Renderer/MaterialGraph.h) go into a second generated file the same way, each graph's code in a namespace
// of its own with a function that calls the one a material names (material_graph_surface): a third small file compiles the G-buffer
// resolve with them, and the forward shader's variant has both files. Separate files: a graph's edit leaves the Custom Lit pass's cached
// binary as it is, a Material Shader's edit the G-buffer resolve's (pipelines are cached by the hash of their sources).
//
// The generated files live next to the executable, in shaders/Generated (beside the precompiled binaries, so a packaged game ships them
// and finds their binaries by the same keys); a manifest there lists the Material Shaders and the material graphs in slot order, which
// is how a packaged game -- that cannot read the sources or compile -- learns each one's slot.
namespace Nox
{
    // A Material Shader: its path in the project's Assets (generic separators; what MaterialData::CustomShader names) and its code.
    struct CustomLitSource
    {
        std::string Path;
        std::string Code;
        // The file on disk (absolute; empty: Path): what the #line before its code names, so a compile error names the real file and
        // the compiler can show its line (a path it cannot open made Slang quote the generated file's line instead).
        std::string File;
        // A material graph's lighting (MaterialGraphProgram::LightCode, its Custom Light / Custom Ambient pins) in a slot of its own,
        // rather than a Material Shader: its code reads the graph's inputs (material_graph_lit_inputs, generated with it).
        bool Graph = false;
    };

    // A material graph as the generated file has it: its path in the project's Assets and its generated code (CompileMaterialGraph's
    // Code; empty when it does not compile -- its case left out, materials naming it keep their own values).
    struct MaterialGraphSource
    {
        std::string Path;
        std::string Code;
        std::string MaskCode;    // MaterialGraphProgram::MaskCode (empty: no Opacity Mask)
        std::string SurfaceCode; // MaterialGraphProgram::SurfaceCode
        std::string VertexCode;  // MaterialGraphProgram::VertexCode (empty: no vertex-stage outputs)
    };

    namespace CustomLitShaders
    {
        // The code a new Material Shader starts with (Content Browser > + Add > Material Shader): a two-tone toon with a rim.
        std::string_view TemplateSource();

        // Step 5: hand-written surface() in a Material Shader (.slang). Detects whether `code` defines `void surface(...)` and/or
        // `light(...)`/`ambient(...)`, scans which `o.*` MaterialGraphOutputs fields it writes, and wraps it as a MaterialGraphSource.
        bool HasSurfaceFunction(std::string_view code);
        bool HasLightFunctions(std::string_view code);
        void DetectSurfaceOutputs(std::string_view code, uint32_t& outOutputs, uint32_t& outOutputs2);
        MaterialGraphSource BuildShaderSurfaceSource(const CustomLitSource& source, uint32_t outputs);

        // <executable folder>/shaders/Generated, and the two pipelines' sources in it.
        std::filesystem::path GeneratedFolder();
        // Another folder for the generated files, on this thread while it lives: packaging writes the game's into the project, so those of the
        // running renderer (whose shaders have other slots, or are being built) stay as they are.
        class GeneratedFolderScope
        {
        public:
            explicit GeneratedFolderScope(std::filesystem::path folder);
            ~GeneratedFolderScope();
            GeneratedFolderScope(const GeneratedFolderScope&) = delete;
            GeneratedFolderScope& operator=(const GeneratedFolderScope&) = delete;

        private:
            std::filesystem::path m_previous;
        };
        std::filesystem::path DeferredSourcePath(); // DeferredLightingCustomLit.slang
        std::filesystem::path ForwardSourcePath();  // TransparentLitCustomLit.slang
        // The same two without ray tracing (NOX_NO_RAYS): what a frame that traces nothing runs, and the only ones of a game or a
        // graphics card without it.
        std::filesystem::path DeferredRasterSourcePath(); // DeferredLightingCustomLitRaster.slang
        std::filesystem::path ForwardRasterSourcePath();  // TransparentLitCustomLitRaster.slang
        // A small file of the Material Shaders alone (with an entry point that calls them): compiled first, in a fraction of the
        // pipelines' time, so an error is reported as one -- a hot reload that failed would otherwise keep the last working binary.
        std::filesystem::path CheckSourcePath();    // CustomLitCheck.slang
        // The G-buffer resolve compiled with the material graphs (GBufferMaterial.slang with NOX_MATERIAL_GRAPH).
        std::filesystem::path GBufferSourcePath();  // GBufferMaterialGraph.slang
        // The visibility buffer and the shadow maps' depth with the material graphs (VisibilityBuffer.slang with NOX_MATERIAL_GRAPH):
        // a Masked material's Opacity Mask, any graph material's World Position Offset.
        std::filesystem::path VisibilitySourcePath(); // VisibilityBufferMaterialGraph.slang
        // The editor's stable entity IDs / depth and selection mask with the material graphs (their Opacity Mask and World Position Offset).
        std::filesystem::path StableDepthSourcePath();   // EditorStableDepthMaterialGraph.slang
        std::filesystem::path SelectionMaskSourcePath(); // SelectionMaskMaterialGraph.slang
        // The forward shader's mesh stage with the material graphs (Material_PBR_Mesh.slang with NOX_MATERIAL_GRAPH): World Position Offset
        // for translucent surfaces.
        std::filesystem::path ForwardMeshSourcePath(); // ForwardMeshMaterialGraph.slang
        // The ray tracing scene's World Position Offset (RayTracingOffset.slang with the material graphs): the moved vertices of the
        // instances whose graph offsets them, which their BLAS is refit from.
        std::filesystem::path RayTracingOffsetSourcePath(); // RayTracingOffsetMaterialGraph.slang
        // The graphs' Opacity Mask functions alone (MaterialGraphMasks.slang): what the ray tracing passes' variants include, so they compile
        // again only when a mask changes.
        std::filesystem::path GraphMasksSourcePath();
        // The graphs' surface functions alone (MaterialGraphSurfaces.slang): what the ray tracing passes that shade their hits include
        // besides the masks (NOX_MATERIAL_GRAPH_SURFACE: MaterialGraph.slang's material_graph_ray_surface).
        std::filesystem::path GraphSurfacesSourcePath();
        // The ray tracing passes with the material graphs (shaderIO.h RayHitAlpha with NOX_MATERIAL_GRAPH_MASK; the hit shading with
        // NOX_MATERIAL_GRAPH_SURFACE): each engine shader and its generated variant (<name>GraphMask.slang beside the other generated files).
        struct RayTracingMaskVariant
        {
            std::string Source;  // as the pipelines name it, "assets/shaders/ShadowMask.slang"
            std::string Variant; // the generated file (generic separators)
            bool Surface = false; // it shades its hits: the graphs' surfaces too (else the masks alone: shadows, AO)
        };
        const std::vector<RayTracingMaskVariant>& RayTracingMaskVariants();
        // The shaders that trace rays, with the voxel world's boxes in their ray queries (VoxelRays.slang, NOX_VOXEL_RAYS): the generated
        // file beside the others that does nothing but define it and include `source` (an engine shader, or one of the generated variants
        // above). Used while the scene has voxel boxes only (Renderer::updateVoxelRayVariants): every other scene runs `source` itself.
        std::string VoxelRayVariant(const std::string& source);
        // Writes all of them (those not there or changed). False when one could not be written.
        bool WriteVoxelRayVariants();
        // The generated text of MaterialGraphMasks.slang (the graphs with a mask, in their slots).
        std::string GenerateGraphMaskDispatcher(const std::vector<std::string>& graphPaths, const std::vector<MaterialGraphSource>& graphs);
        // The generated text of MaterialGraphSurfaces.slang (every graph's surface, in its slot).
        std::string GenerateGraphSurfaceDispatcher(const std::vector<std::string>& graphPaths, const std::vector<MaterialGraphSource>& graphs);

        // The generated file's text for these Material Shaders, `paths[slot]` naming each one's slot (a path with no source here: its
        // case left out, it lights nothing): CustomLitShaders.slang.
        std::string GenerateDispatcher(const std::vector<std::string>& paths, const std::vector<CustomLitSource>& sources);
        // MaterialGraphs.slang for these material graphs, `graphPaths[slot]` naming each one's slot (one with no code: no case).
        std::string GenerateGraphDispatcher(const std::vector<std::string>& graphPaths, const std::vector<MaterialGraphSource>& graphs);

        // Writes the generated files and the manifest for `paths` / `graphPaths` (slot order) where their text changed. Returns whether
        // anything was written (the pipelines must be built again); throws nothing (a write that fails is logged and returns false).
        bool WriteGenerated(const std::vector<std::string>& paths, const std::vector<CustomLitSource>& sources,
                            const std::vector<std::string>& graphPaths = {}, const std::vector<MaterialGraphSource>& graphs = {});

        // <project>/slangdconfig.json for the Slang language server (VS Code's and Visual Studio's Slang extensions): the engine's shader
        // folder as a search path, so a Material Shader's `#include "CustomLit.slang"` resolves there (the generated file blanks that
        // line: it has the include already). Absolute, so per machine; written when the editor opens a project. False if not written.
        bool WriteCodeEditorConfig(const std::filesystem::path& projectDirectory, const std::filesystem::path& engineShaderDirectory);

        // The manifest's Material Shader paths in slot order (empty: none written), and its material graph paths.
        std::vector<std::string> ReadManifest();
        std::vector<std::string> ReadGraphManifest();

        // The active project's Material Shaders read from its Assets folder, sorted by path. `complete` says whether every one registered
        // was read: false in a packaged game (its assets are in the pack), which then uses the manifest and the binaries shipped with it.
        std::vector<CustomLitSource> GatherProjectSources(bool& complete);

        // The slot order for `sources` that keeps the slots `previous` gave (a material's packed slot stays valid while the editor runs):
        // previous paths still present keep their place, new ones are appended, removed ones leave an empty slot.
        std::vector<std::string> AssignSlots(const std::vector<std::string>& previous, const std::vector<CustomLitSource>& sources);
        // The same for any paths (the material graphs').
        std::vector<std::string> AssignPathSlots(const std::vector<std::string>& previous, const std::vector<std::string>& present);
    }
}
