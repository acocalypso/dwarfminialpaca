/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_CAMERA_PARAMS_H
#define DW_CAMERA_PARAMS_H
#include <stdint.h>
/* Recovered global legacy exposure table, not per-camera limits. Native Alpaca
 * durations remain seconds and must not be rounded through this legacy table.
 * Return0 for an exact mapping, -1 for missing/invalid input or NULL output.
 * Reverse lookup intentionally provides no nearest/floor/ceil selection. */
int dw_camera_exposure_seconds(int32_t index,double *seconds);
int dw_camera_exposure_exact_index(double seconds,int32_t *index);
/* Extract observed fields only; reserved bits are not validated or rewritten. */
unsigned dw_camera_param_camera(uint64_t id);
unsigned dw_camera_param_category(uint64_t id);
unsigned dw_camera_param_number(uint64_t id);
#endif
