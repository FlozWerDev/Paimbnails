// stb_image implementation tu; the only one defining stb_image_implementation.
// cap per-side size so decoders reject huge headers before allocating (16384 matches the scene loader caps)
#define STBI_MAX_DIMENSIONS 16384
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
