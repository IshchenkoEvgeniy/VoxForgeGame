// stb_image_write implementation, compiled in vf_stb (third-party warnings off): see
// cmake/Dependencies.cmake. Only PNG to memory is used (files are written atomically by
// platform::file_write_atomic).
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

// stb_image: PNG and JPEG from memory (pictures and textures imported into models).
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_MAX_DIMENSIONS 8192
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
