/* Decode a PNG file to top-row-first, 8-bit RGBA pixels.
 * Return 1 on success, 0 when the file does not exist, -1 on invalid/unsupported input. */
#pragma once

int pcPngDecodeRgba(const char* path, unsigned char** rgba_out,
                    unsigned int* width_out, unsigned int* height_out);
