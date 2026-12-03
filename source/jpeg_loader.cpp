#include "jpeg_loader.h"
#include "jpgd.h"

unsigned char *sspi_jpeg_decode(const unsigned char *data, int len, int *w, int *h)
{
    int comps = 0;
    return jpgd::decompress_jpeg_image_from_memory(data, len, w, h, &comps, 4);
}
