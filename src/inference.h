#pragma once

#include <stdint.h>

#define EG_INFERENCE_KEYPOINTS 17

bool Inference_Init();
void Inference_Shutdown();
bool Inference_IsMockMode();

// rgb192 为 192*192*3 的 RGB24 缓冲区。
// out_keypoints[i][0] = y, [i][1] = x, [i][2] = score，坐标归一化到 [0,1]。
bool Inference_Run(const uint8_t* rgb192,
                   float out_keypoints[EG_INFERENCE_KEYPOINTS][3],
                   float* out_avg_confidence);
