#pragma once
// The files a glTF needs beside it (2026-12-10): its external buffers (.bin) and images, as the URIs in its JSON name them -- what an
// import copies into the project with the model (Unreal's Interchange brings in a glTF's referenced files, never the whole folder it
// sits in). A .glb usually holds everything itself (none then).

#include <filesystem>
#include <string>
#include <vector>

namespace Nox
{
    struct GltfReferencedFile
    {
        std::filesystem::path Relative; // as the glTF names it, relative to the glTF's folder (URI percent-escapes decoded)
        bool Image = false;
    };

    // The external files `gltf` (a .gltf or .glb) references, each once, in the order found; `data:` URIs (embedded) are left out. False
    // with `error` set when the file cannot be read as glTF.
    bool GltfReferencedFiles(const std::filesystem::path& gltf, std::vector<GltfReferencedFile>& files, std::string& error);
}
