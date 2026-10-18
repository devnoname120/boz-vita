#include "boz/boz_runtime.h"

#include "boz/apk_assets.h"
#include "boz/boz_config_patches.h"
#include "boz/boz_cotd_cast.h"
#include "boz/boz_game_patches.h"
#include "boz/boz_imports.h"
#include "boz/boz_livearea.h"
#include "boz/boz_paths.h"
#include "boz/boz_s3e_host.h"
#include "boz/boz_tweaks_guard.h"
#include "marmalade/s3e_vita.h"
#include "marmalade/xe3u_loader.h"
#include "utils/dialog.h"
#include "utils/glutil.h"
#include "utils/utils.h"

#include <psp2/appmgr.h>
#include <psp2/apputil.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>

#include <stdint.h>


#define BOZ_RUNTIME_THREAD_STACK_SIZE (2 * 1024 * 1024)
#define BOZ_RUNTIME_THREAD_PRIORITY 0x10000100
#define BOZ_XE3U_LOAD_ADDRESS 0x98000000u
#define BOZ_XE3U_DATA_OFFSET 0x003dc000u

static MarmaladeXe3uModule boz_module;

static const char *find_boz_image(void) {
  if (file_exists(BOZ_GAME_S3E_DEC_PATH)) {
    return BOZ_GAME_S3E_DEC_PATH;
  }
  if (file_exists(BOZ_GAME_S3E_PATH)) {
    return BOZ_GAME_S3E_PATH;
  }
  return NULL;
}

static uintptr_t boz_xe3u_resolve_import(const char *symbol, void *user) {
  (void)user;
  return boz_resolve_import(symbol);
}

static void init_vita_services(void) {
  sceAppUtilInit(&(SceAppUtilInitParam){}, &(SceAppUtilBootParam){});

  scePowerSetArmClockFrequency(444);
  scePowerSetBusClockFrequency(222);
  scePowerSetGpuClockFrequency(222);
  scePowerSetGpuXbarClockFrequency(166);


  if (!module_loaded("kubridge")) {
    fatal_error("Error: kubridge.skprx is not installed.");
  }

  gl_preload();
}

static int boz_runtime_run(void) {
  init_vita_services();
  boz_s3e_load_control_config();

  if (boz_validate_import_manifest() < 0) {
    fatal_error("BOZ import registry is incomplete.");
  }

  if (boz_apk_prepare_data_files() < 0) {
    fatal_error("Could not import required BOZ assets from %s.", BOZ_APK_PATH);
  }
  boz_livearea_generate_if_needed();

  const char *image_path = find_boz_image();
  if (!image_path) {
    fatal_error("Missing game data. Put the expected BOZ APK at %s.", BOZ_APK_PATH);
  }

  if (!is_dir(BOZ_DATA_GLES1_PATH)) {
    fatal_error("Missing BOZ resource directory: %s", BOZ_DATA_GLES1_PATH);
  }

  MarmaladeXe3uLoadOptions xe3u_options = {
      .rx_memblock_name = "boz_xe3u_rx",
      .rw_memblock_name = "boz_xe3u_rw",
      .load_address = BOZ_XE3U_LOAD_ADDRESS,
      .data_offset = BOZ_XE3U_DATA_OFFSET,
      .expected_import_count = (uint32_t)boz_import_manifest_count,
      .resolve_import = boz_xe3u_resolve_import,
      .patch_config = boz_config_patches_apply_embedded,
      .user = NULL,
  };

  if (marmalade_xe3u_load(&boz_module, image_path, &xe3u_options) < 0) {
    fatal_error("Could not load BOZ XE3U image from %s.", image_path);
  }

  gl_init();

  s3e_vita_set_image(boz_module.load_base, boz_module.header.base_addr, boz_module.header.code_mem_size);
  s3e_vita_init(boz_s3e_host(), boz_module.config_text);
  boz_game_patches_install_runtime();
  boz_cotd_cast_install_runtime();

  int result = boz_module.entry();

  s3e_vita_shutdown();
  marmalade_xe3u_unload(&boz_module);
  return result;
}

static int boz_runtime_thread_entry(SceSize args, void *argp) {
  (void)args;
  (void)argp;
  return boz_runtime_run();
}

int boz_runtime_main(void) {
  boz_tweaks_guard_block_if_loaded();

  SceUID thid = sceKernelCreateThread("boz_runtime", boz_runtime_thread_entry, BOZ_RUNTIME_THREAD_PRIORITY, BOZ_RUNTIME_THREAD_STACK_SIZE, 0, 0, NULL);
  if (thid < 0) {
    fatal_error("Could not create BOZ runtime thread: 0x%08x.", thid);
  }

  int start_result = sceKernelStartThread(thid, 0, NULL);
  if (start_result < 0) {
    fatal_error("Could not start BOZ runtime thread: 0x%08x.", start_result);
  }

  int result = 0;
  int wait_result = sceKernelWaitThreadEnd(thid, &result, NULL);
  if (wait_result < 0) {
    fatal_error("BOZ runtime thread wait failed: 0x%08x.", wait_result);
  }

  return result;
}
