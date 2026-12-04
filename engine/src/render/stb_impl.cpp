// stb_image_write implementation, compiled in vf_stb (third-party warnings off): see
// cmake/Dependencies.cmake. Only PNG to memory is used (files are written atomically by
// platform::file_write_atomic).
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
