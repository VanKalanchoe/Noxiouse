// stb_image and stb_image_write, implemented once for the engine in a file of their own: code that only reads or writes an image
// (the packager's executable icon, NoxToolsTest) links them without the texture importer's or the HLOD builder's dependencies.
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
