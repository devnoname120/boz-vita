#ifndef BOZ_RUN_ANIMATION_FIX_H
#define BOZ_RUN_ANIMATION_FIX_H

#ifdef __cplusplus
extern "C" {
#endif

/* Removes the short stop at the start of every Dead Ops run animation loop. */
void boz_run_animation_fix_install_runtime(void);

#ifdef __cplusplus
}
#endif

#endif
