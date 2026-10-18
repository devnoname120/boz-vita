#include "boz/boz_msaa_config.h"


#include <strings.h>

static SceGxmMultisampleMode boz_msaa_mode = SCE_GXM_MULTISAMPLE_4X;

void boz_msaa_config_reset_config(void) { boz_msaa_mode = SCE_GXM_MULTISAMPLE_4X; }

int boz_msaa_config_value_is_valid(const char *value_text) {
  return value_text && value_text[0] &&
         (strcasecmp(value_text, "none") == 0 || strcasecmp(value_text, "2x") == 0 || strcasecmp(value_text, "4x") == 0);
}

int boz_msaa_config_parse_config_entry(const char *key, const char *value_text) {
  if (!key || strcasecmp(key, "msaa") != 0) {
    return 0;
  }

  if (!value_text || !value_text[0] || strcasecmp(value_text, "4x") == 0) {
    boz_msaa_mode = SCE_GXM_MULTISAMPLE_4X;
  } else if (strcasecmp(value_text, "none") == 0) {
    boz_msaa_mode = SCE_GXM_MULTISAMPLE_NONE;
  } else if (strcasecmp(value_text, "2x") == 0) {
    boz_msaa_mode = SCE_GXM_MULTISAMPLE_2X;
  } else {
    boz_msaa_mode = SCE_GXM_MULTISAMPLE_4X;
  }
  return 1;
}

SceGxmMultisampleMode boz_msaa_config_get_mode(void) { return boz_msaa_mode; }
