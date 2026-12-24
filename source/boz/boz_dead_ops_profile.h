#ifndef BOZ_DEAD_OPS_PROFILE_H
#define BOZ_DEAD_OPS_PROFILE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One camera submission, before and after presentation smoothing. */
typedef struct BozProfileCameraSample {
  uint32_t frame;
  uint32_t time_us;
  uint32_t transform;
  uint32_t tick_serial;
  float phase_alpha[2];
  float raw_position[3];
  float presented_position[3];
  uint8_t wrapped_mask;
  uint8_t alpha_valid_mask;
  uint8_t position_phase;
  uint8_t position_confidence;
  uint8_t position_active;
  uint8_t basis_phase;
  uint8_t basis_confidence;
  uint8_t basis_active;
  float raw_basis;
  float presented_basis;
} BozProfileCameraSample;

/* Diagnostic builds only (-DBOZ_DEAD_OPS_PROFILE=ON). */
#ifdef BOZ_DEAD_OPS_PROFILE
void boz_dead_ops_profile_install_runtime(void);
void boz_dead_ops_profile_swap_begin(void);
void boz_dead_ops_profile_swap_end(void);
void boz_dead_ops_profile_camera(const BozProfileCameraSample *sample);
#else
static inline void boz_dead_ops_profile_install_runtime(void) {}
static inline void boz_dead_ops_profile_swap_begin(void) {}
static inline void boz_dead_ops_profile_swap_end(void) {}
#endif

#ifdef __cplusplus
}
#endif

#endif
