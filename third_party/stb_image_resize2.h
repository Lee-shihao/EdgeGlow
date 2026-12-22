#ifndef STB_IMAGE_RESIZE2_H
#define STB_IMAGE_RESIZE2_H

/*
 * Minimal in-tree subset of the stb_image_resize2 single-header API.
 * Only stbir_resize_uint8_linear() with STBIR_RGB is required by camera_mf.cpp.
 * Replace this file with the official stb header when network access is available.
 */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum stbir_pixel_layout {
    STBIR_RGB = 3,
    STBIR_RGBA = 4
} stbir_pixel_layout;

int stbir_resize_uint8_linear(const unsigned char* input_pixels,
                              int input_w, int input_h, int input_stride_in_bytes,
                              unsigned char* output_pixels,
                              int output_w, int output_h, int output_stride_in_bytes,
                              stbir_pixel_layout pixel_layout);

#ifdef __cplusplus
}
#endif

#ifdef STB_IMAGE_RESIZE_IMPLEMENTATION

#include <math.h>

int stbir_resize_uint8_linear(const unsigned char* input_pixels,
                              int input_w, int input_h, int input_stride_in_bytes,
                              unsigned char* output_pixels,
                              int output_w, int output_h, int output_stride_in_bytes,
                              stbir_pixel_layout pixel_layout)
{
    int channels;
    int in_stride;
    int out_stride;
    int y;

    if (input_pixels == NULL || output_pixels == NULL ||
        input_w <= 0 || input_h <= 0 || output_w <= 0 || output_h <= 0) {
        return 0;
    }
    if (pixel_layout != STBIR_RGB && pixel_layout != STBIR_RGBA) {
        return 0;
    }

    channels = (pixel_layout == STBIR_RGB) ? 3 : 4;
    in_stride = input_stride_in_bytes != 0 ? input_stride_in_bytes : input_w * channels;
    out_stride = output_stride_in_bytes != 0 ? output_stride_in_bytes : output_w * channels;

    for (y = 0; y < output_h; ++y) {
        const float sy = (output_h > 1)
                             ? (float)y * (float)(input_h - 1) / (float)(output_h - 1)
                             : 0.0f;
        const int y0 = (int)sy;
        const int y1 = (y0 + 1 < input_h) ? y0 + 1 : y0;
        const float fy = sy - (float)y0;
        int x;

        for (x = 0; x < output_w; ++x) {
            const float sx = (output_w > 1)
                                 ? (float)x * (float)(input_w - 1) / (float)(output_w - 1)
                                 : 0.0f;
            const int x0 = (int)sx;
            const int x1 = (x0 + 1 < input_w) ? x0 + 1 : x0;
            const float fx = sx - (float)x0;
            int c;

            for (c = 0; c < channels; ++c) {
                const float v00 = (float)input_pixels[(size_t)y0 * in_stride + (size_t)x0 * channels + c];
                const float v01 = (float)input_pixels[(size_t)y0 * in_stride + (size_t)x1 * channels + c];
                const float v10 = (float)input_pixels[(size_t)y1 * in_stride + (size_t)x0 * channels + c];
                const float v11 = (float)input_pixels[(size_t)y1 * in_stride + (size_t)x1 * channels + c];
                const float top = v00 + (v01 - v00) * fx;
                const float bottom = v10 + (v11 - v10) * fx;
                const float value = top + (bottom - top) * fy;
                output_pixels[(size_t)y * out_stride + (size_t)x * channels + c] =
                    (unsigned char)(value + 0.5f);
            }
        }
    }
    return 1;
}

#endif /* STB_IMAGE_RESIZE_IMPLEMENTATION */

#endif /* STB_IMAGE_RESIZE2_H */
