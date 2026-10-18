#ifndef BOZ_CAMERA_INTERPOLATION_H
#define BOZ_CAMERA_INTERPOLATION_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void boz_camera_interpolation_install_runtime(void);
void boz_camera_interpolation_on_swap(void);
int boz_camera_interpolation_get_material_animation_alpha(float *alpha_out);
uint32_t boz_camera_interpolation_get_fixed_tick_serial(void);
uint32_t boz_camera_interpolation_get_presentation_frame(void);


#ifdef __cplusplus
}
#endif

#endif
