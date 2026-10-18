#ifndef BOZ_S3E_HOST_H
#define BOZ_S3E_HOST_H

#include "marmalade/s3e_vita.h"

#ifdef __cplusplus
extern "C" {
#endif

const S3eVitaHost *boz_s3e_host(void);
void boz_s3e_load_control_config(void);
int boz_s3e_xperia_play_controls_enabled(void);
int boz_s3e_hide_onscreen_joysticks_enabled(void);
int boz_s3e_smooth_fps_enabled(void);
int boz_s3e_data_file_verification_enabled(void);
const char *boz_s3e_multiplayer_nickname(void);

#ifdef __cplusplus
}
#endif

#endif
