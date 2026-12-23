#ifndef STB_IMAGE_RESIZE2_H
#define STB_IMAGE_RESIZE2_H

/*
 * Minimal in-tree subset of the stb_image_resize2 single-header API.
 * camera_mf.cpp uses stbir_resize_uint8_area() (exact separable area/box
 * resampling for downscale, bilinear for upscale) to avoid aliasing when
 * shrinking a camera frame to 192x192.
 * Official stb_image_resize2 equivalent: stbir_resize_uint8() with
 * STBIR_FILTER_BOX for downscale and STBIR_FILTER_LINEAR for upscale.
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

// 精确面积平均（缩小）/ 双线性（放大）重采样，抗混叠。
int stbir_resize_uint8_area(const unsigned char* input_pixels,
                            int input_w, int input_h, int input_stride_in_bytes,
                            unsigned char* output_pixels,
                            int output_w, int output_h, int output_stride_in_bytes,
                            stbir_pixel_layout pixel_layout);

#ifdef __cplusplus
}
#endif

#ifdef STB_IMAGE_RESIZE_IMPLEMENTATION

#include <math.h>
#include <stdlib.h>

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

#define STBIR_MAX_TAPS 128

// 计算单轴输出像素 i 对应的源像素加权集合。
// 缩小(scale>=1)：对覆盖区间 [i*scale,(i+1)*scale) 内的源像素按重叠长度加权（面积滤波）。
// 放大(scale<1)：以输出像素中心做双线性插值（2 个抽头）。
static int stbir_axis_taps(int in_size, int out_size, int i,
                           int* indices, double* weights)
{
    const double scale = (double)in_size / (double)out_size;
    const double lo = (double)i * scale;
    const double hi = (double)(i + 1) * scale;
    int count = 0;

    if (scale >= 1.0) {
        int first = (int)floor(lo);
        int last = (int)ceil(hi);
        if (first < 0) first = 0;
        if (last > in_size) last = in_size;
        double sum = 0.0;
        for (int j = first; j < last && count < STBIR_MAX_TAPS; ++j) {
            const double a = lo > (double)j ? lo : (double)j;
            const double b = hi < (double)(j + 1) ? hi : (double)(j + 1);
            const double overlap = b - a;
            if (overlap > 0.0) {
                indices[count] = j;
                weights[count] = overlap;
                sum += overlap;
                ++count;
            }
        }
        if (sum > 0.0) {
            for (int k = 0; k < count; ++k) {
                weights[k] /= sum;
            }
        }
    } else {
        const double center = (lo + hi) * 0.5 - 0.5;
        int j0 = (int)floor(center);
        int j1 = j0 + 1;
        const double f = center - (double)j0;
        if (j0 < 0) { j0 = 0; j1 = 0; }
        if (j1 >= in_size) { j1 = in_size - 1; j0 = j1; }
        indices[0] = j0;
        if (j1 == j0) {
            weights[0] = 1.0; // 钳位到单一源像素，权重必须归一
            count = 1;
        } else {
            weights[0] = 1.0 - f;
            indices[1] = j1;
            weights[1] = f;
            count = 2;
        }
    }
    return count;
}

static unsigned char stbir_round_clamp(double value)
{
    if (value <= 0.0) return 0;
    if (value >= 255.0) return 255;
    return (unsigned char)(value + 0.5);
}

int stbir_resize_uint8_area(const unsigned char* input_pixels,
                            int input_w, int input_h, int input_stride_in_bytes,
                            unsigned char* output_pixels,
                            int output_w, int output_h, int output_stride_in_bytes,
                            stbir_pixel_layout pixel_layout)
{
    if (input_pixels == NULL || output_pixels == NULL ||
        input_w <= 0 || input_h <= 0 || output_w <= 0 || output_h <= 0) {
        return 0;
    }
    if (pixel_layout != STBIR_RGB && pixel_layout != STBIR_RGBA) {
        return 0;
    }
    const int channels = (pixel_layout == STBIR_RGB) ? 3 : 4;
    const int in_stride = input_stride_in_bytes != 0 ? input_stride_in_bytes : input_w * channels;
    const int out_stride = output_stride_in_bytes != 0 ? output_stride_in_bytes : output_w * channels;
    if (in_stride < input_w * channels || out_stride < output_w * channels) {
        return 0;
    }

    // 可分离两遍：水平(in_w -> out_w) 写临时缓冲，垂直(in_h -> out_h) 写目标。
    const size_t temp_stride = (size_t)output_w * (size_t)channels;
    unsigned char* temp = (unsigned char*)malloc(temp_stride * (size_t)input_h);
    if (temp == NULL) {
        return 0;
    }

    int h_idx[STBIR_MAX_TAPS];
    double h_w[STBIR_MAX_TAPS];
    for (int ox = 0; ox < output_w; ++ox) {
        const int count = stbir_axis_taps(input_w, output_w, ox, h_idx, h_w);
        for (int y = 0; y < input_h; ++y) {
            const unsigned char* srcRow = input_pixels + (size_t)y * (size_t)in_stride;
            unsigned char* dst = temp + (size_t)y * temp_stride + (size_t)ox * (size_t)channels;
            for (int c = 0; c < channels; ++c) {
                double acc = 0.0;
                for (int k = 0; k < count; ++k) {
                    acc += h_w[k] * (double)srcRow[(size_t)h_idx[k] * (size_t)channels + (size_t)c];
                }
                dst[c] = stbir_round_clamp(acc);
            }
        }
    }

    int v_idx[STBIR_MAX_TAPS];
    double v_w[STBIR_MAX_TAPS];
    for (int oy = 0; oy < output_h; ++oy) {
        const int count = stbir_axis_taps(input_h, output_h, oy, v_idx, v_w);
        unsigned char* dstRow = output_pixels + (size_t)oy * (size_t)out_stride;
        for (int ox = 0; ox < output_w; ++ox) {
            unsigned char* dst = dstRow + (size_t)ox * (size_t)channels;
            for (int c = 0; c < channels; ++c) {
                double acc = 0.0;
                for (int k = 0; k < count; ++k) {
                    const unsigned char* src = temp + (size_t)v_idx[k] * temp_stride +
                                              (size_t)ox * (size_t)channels + (size_t)c;
                    acc += v_w[k] * (double)*src;
                }
                dst[c] = stbir_round_clamp(acc);
            }
        }
    }

    free(temp);
    return 1;
}

#endif /* STB_IMAGE_RESIZE_IMPLEMENTATION */

#endif /* STB_IMAGE_RESIZE2_H */
