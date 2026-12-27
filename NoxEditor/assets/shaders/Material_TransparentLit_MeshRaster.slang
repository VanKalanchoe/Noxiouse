// Material_TransparentLit_Mesh.slang without ray tracing: the forward lighting of a frame that traces nothing, and of a graphics card or a game that cannot
// (Renderer::rasterPassDesc). A shader with a ray query anywhere in it needs a card with ray tracing, also where the query never runs.
#define NOX_NO_RAYS 1
#include "Material_TransparentLit_Mesh.slang"
