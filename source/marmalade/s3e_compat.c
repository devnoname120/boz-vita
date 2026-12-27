#include "boz/boz_multiplayer_crossplay.h"
#include "boz/boz_multiplayer_trace.h"
#include "marmalade/s3e_vita.h"
#include "marmalade/sound_record_compat.h"
#include "boz/boz_menu_smoothing.h"

#include "marmalade/lzma/LzmaDec.h"
#include "utils/dialog.h"
#include "utils/glutil.h"
#include "utils/utils.h"

#include <psp2/audioin.h>
#include <psp2/audioout.h>
#include <psp2/apputil.h>
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/rng.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/motion.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/power.h>
#include <psp2/sysmodule.h>
#include <psp2/system_param.h>
#include <psp2/touch.h>

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <malloc.h>
#include <mpg123.h>
#include <netdb.h>
#include <pthread.h>
#include <sndfile.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#ifdef FAR
#undef FAR
#endif

static const S3eVitaHost *s3e_vita_host = NULL;
static int32 s3e_device_language = S3E_DEVICE_LANGUAGE_ENGLISH;
static const char *s3e_device_locale = "en_US";

static const S3eVitaPaths *s3e_vita_paths(void) { return s3e_vita_host ? s3e_vita_host->paths : NULL; }

static const char *s3e_vita_path_or_empty(const char *path) { return path ?: ""; }

static void copy_string_truncated(char *destination, size_t destination_size, const char *source) {
  if (!destination || destination_size == 0) {
    return;
  }
  source = source ?: "";
  size_t length = strlen(source);
  if (length >= destination_size) {
    length = destination_size - 1;
  }
  memcpy(destination, source, length);
  destination[length] = '\0';
}

static void join_strings_truncated(char *destination, size_t destination_size, const char *prefix, const char *suffix) {
  if (!destination || destination_size == 0) {
    return;
  }
  prefix = prefix ?: "";
  suffix = suffix ?: "";
  size_t prefix_length = strlen(prefix);
  if (prefix_length >= destination_size) {
    prefix_length = destination_size - 1;
  }
  memcpy(destination, prefix, prefix_length);
  size_t remaining = destination_size - prefix_length - 1;
  size_t suffix_length = strlen(suffix);
  if (suffix_length > remaining) {
    suffix_length = remaining;
  }
  memcpy(destination + prefix_length, suffix, suffix_length);
  destination[prefix_length + suffix_length] = '\0';
}

static const char *s3e_vita_data_path(void) {
  const S3eVitaPaths *paths = s3e_vita_paths();
  return s3e_vita_path_or_empty(paths ? paths->data_path : NULL);
}

static const char *s3e_vita_game_data_path(void) {
  const S3eVitaPaths *paths = s3e_vita_paths();
  return s3e_vita_path_or_empty(paths ? paths->game_data_path : NULL);
}

static const char *s3e_vita_resource_path(void) {
  const S3eVitaPaths *paths = s3e_vita_paths();
  return s3e_vita_path_or_empty(paths ? paths->resource_path : NULL);
}

static const char *s3e_vita_apk_assets_path(void) {
  const S3eVitaPaths *paths = s3e_vita_paths();
  return s3e_vita_path_or_empty(paths ? paths->apk_assets_path : NULL);
}

static const char *s3e_vita_ram_path(void) {
  const S3eVitaPaths *paths = s3e_vita_paths();
  return s3e_vita_path_or_empty(paths ? paths->ram_path : NULL);
}

static const char *s3e_vita_resource_archive_suffix(void) {
  const S3eVitaPaths *paths = s3e_vita_paths();
  return s3e_vita_path_or_empty(paths ? paths->resource_archive_suffix : NULL);
}

static const char *s3e_vita_resource_archive_tmp_suffix(void) {
  const S3eVitaPaths *paths = s3e_vita_paths();
  return s3e_vita_path_or_empty(paths ? paths->resource_archive_tmp_suffix : NULL);
}

static const char *s3e_vita_loader_archive_suffix(void) {
  const S3eVitaPaths *paths = s3e_vita_paths();
  return s3e_vita_path_or_empty(paths ? paths->loader_archive_suffix : NULL);
}

static void s3e_vita_init_system_language(void) {
  int vita_language = SCE_SYSTEM_PARAM_LANG_ENGLISH_US;
  int result = sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_LANG, &vita_language);

  s3e_device_language = S3E_DEVICE_LANGUAGE_ENGLISH;
  s3e_device_locale = "en_US";
  if (result < 0) {
    return;
  }

  switch (vita_language) {
  case SCE_SYSTEM_PARAM_LANG_FRENCH:
    s3e_device_language = S3E_DEVICE_LANGUAGE_FRENCH;
    s3e_device_locale = "fr_FR";
    break;
  case SCE_SYSTEM_PARAM_LANG_SPANISH:
    s3e_device_language = S3E_DEVICE_LANGUAGE_SPANISH;
    s3e_device_locale = "es_ES";
    break;
  case SCE_SYSTEM_PARAM_LANG_GERMAN:
    s3e_device_language = S3E_DEVICE_LANGUAGE_GERMAN;
    s3e_device_locale = "de_DE";
    break;
  case SCE_SYSTEM_PARAM_LANG_ITALIAN:
    s3e_device_language = S3E_DEVICE_LANGUAGE_ITALIAN;
    s3e_device_locale = "it_IT";
    break;
  case SCE_SYSTEM_PARAM_LANG_ENGLISH_GB:
    s3e_device_locale = "en_GB";
    break;
  case SCE_SYSTEM_PARAM_LANG_ENGLISH_US:
  default:
    break;
  }

}

static const S3eVitaDeviceProfile *s3e_vita_device_profile(void) {
  return (s3e_vita_host && s3e_vita_host->device_profile) ? s3e_vita_host->device_profile() : NULL;
}

static int s3e_vita_touchpad_extension_enabled(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return profile && profile->enable_touchpad_extension;
}

static const char *s3e_vita_profile_os(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return (profile && profile->os) ? profile->os : "Android";
}

static const char *s3e_vita_profile_class(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return (profile && profile->device_class) ? profile->device_class : "ANDROID";
}

static const char *s3e_vita_profile_arch(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return (profile && profile->arch) ? profile->arch : "ARM";
}

static const char *s3e_vita_profile_runtime(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return (profile && profile->runtime) ? profile->runtime : "DALVIK";
}

static const char *s3e_vita_profile_device_id(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return (profile && profile->device_id) ? profile->device_id : "Vita";
}

static const char *s3e_vita_profile_device_name(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return (profile && profile->device_name) ? profile->device_name : "PlayStation Vita";
}

static const char *s3e_vita_unique_id(void) {
  static char text[33];
  static int initialized = 0;
  if (initialized) {
    return text;
  }

  uint8 bytes[16];
  char path[1024];
  int loaded = 0;
  snprintf(path, sizeof(path), "%sdevice-id.bin", s3e_vita_game_data_path());
  FILE *file = fopen(path, "rb");
  if (file) {
    loaded = fread(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
    fclose(file);
  }

  if (!loaded) {
    mkdir(s3e_vita_data_path(), 0777);
    mkdir(s3e_vita_game_data_path(), 0777);
    if (sceKernelGetRandomNumber(bytes, sizeof(bytes)) < 0) {
      uint64 seed = sceKernelGetProcessTimeWide() ^ (uintptr_t)&initialized;
      for (unsigned i = 0; i < sizeof(bytes); i++) {
        seed = seed * 6364136223846793005ULL + 1;
        bytes[i] = (uint8)(seed >> 32);
      }
    }
    file = fopen(path, "wb");
    if (file) {
      fwrite(bytes, 1, sizeof(bytes), file);
      fclose(file);
    }
  }

  static const char hex[] = "0123456789abcdef";
  for (unsigned i = 0; i < sizeof(bytes); i++) {
    text[i * 2] = hex[bytes[i] >> 4];
    text[i * 2 + 1] = hex[bytes[i] & 0x0f];
  }
  text[sizeof(text) - 1] = '\0';
  initialized = 1;
  return text;
}

static int s3e_vita_profile_screen_width(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return (profile && profile->screen_width > 0) ? profile->screen_width : 960;
}

static int s3e_vita_profile_screen_height(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return (profile && profile->screen_height > 0) ? profile->screen_height : 544;
}

static int s3e_vita_profile_screen_bucket(void) {
  const S3eVitaDeviceProfile *profile = s3e_vita_device_profile();
  return profile ? profile->isdevice_screen_bucket : 2;
}

#define BOZ_MAX_CALLBACKS 32
#define BOZ_MAX_TIMERS 32
#define BOZ_MAX_USER_FILE_SYSTEMS 8
#define BOZ_MAX_CONFIG 8192
#define BOZ_DZIP_ARCHIVE_CACHE_SLOTS 4
#define BOZ_CONFIG_STRING_MAX 1024
#define BOZ_SOUND_CHANNELS 32
#define BOZ_SOUND_DEFAULT_VOLUME 0x80
#define BOZ_AUDIO_OUTPUT_VOLUME BOZ_SOUND_DEFAULT_VOLUME
#define BOZ_DECOMP_INPUT_SIZE 16384
#define BOZ_VIRTUAL_RAM_SIZE (256 * 1024 * 1024)
#define BOZ_VIRTUAL_FREE_RAM_SIZE (192 * 1024 * 1024)
#define BOZ_AUDIO_OUTPUT_FREQ 44100
#define BOZ_AUDIO_FRAME_SAMPLES 4096
#define BOZ_AUDIO_RING_FRAMES 65536
#define BOZ_AUDIO_DECODE_CHUNK_FRAMES 2048
#define BOZ_AUDIO_PREBUFFER_MS 500
#define BOZ_SOUND_GEN_CHUNK_SAMPLES 2048
#define BOZ_AUDIO_MIX_HEADROOM 0.70f
#define BOZ_NET_MEMORY_SIZE (1024 * 1024)
#define BOZ_HTTP_HEADER_CAPTURE_MAX 4096u
#define BOZ_SURFACE_WIDTH 960
#define BOZ_SURFACE_HEIGHT 544
#define BOZ_SURFACE_PIXEL_SIZE_MASK 0x70
#define BOZ_MANAGER_SINGLETON_SLOT_OFFSET 0x004578c8
#define BOZ_SURFACE_PIXEL_SIZE_16 0x20
#define BOZ_SURFACE_PIXEL_SIZE_24 0x30
#define BOZ_SURFACE_PIXEL_SIZE_32 0x40
#define BOZ_SURFACE_GUARD_BYTES (4 * 1024 * 1024)
#define BOZ_S3E_TOUCHPAD_HASH 0x1dbd7ce8u
#define BOZ_S3E_ISDEVICE_HASH 0xe7c6ef51u
#define BOZ_S3E_AUDIOUNIT_HASH 0x9B347D33u
#define BOZ_S3E_SOUND_RECORD_HASH 0x579dbf78u
#define BOZ_S3E_ZEROCONF_HASH 0x9f590656u
#define BOZ_S3E_TOUCHPAD_FUNCS_SIZE (5u * sizeof(void *))
#define BOZ_S3E_ISDEVICE_FUNCS_SIZE (5u * sizeof(void *))
#define BOZ_S3E_SOUND_RECORD_FUNCS_SIZE (6u * sizeof(void *))
#define BOZ_S3E_ZEROCONF_FUNCS_SIZE (5u * sizeof(void *))
#define BOZ_SOUND_RECORD_CAPTURE_FREQ 16000
#define BOZ_SOUND_RECORD_CAPTURE_GRAIN 256
#define BOZ_SOUND_RECORD_MAX_CONVERTED_GRAIN 1024
#define BOZ_SOUND_RECORD_RING_SAMPLES 32768
#define BOZ_ZEROCONF_PORT 53531
#define BOZ_ZEROCONF_MAX_SEARCHES 4
#define BOZ_ZEROCONF_MAX_PUBLISHED 4
#define BOZ_ZEROCONF_MAX_RECORDS 16
#define BOZ_ZEROCONF_MAX_TXT_RECORDS 4
#define BOZ_ZEROCONF_NAME_MAX 160
#define BOZ_ZEROCONF_SERVICE_TYPE_MAX 64
#define BOZ_ZEROCONF_DOMAIN_MAX 32
#define BOZ_ZEROCONF_TXT_MAX 160
#define BOZ_ZEROCONF_ANNOUNCE_INTERVAL_MS 1000
#define BOZ_ZEROCONF_QUERY_INTERVAL_MS 2000
#define BOZ_ZEROCONF_RECORD_TIMEOUT_MS 5000
#define BOZ_ZEROCONF_SEARCH_MAGIC 0x425a4353u
#define BOZ_ZEROCONF_PUBLISHED_MAGIC 0x425a4350u
#define BOZ_ZEROCONF_INVALID_ADDRESS 0x00badaddu
#define BOZ_ISDEVICE_RESOURCE_INFO_SIZE 0x420u
#define BOZ_TOUCHPAD_LEFT_TOUCH_ID 0
#define BOZ_TOUCHPAD_RIGHT_TOUCH_ID 1
#define BOZ_TOUCHPAD_MAX_TOUCHES 2
#define BOZ_POINTER_TOUCH_LEFT_STICK_ID 0
#define BOZ_POINTER_TOUCH_RIGHT_STICK_ID 1
#define BOZ_POINTER_TOUCH_MAX_TOUCHES 2
#define BOZ_INPUT_EVENT_QUEUE_CAPACITY 64
#define BOZ_LEFT_STICK_CENTER_X (BOZ_SURFACE_WIDTH / 5)
#define BOZ_LEFT_STICK_CENTER_Y (BOZ_SURFACE_HEIGHT / 2)
#define BOZ_LEFT_STICK_DEADZONE 24
#define BOZ_POINTER_TOUCH_LEFT_STICK_CENTER_X (BOZ_SURFACE_WIDTH / 8)
#define BOZ_POINTER_TOUCH_RIGHT_STICK_CENTER_X ((BOZ_SURFACE_WIDTH * 11) / 16)
#define BOZ_POINTER_TOUCH_STICK_CENTER_Y ((BOZ_SURFACE_HEIGHT * 4) / 5)
#define BOZ_POINTER_TOUCH_STICK_RADIUS (BOZ_SURFACE_WIDTH / 7)
#define BOZ_POINTER_TOUCH_CONTINUITY_RADIUS (BOZ_POINTER_TOUCH_STICK_RADIUS * 2)
#define BOZ_POINTER_MIN_HOLD_MS 90
#define BOZ_RIGHT_STICK_CENTER_X ((BOZ_SURFACE_WIDTH * 4) / 5)
#define BOZ_RIGHT_STICK_CENTER_Y (BOZ_SURFACE_HEIGHT / 2)
#define BOZ_RIGHT_STICK_DEADZONE 24
#define BOZ_AKEYCODE_BACK 4
#define BOZ_AKEYCODE_DPAD_UP 19
#define BOZ_AKEYCODE_DPAD_DOWN 20
#define BOZ_AKEYCODE_DPAD_LEFT 21
#define BOZ_AKEYCODE_DPAD_RIGHT 22
#define BOZ_AKEYCODE_DPAD_CENTER 23
#define BOZ_AKEYCODE_MENU 82
#define BOZ_AKEYCODE_BUTTON_A 96
#define BOZ_AKEYCODE_BUTTON_B 97
#define BOZ_AKEYCODE_BUTTON_X 99
#define BOZ_AKEYCODE_BUTTON_Y 100
#define BOZ_AKEYCODE_BUTTON_R1 103
#define BOZ_AKEYCODE_BUTTON_START 108
#define BOZ_AKEYCODE_BUTTON_SELECT 109
#define BOZ_XPERIA_KEY_PREFIX 0x153700u
#define BOZ_XPERIA_KEY_MASK 0xffffff00u
#define BOZ_ENCODED_KEY_MIN 0x00010000u
#define BOZ_ENCODED_KEY_MAX 0x00ffffffu
#define BOZ_KEY_REPEAT_DELAY_SNAPSHOTS 2u
#define BOZ_KEY_REPEAT_INTERVAL_SNAPSHOTS 2u
/* Holds the Dead Ops input object, or NULL in every other mode. */
#define BOZ_DEAD_OPS_PLAYER_INPUT_GLOBAL_ADDR 0x4A462548u

typedef struct {
  int used;
  int cbid;
  s3eCallback fn;
  void *user_data;
} BozCallbackSlot;

typedef enum {
  S3E_TOUCHPAD_AVAILABLE = 0,
  S3E_TOUCHPAD_WIDTH = 1,
  S3E_TOUCHPAD_HEIGHT = 2,
} BozTouchpadProperty;

typedef enum {
  S3E_TOUCHPAD_EVENT = 0,
  S3E_TOUCHPAD_MOTION_EVENT = 1,
  S3E_TOUCHPAD_CALLBACK_MAX = 2,
} BozTouchpadCallback;

typedef enum {
  S3E_TOUCHPAD_ERR_NONE = 0,
  S3E_TOUCHPAD_ERR_PARAM = 1,
  S3E_TOUCHPAD_ERR_TOO_MANY = 2,
  S3E_TOUCHPAD_ERR_ALREADY_REG = 3,
  S3E_TOUCHPAD_ERR_NOT_FOUND = 4,
  S3E_TOUCHPAD_ERR_UNAVAIL = 5,
} BozTouchpadError;

typedef struct {
  int m_TouchID;
  int m_Pressed;
  int m_X;
  int m_Y;
} BozTouchpadEvent;

typedef struct {
  int m_TouchID;
  int m_X;
  int m_Y;
} BozTouchpadMotionEvent;

typedef enum {
  BOZ_INPUT_EVENT_POINTER_MOTION,
  BOZ_INPUT_EVENT_POINTER_TOUCH_MOTION,
  BOZ_INPUT_EVENT_POINTER_BUTTON,
  BOZ_INPUT_EVENT_POINTER_TOUCH,
  BOZ_INPUT_EVENT_TOUCHPAD_MOTION,
  BOZ_INPUT_EVENT_TOUCHPAD,
} BozInputEventType;

typedef struct {
  BozInputEventType type;
  uint32 sequence;
  int id;
  int pressed;
  int x;
  int y;
  int pressure;
  const char *source;
} BozInputEvent;

typedef struct {
  s3eKey abstract_key;
  s3eKey physical_key;
} BozKeyboardAbstractAlias;

typedef struct {
  uint32 raw_key;
  s3eKey physical_key;
} BozKeyboardRawQueryAlias;

typedef struct {
  uint32 sequence;
  int touch_result;
  int touch_down;
  int previous_reports;
  int raw_x;
  int raw_y;
  int pointer_x;
  int pointer_y;
  int pointer_down;
  int pointer_state;
  int left_touchpad_down;
  int left_touchpad_x;
  int left_touchpad_y;
  int right_touchpad_down;
  int right_touchpad_x;
  int right_touchpad_y;
} BozInputSnapshot;

typedef struct {
  int active;
  uint64 due_ms;
  s3eCallback fn;
  void *user_data;
} BozTimer;

typedef struct {
  char group[64];
  char key[96];
  char value[BOZ_CONFIG_STRING_MAX];
} BozConfigEntry;

typedef struct {
  int active_heap;
  s3eMemoryUsrMgr user_mem_mgr;
  int user_mem_mgr_active;
} BozMemoryThreadState;

typedef struct BozDzipArchiveCache {
  int valid;
  char dir_path[512];
  char archive_suffix[64];
  char archive_path[512];
} BozDzipArchiveCache;

typedef struct {
  const uint8 *data;
  sf_count_t size;
  sf_count_t pos;
} BozAudioMemory;

typedef enum {
  BOZ_AUDIO_SOURCE_NONE = 0,
  BOZ_AUDIO_SOURCE_PATH,
  BOZ_AUDIO_SOURCE_MEMORY,
} BozAudioSourceKind;

typedef struct {
  BozAudioSourceKind kind;
  char path[512];
  uint8 *buffer;
  uint32 buffer_len;
  uint32 repeat;
  uint32 generation;
} BozAudioRequest;

typedef enum {
  BOZ_FILE_SYSTEM,
  BOZ_FILE_MEMORY,
  BOZ_FILE_USER,
} BozFileKind;

struct s3eFile {
  uint32 magic;
  uint32 file_id;
  BozFileKind kind;
  FILE *fp;
  s3eUsrFile *user_file;
  s3eFileUserCallbacks *user_callbacks;
  uint8 *memory;
  size_t memory_size;
  size_t memory_pos;
  int64 known_size;
  int writable;
  int eof;
  char source_name[256];
};

struct s3eFileList {
  uint32 magic;
  DIR *dir;
  char dir_path[512];
  s3eUsrFileList *user_list;
  s3eFileUserCallbacks *user_callbacks;
};

struct s3eSocket {
  uint32 magic;
  int fd;
  s3eSocketType type;
  s3eSocketCallbackFn readable;
  void *readable_system_data;
  void *readable_user_data;
  s3eSocketCallbackFn writable;
  void *writable_system_data;
  void *writable_user_data;
  s3eSocketCallbackFn connect_cb;
  void *connect_user_data;
  char http_header[BOZ_HTTP_HEADER_CAPTURE_MAX];
  uint32 http_header_size;
  uint64 http_content_length;
  uint64 http_body_received;
  int http_header_done;
  int http_eof_pending;
};

typedef struct BozInetLookup {
  int pending;
  int succeeded;
  s3eCallback callback;
  void *user_data;
  s3eInetAddress *address;
} BozInetLookup;

typedef struct BozZeroConfSearch BozZeroConfSearch;
typedef struct BozZeroConfPublished BozZeroConfPublished;

typedef struct {
  void *m_RecordRef;
  s3eResult m_Error;
  const char *m_Name;
  const char *m_ServiceType;
  const char *m_Domain;
  const char *m_Hostname;
  uint16 m_Port;
  uint16 m_NumTxtRecords;
  char **m_TxtRecords;
  s3eInetIPAddress m_HostIP;
  s3eInetIPv6Address m_HostIPv6;
  uint8 m_IsIPv4;
} BozZeroConfAddRecord;

typedef struct {
  void *m_RecordRef;
  int16 m_Pad;
  int16 m_NumTxtRecords;
  char **m_TxtRecords;
} BozZeroConfUpdateRecord;

typedef int32 (*BozZeroConfAddCallback)(BozZeroConfSearch *search, BozZeroConfAddRecord *record, void *user_data);
typedef int32 (*BozZeroConfUpdateCallback)(BozZeroConfSearch *search, BozZeroConfUpdateRecord *record, void *user_data);
typedef int32 (*BozZeroConfRemoveCallback)(BozZeroConfSearch *search, void *record_ref, void *user_data);

typedef struct {
  uint8 magic[4];
  uint8 version;
  uint8 operation;
  uint8 reserved[2];
  uint32 host_ip;
  uint8 instance_id[16];
  uint8 service_id[8];
  uint8 port[2];
  uint16 txt_count_be;
  char name[BOZ_ZEROCONF_NAME_MAX];
  char service_type[BOZ_ZEROCONF_SERVICE_TYPE_MAX];
  char domain[BOZ_ZEROCONF_DOMAIN_MAX];
  char txt[BOZ_ZEROCONF_MAX_TXT_RECORDS][BOZ_ZEROCONF_TXT_MAX];
} BozZeroConfPacket;

typedef struct {
  int active;
  uint8 instance_id[16];
  uint8 service_id[8];
  uint64 last_seen_ms;
  uint32 host_ip;
  uint16 port;
  BozZeroConfAddRecord api;
  char name[BOZ_ZEROCONF_NAME_MAX];
  char service_type[BOZ_ZEROCONF_SERVICE_TYPE_MAX];
  char domain[BOZ_ZEROCONF_DOMAIN_MAX];
  char hostname[64];
  char txt[BOZ_ZEROCONF_MAX_TXT_RECORDS][BOZ_ZEROCONF_TXT_MAX];
  char *txt_ptrs[BOZ_ZEROCONF_MAX_TXT_RECORDS];
} BozZeroConfRecord;

struct BozZeroConfSearch {
  uint32 magic;
  int active;
  char service_type[BOZ_ZEROCONF_SERVICE_TYPE_MAX];
  char domain[BOZ_ZEROCONF_DOMAIN_MAX];
  BozZeroConfAddCallback add_callback;
  BozZeroConfUpdateCallback update_callback;
  BozZeroConfRemoveCallback remove_callback;
  void *user_data;
  uint64 next_query_ms;
  BozZeroConfRecord records[BOZ_ZEROCONF_MAX_RECORDS];
};

struct BozZeroConfPublished {
  uint32 magic;
  int active;
  uint8 service_id[8];
  uint16 port;
  uint16 txt_count;
  char name[BOZ_ZEROCONF_NAME_MAX];
  char service_type[BOZ_ZEROCONF_SERVICE_TYPE_MAX];
  char domain[BOZ_ZEROCONF_DOMAIN_MAX];
  char txt[BOZ_ZEROCONF_MAX_TXT_RECORDS][BOZ_ZEROCONF_TXT_MAX];
  uint64 next_announce_ms;
};

struct s3eDecompressionHandle {
  uint32 magic;
  s3eCompressionAlgorithms algorithm;
  z_stream stream;
  s3eCallback input_fn;
  void *user_data;
  uint8 input[BOZ_DECOMP_INPUT_SIZE];
  int eof;
};

typedef struct {
  int status;
  int volume;
  int rate;
  int pitch;
  int rate_uses_default;
  int64 uservar;
  int repeat;
  int position;
  const int16 *samples;
  uint32 num_samples;
  uint32 loop_from;
  uint64 position_fp;
  const int16 *orig_start;
  uint32 orig_num_samples;
  uint32 orig_repeat;
  uint32 generation;
  int end_pending;
  int stop_pending;
  s3eSoundEndSampleInfo end_info;
  s3eCallback callbacks[S3E_CHANNEL_CALLBACK_MAX];
  void *callback_user_data[S3E_CHANNEL_CALLBACK_MAX];
} BozSoundChannel;

_Static_assert(sizeof(BozSoundChannel) == 136, "BozSoundChannel layout changed");

typedef struct {
  uint32 callback_in_flight[S3E_CHANNEL_CALLBACK_MAX];
  pthread_t callback_thread[S3E_CHANNEL_CALLBACK_MAX];
} BozSoundCallbackState;

enum {
  BOZ_SOUND_CHANNEL_STOPPED = 0,
  BOZ_SOUND_CHANNEL_PLAYING = 1,
  BOZ_SOUND_CHANNEL_PAUSED = 2,
};

static int file_error = S3E_FILE_ERR_NONE;
static char file_read_overlay_basename[128];
static const uint8 *file_read_overlay_data;
static size_t file_read_overlay_size;
static int memory_error = S3E_MEMORY_ERR_NONE;
static int socket_error = S3E_SOCKET_ERR_NONE;
static uint8 *sce_net_memory = NULL;
static int sce_net_ready = 0;
static int config_error = 0;
static int quit_requested = 0;
static int exit_code = 0;
static int device_state = S3E_DEVICE_STATE_RUNNING;
static int audio_status = S3E_AUDIO_STOPPED;
static int audio_volume = 0x100;
static int audio_channel = 0;
static int audio_rate = BOZ_AUDIO_OUTPUT_FREQ;
static int audio_stream_channels = 1;
static uint64 audio_position_fp = 0;
static uint64 audio_duration_frames = 0;
static uint32 audio_repeat = 1;
static int16 audio_ring[BOZ_AUDIO_RING_FRAMES * 2];
static uint32 audio_ring_read = 0;
static uint32 audio_ring_write = 0;
static uint32 audio_ring_count = 0;
static uint32 audio_resample_phase = 0;
static uint32 audio_stream_generation = 1;
static int audio_stream_format_ready = 0;
static int audio_stream_started = 0;
static int audio_stream_final_eof = 0;
static pthread_mutex_t audio_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t audio_cond = PTHREAD_COND_INITIALIZER;
static pthread_t audio_worker_thread;
static int audio_worker_started = 0;
static int audio_worker_running = 0;
static BozAudioRequest audio_pending_request;
static volatile int audio_stop_pending = 0;
static int sound_volume = BOZ_SOUND_DEFAULT_VOLUME;
static int sound_default_freq = 11000;
static uint64 s3e_start_process_us = 0;
static uint8 *boz_image_base = NULL;
static uint32 boz_image_original_base = 0;
static uint32 boz_image_size = 0;
static int boz_manager_seen_valid = 0;
static int keyboard_enable_app_exit = 0;
static int pointer_x = 0;
static int pointer_y = 0;
static int pointer_down = 0;
static int pointer_state = S3E_POINTER_STATE_UP;
static int pointer_event_x = 0;
static int pointer_event_y = 0;
static int pointer_event_down = 0;
static int pointer_poll_down = 0;
static int pointer_poll_hover_pending = 0;
static int pointer_poll_x = 0;
static int pointer_poll_y = 0;
static int pointer_press_latched = 0;
static int pointer_release_latched = 0;
static int pointer_error = S3E_POINTER_ERR_NONE;
static int pointer_hide_cursor = 0;
static uint64 pointer_min_hold_until_ms = 0;
static int pointer_virtual_transform = 0;
static int pointer_virtual_rotation = S3E_SURFACE_BLIT_DIR_NORMAL;
static int pointer_virtual_left = 0;
static int pointer_virtual_top = 0;
static int pointer_virtual_width = BOZ_SURFACE_WIDTH;
static int pointer_virtual_height = BOZ_SURFACE_HEIGHT;
static int pointer_virtual_scale_x = 1 << 12;
static int pointer_virtual_scale_y = 1 << 12;
static int pointer_pressure_sensitivity = 100;
static int touchpad_x[BOZ_TOUCHPAD_MAX_TOUCHES] = {
    BOZ_LEFT_STICK_CENTER_X,
    BOZ_RIGHT_STICK_CENTER_X,
};
static int touchpad_y[BOZ_TOUCHPAD_MAX_TOUCHES] = {
    BOZ_LEFT_STICK_CENTER_Y,
    BOZ_RIGHT_STICK_CENTER_Y,
};
static int touchpad_down[BOZ_TOUCHPAD_MAX_TOUCHES] = {0};
static int touchpad_front_owned[BOZ_TOUCHPAD_MAX_TOUCHES] = {0};
static int pointer_touch_x[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {
    BOZ_POINTER_TOUCH_LEFT_STICK_CENTER_X,
    BOZ_POINTER_TOUCH_RIGHT_STICK_CENTER_X,
};
static int pointer_touch_y[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {
    BOZ_POINTER_TOUCH_STICK_CENTER_Y,
    BOZ_POINTER_TOUCH_STICK_CENTER_Y,
};
static int pointer_touch_down[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {0};
static int pointer_touch_report_id[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {-1, -1};
static int pointer_touch_suppress_generic[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {0};
static int analog_pointer_touch_slot[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {-1, -1};
static int touchpad_error = S3E_TOUCHPAD_ERR_NONE;
static int accelerometer_active = 0;
static int accelerometer_x = 0;
static int accelerometer_y = 0;
static int accelerometer_z = -1000;
static uint8 *surface_owned_buffer = NULL;
static uint32 surface_owned_size = 0;
static void *surface_ptr = NULL;
static uint32 surface_width = BOZ_SURFACE_WIDTH;
static uint32 surface_height = BOZ_SURFACE_HEIGHT;
static uint32 surface_pitch = BOZ_SURFACE_WIDTH * 2;
static s3eSurfacePixelType surface_pixel_type = S3E_SURFACE_PIXEL_TYPE_RGB565;
static s3eSurfaceBlitDirection surface_blit_direction = S3E_SURFACE_BLIT_DIR_NORMAL;
static uint32 *surface_display_buffer = NULL;
static uint32 surface_display_size = 0;
static SceUID surface_display_memblock = -1;
static int surface_gl_mode = 0;
static char gl_native_window_handle;

static int memory_heap_created[S3E_MEMORY_MAX_HEAPS];
static int32 memory_heap_size[S3E_MEMORY_MAX_HEAPS];
static int32 memory_heap_flags[S3E_MEMORY_MAX_HEAPS];
static pthread_key_t memory_thread_key;
static pthread_once_t memory_thread_key_once = PTHREAD_ONCE_INIT;
static int memory_thread_key_valid = 0;
static BozMemoryThreadState memory_main_thread_state;

static BozCallbackSlot device_callbacks[BOZ_MAX_CALLBACKS];
static BozCallbackSlot keyboard_callbacks[BOZ_MAX_CALLBACKS];
static BozCallbackSlot pointer_callbacks[BOZ_MAX_CALLBACKS];
static BozCallbackSlot touchpad_callbacks[BOZ_MAX_CALLBACKS];
static BozCallbackSlot surface_callbacks[BOZ_MAX_CALLBACKS];
static BozCallbackSlot gl_callbacks[BOZ_MAX_CALLBACKS];
static BozCallbackSlot audio_callbacks[BOZ_MAX_CALLBACKS];
static BozTimer timers[BOZ_MAX_TIMERS];
static BozInputSnapshot input_snapshot;
static BozInputEvent input_event_queue[BOZ_INPUT_EVENT_QUEUE_CAPACITY];
static uint32 input_event_head = 0;
static uint32 input_event_count = 0;
static uint32 input_sequence = 0;
static BozConfigEntry config_entries[BOZ_MAX_CONFIG];
static int config_count = 0;
static s3eFileUserCallbacks user_file_system_storage[BOZ_MAX_USER_FILE_SYSTEMS];
static s3eFileUserCallbacks *user_file_systems[BOZ_MAX_USER_FILE_SYSTEMS];
static const s3eFileUserCallbacks *user_file_system_originals[BOZ_MAX_USER_FILE_SYSTEMS];
static BozDzipArchiveCache dzip_archive_cache[BOZ_DZIP_ARCHIVE_CACHE_SLOTS];
static pthread_mutex_t dzip_archive_cache_mutex = PTHREAD_MUTEX_INITIALIZER;
static uint32 key_state[s3eKeyLast + 1];
static uint32 key_live_state[s3eKeyLast + 1];
static uint32 key_pending_edge_state[s3eKeyLast + 1];
static uint32 key_repeat_next_snapshot[s3eKeyLast + 1];
static uint8 keyboard_callback_down[s3eKeyLast + 1];
static SceCtrlData previous_ctrl;
static SceTouchData previous_touch;
static SceTouchPanelInfo front_touch_panel;
static int front_touch_panel_valid = 0;
static uint32 keyboard_snapshot_count = 0;
static int right_analog_pointer_active = 0;
static int touch_key_up = 0;
static int touch_key_down = 0;
static int touch_key_left = 0;
static int touch_key_right = 0;

static const BozKeyboardAbstractAlias keyboard_abstract_aliases[] = {
    {s3eKeyAbsGameA, (s3eKey)BOZ_AKEYCODE_BUTTON_A},
    {s3eKeyAbsGameA, s3eKeyButton3},
    {s3eKeyAbsGameB, (s3eKey)BOZ_AKEYCODE_BUTTON_B},
    {s3eKeyAbsGameB, s3eKeyButton4},
    {s3eKeyAbsGameC, (s3eKey)BOZ_AKEYCODE_BUTTON_Y},
    {s3eKeyAbsGameC, s3eKeyButton2},
    {s3eKeyAbsGameD, (s3eKey)BOZ_AKEYCODE_BUTTON_X},
    {s3eKeyAbsGameD, s3eKeyButton1},
    {s3eKeyAbsUp, s3eKeyUp},
    {s3eKeyAbsDown, s3eKeyDown},
    {s3eKeyAbsLeft, s3eKeyLeft},
    {s3eKeyAbsRight, s3eKeyRight},
    {s3eKeyAbsOk, s3eKeyOk},
    {s3eKeyAbsASK, s3eKeyLSK},
    {s3eKeyAbsBSK, s3eKeyBack},
};

static const BozKeyboardRawQueryAlias keyboard_raw_query_aliases[] = {
    {BOZ_AKEYCODE_DPAD_UP, s3eKeyUp},        {BOZ_AKEYCODE_DPAD_UP, s3eKeyAbsUp},       {BOZ_AKEYCODE_DPAD_DOWN, s3eKeyDown},
    {BOZ_AKEYCODE_DPAD_DOWN, s3eKeyAbsDown}, {BOZ_AKEYCODE_DPAD_LEFT, s3eKeyLeft},      {BOZ_AKEYCODE_DPAD_LEFT, s3eKeyAbsLeft},
    {BOZ_AKEYCODE_DPAD_RIGHT, s3eKeyRight},  {BOZ_AKEYCODE_DPAD_RIGHT, s3eKeyAbsRight}, {BOZ_AKEYCODE_DPAD_CENTER, s3eKeyOk},
    {BOZ_AKEYCODE_DPAD_CENTER, s3eKeyAbsOk}, {BOZ_AKEYCODE_BACK, s3eKeyBack},           {BOZ_AKEYCODE_BACK, s3eKeyAbsBSK},
    {BOZ_AKEYCODE_MENU, s3eKeyMenu},         {BOZ_AKEYCODE_BUTTON_A, s3eKeyAbsGameA},   {BOZ_AKEYCODE_BUTTON_A, s3eKeyOk},
    {BOZ_AKEYCODE_BUTTON_B, s3eKeyAbsGameB}, {BOZ_AKEYCODE_BUTTON_Y, s3eKeyButton2},    {BOZ_AKEYCODE_BUTTON_Y, s3eKeyAbsGameC},
    {BOZ_AKEYCODE_BUTTON_R1, s3eKeyRS},      {BOZ_AKEYCODE_BUTTON_START, s3eKeyEnter},  {BOZ_AKEYCODE_BUTTON_SELECT, s3eKeyMenu},
};
static BozSoundChannel sound_channels[BOZ_SOUND_CHANNELS];
static BozSoundCallbackState sound_callback_states[BOZ_SOUND_CHANNELS];
static uint32 sound_generation_counter = 1;
static int sound_channels_initialized = 0;
static s3eSocket *socket_list[64];
static BozInetLookup inet_lookup;
static BozZeroConfSearch zeroconf_searches[BOZ_ZEROCONF_MAX_SEARCHES];
static BozZeroConfPublished zeroconf_published[BOZ_ZEROCONF_MAX_PUBLISHED];
static int zeroconf_fd = -1;
static int zeroconf_multicast_joined = 0;
static uint8 zeroconf_instance_id[16];
static uint32 zeroconf_service_counter = 0;
static uint32 zeroconf_local_ip_cache = 0;
static pthread_t sound_thread;
static pthread_mutex_t sound_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sound_callback_cond = PTHREAD_COND_INITIALIZER;
static volatile int sound_thread_running = 0;
static int sound_thread_started = 0;
static int sound_port = -1;
static struct {
  pthread_mutex_t mutex;
  pthread_cond_t cond;
  pthread_t capture_thread;
  pthread_t dispatch_thread;
  int capture_thread_started;
  int dispatch_thread_started;
  int opening;
  int stop_requested;
  int port;
  BozSoundRecordStatus status;
  BozSoundRecordSettings settings;
  int error;
  int error_string;
  int pending_callback_error;
  s3eCallback callback;
  void *user_data;
  int16 ring[BOZ_SOUND_RECORD_RING_SAMPLES];
  uint32 ring_read;
  uint32 ring_write;
  uint32 ring_count;
  uint64 dropped_samples;
  int16 callback_samples[BOZ_SOUND_RECORD_MAX_SAMPLES * 2];
  int64 resample_position_q32;
  int16 resample_previous;
  int resample_has_previous;
} sound_record = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .cond = PTHREAD_COND_INITIALIZER,
    .port = -1,
    .status = BOZ_SOUND_RECORD_STOPPED,
    .settings =
        {
            .volume = BOZ_SOUND_RECORD_VOLUME_MAX,
            .stereo = 0,
            .frequency = 44100,
            .hint_milliseconds = BOZ_SOUND_RECORD_DEFAULT_HINT_MS,
        },
};
static uint32 file_id_counter = 0;

static char socket_hostname[128] = "vita";
static char socket_empty_string[1] = "";
static char embedded_resource_path_prefix[128] = "";

static int resolve_path(const char *filename, char *out, size_t out_size);
static int resolve_writable_path(const char *filename, char *out, size_t out_size);
static int resolve_existing_read_path(const char *filename, char *out, size_t out_size);
static const char *raw_path_payload(const char *filename);
static int resolve_apk_asset_read_path(const char *filename, char *out, size_t out_size);
static int ensure_dzip_resource_for_path(const char *filename, const char *destination_path);
static int should_try_user_file_system(const char *filename);
static void set_embedded_resource_path_prefix(const char *resource_path);
static BozMemoryThreadState *memory_thread_state(void);
static uint64 now_ms(void);
static int pump_zeroconf(void);
static void zeroconf_reset(void);
static void zeroconf_shutdown(void);
static int resolve_gles_archive_root_path(const char *filename, char *out, size_t out_size);
static void normalize_archive_path(char *path);
uintptr_t s3e_vita_runtime_addr(uint32 original_addr);
uint32 s3e_vita_original_addr_from_runtime(uint32 runtime_addr);
static uint32 keyboard_raw_query_alias_state(uint32 raw_key);
int32 s3eKeyboardGetState(uint32 raw_key);

int s3e_vita_read_guest_u32(uintptr_t ptr, uint32 *out);
int s3e_vita_read_guest_i32(uintptr_t ptr, int32 *out);
int32 s3eSurfaceGetInt(s3eSurfaceProperty property);
static void callback_fire(BozCallbackSlot *slots, int max_slots, int cbid, void *system_data);
static int callback_fire_first_handled(BozCallbackSlot *slots, int max_slots, int cbid, void *system_data);
static s3eResult surface_setup_internal(uint32 pixel_type_value, uint32 pitch, void *ptr, s3eSurfaceBlitDirection blit_direction);
static s3eResult touchpad_register(int32 cbid, s3eCallback fn, void *userData);
static s3eResult touchpad_unregister(int32 cbid, s3eCallback fn);
static int32 touchpad_get_int(int32 property);
static s3eResult isdevice_set_option3(int32 option, const char *value, int32 flags);
static s3eResult isdevice_set_option2(int32 option, const char *value);
static void isdevice_set_mode(int32 mode);
static int32 isdevice_get_screen_bucket(void);
static void *isdevice_get_resource_info(void);
void *s3eMallocBase(size_t size);
void s3eFreeBase(void *item);
void s3eAudioStop(void);
s3eResult s3eSoundChannelPlay(int channel, int16 *start, uint32 numSamples, int32 repeat, int32 loopfrom);
s3eResult s3eSoundChannelStop(int channel);
s3eResult s3eSoundChannelPause(int channel);
s3eResult s3eSoundChannelResume(int channel);
s3eResult s3eSoundChannelSetInt(int channel, s3eSoundChannelProperty property, int32 value);

static uint32 surface_bytes_per_pixel(s3eSurfacePixelType pixel_type) {
  switch (((uint32)pixel_type) & BOZ_SURFACE_PIXEL_SIZE_MASK) {
  case BOZ_SURFACE_PIXEL_SIZE_16:
    return 2;
  case BOZ_SURFACE_PIXEL_SIZE_24:
    return 3;
  case BOZ_SURFACE_PIXEL_SIZE_32:
    return 4;
  default:
    return 0;
  }
}

static s3eResult surface_setup_internal(uint32 pixel_type_value, uint32 pitch, void *ptr, s3eSurfaceBlitDirection blit_direction) {
  if (pixel_type_value == UINT32_MAX) {
    pixel_type_value = S3E_SURFACE_PIXEL_TYPE_RGB565;
  }
  s3eSurfacePixelType pixel_type = (s3eSurfacePixelType)pixel_type_value;

  uint32 bytes_per_pixel = surface_bytes_per_pixel(pixel_type);
  if (!bytes_per_pixel || blit_direction > S3E_SURFACE_BLIT_DIR_NATIVE) {
    return S3E_RESULT_ERROR;
  }

  uint32 effective_pitch = pitch ?: BOZ_SURFACE_WIDTH * bytes_per_pixel;
  if (effective_pitch < BOZ_SURFACE_WIDTH * bytes_per_pixel) {
    return S3E_RESULT_ERROR;
  }

  if (ptr) {
    surface_ptr = ptr;
  } else {
    uint32 required_size = effective_pitch * BOZ_SURFACE_HEIGHT;
    uint32 allocation_size = required_size + BOZ_SURFACE_GUARD_BYTES;
    if (allocation_size < required_size) {
      return S3E_RESULT_ERROR;
    }
    if (!surface_owned_buffer || surface_owned_size < allocation_size) {
      uint8 *new_buffer = realloc(surface_owned_buffer, allocation_size);
      if (!new_buffer) {
        return S3E_RESULT_ERROR;
      }
      surface_owned_buffer = new_buffer;
      surface_owned_size = allocation_size;
    }
    memset(surface_owned_buffer, 0, allocation_size);
    surface_ptr = surface_owned_buffer;
  }

  surface_width = BOZ_SURFACE_WIDTH;
  surface_height = BOZ_SURFACE_HEIGHT;
  surface_pitch = effective_pitch;
  surface_pixel_type = pixel_type;
  surface_blit_direction = blit_direction;
  return S3E_RESULT_SUCCESS;
}

static uint32 surface_rgb565_to_a8b8g8r8(uint16 pixel) {
  uint32 r = (pixel >> 11) & 0x1f;
  uint32 g = (pixel >> 5) & 0x3f;
  uint32 b = pixel & 0x1f;
  r = (r << 3) | (r >> 2);
  g = (g << 2) | (g >> 4);
  b = (b << 3) | (b >> 2);
  return 0xff000000u | (b << 16) | (g << 8) | r;
}

static int surface_ensure_display_buffer(void) {
  uint32 required = surface_width * surface_height * sizeof(uint32);
  if (surface_display_buffer && surface_display_size >= required) {
    return 1;
  }

  if (surface_display_memblock >= 0) {
    sceKernelFreeMemBlock(surface_display_memblock);
    surface_display_memblock = -1;
  } else {
    free(surface_display_buffer);
  }
  surface_display_buffer = NULL;
  surface_display_size = 0;

  uint32 alloc_size = (required + 0x3ffffu) & ~0x3ffffu;
  surface_display_memblock = sceKernelAllocMemBlock("boz_surface_display", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, alloc_size, NULL);
  if (surface_display_memblock >= 0 && sceKernelGetMemBlockBase(surface_display_memblock, (void **)&surface_display_buffer) >= 0) {
    surface_display_size = alloc_size;
    return 1;
  }

  if (surface_display_memblock >= 0) {
    sceKernelFreeMemBlock(surface_display_memblock);
    surface_display_memblock = -1;
  }
  surface_display_buffer = memalign(256, required);
  if (!surface_display_buffer) {
    return 0;
  }
  surface_display_size = required;
  return 1;
}

static void surface_copy_to_display_buffer(void) {
  const uint8 *src = (const uint8 *)surface_ptr;
  for (uint32 y = 0; y < surface_height; y++) {
    uint32 *dst = surface_display_buffer + y * surface_width;
    const uint8 *row = src + y * surface_pitch;

    if (surface_pixel_type == S3E_SURFACE_PIXEL_TYPE_RGB565) {
      const uint16 *pixels = (const uint16 *)row;
      for (uint32 x = 0; x < surface_width; x++) {
        dst[x] = surface_rgb565_to_a8b8g8r8(pixels[x]);
      }
    } else if (surface_pixel_type == S3E_SURFACE_PIXEL_TYPE_RGB888 || surface_pixel_type == S3E_SURFACE_PIXEL_TYPE_RGB888_3B) {
      for (uint32 x = 0; x < surface_width; x++) {
        uint32 r = row[x * 3 + 0];
        uint32 g = row[x * 3 + 1];
        uint32 b = row[x * 3 + 2];
        dst[x] = 0xff000000u | (b << 16) | (g << 8) | r;
      }
    } else {
      const uint32 *pixels = (const uint32 *)row;
      for (uint32 x = 0; x < surface_width; x++) {
        uint32 pixel = pixels[x];
        uint32 r = (pixel >> 16) & 0xff;
        uint32 g = (pixel >> 8) & 0xff;
        uint32 b = pixel & 0xff;
        uint32 a = (pixel >> 24) & 0xff;
        dst[x] = (a << 24) | (b << 16) | (g << 8) | r;
      }
    }
  }
}

static int surface_fire_copyup_callback(void) {
  if (!surface_ptr || !surface_display_buffer) {
    return 0;
  }

  s3eSurfaceCopyupInfo info;
  memset(&info, 0, sizeof(info));
  info.m_SrcSurface.m_Width = surface_width;
  info.m_SrcSurface.m_Height = surface_height;
  info.m_SrcSurface.m_Pitch = surface_pitch;
  info.m_SrcSurface.m_PixelType = surface_pixel_type;
  info.m_SrcSurface.m_Data = surface_ptr;
  info.m_DestSurface.m_Width = surface_width;
  info.m_DestSurface.m_Height = surface_height;
  info.m_DestSurface.m_Pitch = surface_width * sizeof(uint32);
  info.m_DestSurface.m_PixelType = S3E_SURFACE_PIXEL_TYPE_XBGR888;
  info.m_DestSurface.m_Data = surface_display_buffer;
  info.m_X = 0;
  info.m_Y = 0;
  info.m_Width = surface_width;
  info.m_Height = surface_height;
  info.m_BlitDirection = surface_blit_direction;
  return callback_fire_first_handled(surface_callbacks, BOZ_MAX_CALLBACKS, S3E_SURFACE_COPYUP, &info);
}

static void surface_present_display(void) {
  if (!surface_ptr || !surface_ensure_display_buffer()) {
    return;
  }

  if (!surface_fire_copyup_callback()) {
    surface_copy_to_display_buffer();
  }

  SceDisplayFrameBuf fb;
  memset(&fb, 0, sizeof(fb));
  fb.size = sizeof(fb);
  fb.base = surface_display_buffer;
  fb.pitch = surface_width;
  fb.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
  fb.width = surface_width;
  fb.height = surface_height;

  (void)sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
  sceDisplayWaitVblankStart();
}

static void set_file_error(int error) { file_error = error; }

static int64 get_drive_bytes_for_path(const char *path, int free_bytes) {
  struct statvfs vfs;
  char probe[512];

  if (!path || !path[0]) {
    path = s3e_vita_data_path();
  }

  snprintf(probe, sizeof(probe), "%s", path);
  for (;;) {
    if (statvfs(probe, &vfs) == 0) {
      unsigned long block_size = vfs.f_frsize ?: vfs.f_bsize;
      uint64 blocks = free_bytes ? (uint64)vfs.f_bavail : (uint64)vfs.f_blocks;
      uint64 bytes = blocks * (uint64)block_size;
      return bytes > 0x7fffffffffffffffULL ? (int64)0x7fffffffffffffffLL : (int64)bytes;
    }

    char *slash = strrchr(probe, '/');
    if (!slash || slash == probe) {
      break;
    }
    *slash = '\0';
  }

  if (statvfs(s3e_vita_data_path(), &vfs) == 0) {
    unsigned long block_size = vfs.f_frsize ?: vfs.f_bsize;
    uint64 blocks = free_bytes ? (uint64)vfs.f_bavail : (uint64)vfs.f_blocks;
    uint64 bytes = blocks * (uint64)block_size;
    return bytes > 0x7fffffffffffffffULL ? (int64)0x7fffffffffffffffLL : (int64)bytes;
  }

  return 0;
}

static int sce_net_errno_value(int result) {
  if (((uint32)result & 0xffff0000u) == 0x80410000u) {
    return result;
  }
  int *err = sceNetErrnoLoc();
  if (err && *err) {
    return *err;
  }
  return result;
}

static void set_socket_error_from_sce_code(int code) {
  uint32 ucode = (uint32)code;
  switch (code) {
  case SCE_NET_EWOULDBLOCK:
    socket_error = S3E_SOCKET_ERR_WOULDBLOCK;
    return;
  case SCE_NET_EINPROGRESS:
    socket_error = S3E_SOCKET_ERR_INPROGRESS;
    return;
  case SCE_NET_EALREADY:
    socket_error = S3E_SOCKET_ERR_ALREADY;
    return;
  case SCE_NET_EADDRINUSE:
    socket_error = S3E_SOCKET_ERR_ADDRINUSE;
    return;
  case SCE_NET_ENOTSOCK:
    socket_error = S3E_SOCKET_ERR_NOTSOCK;
    return;
  case SCE_NET_EMSGSIZE:
    socket_error = S3E_SOCKET_ERR_MSGSIZE;
    return;
  case SCE_NET_ENETDOWN:
  case SCE_NET_ENETUNREACH:
  case SCE_NET_EHOSTUNREACH:
    socket_error = S3E_SOCKET_ERR_NETDOWN;
    return;
  case SCE_NET_ECONNRESET:
    socket_error = S3E_SOCKET_ERR_CONNRESET;
    return;
  case SCE_NET_EISCONN:
    socket_error = S3E_SOCKET_ERR_ISCONN;
    return;
  case SCE_NET_ENOTCONN:
    socket_error = S3E_SOCKET_ERR_NOTCONN;
    return;
  case SCE_NET_EPIPE:
  case SCE_NET_ESHUTDOWN:
    socket_error = S3E_SOCKET_ERR_SHUTDOWN;
    return;
  case SCE_NET_ETIMEDOUT:
    socket_error = S3E_SOCKET_ERR_TIMEDOUT;
    return;
  case SCE_NET_ECONNREFUSED:
    socket_error = S3E_SOCKET_ERR_CONNREFUSED;
    return;
  case SCE_NET_EPERM:
  case SCE_NET_EACCES:
    socket_error = S3E_SOCKET_ERR_NOTPERM;
    return;
  default:
    break;
  }

  switch (ucode) {
  case SCE_NET_ERROR_EWOULDBLOCK:
    socket_error = S3E_SOCKET_ERR_WOULDBLOCK;
    break;
  case SCE_NET_ERROR_EINPROGRESS:
    socket_error = S3E_SOCKET_ERR_INPROGRESS;
    break;
  case SCE_NET_ERROR_EALREADY:
    socket_error = S3E_SOCKET_ERR_ALREADY;
    break;
  case SCE_NET_ERROR_EADDRINUSE:
    socket_error = S3E_SOCKET_ERR_ADDRINUSE;
    break;
  case SCE_NET_ERROR_ENOTSOCK:
    socket_error = S3E_SOCKET_ERR_NOTSOCK;
    break;
  case SCE_NET_ERROR_EMSGSIZE:
    socket_error = S3E_SOCKET_ERR_MSGSIZE;
    break;
  case SCE_NET_ERROR_ENETDOWN:
  case SCE_NET_ERROR_ENETUNREACH:
  case SCE_NET_ERROR_EHOSTUNREACH:
    socket_error = S3E_SOCKET_ERR_NETDOWN;
    break;
  case SCE_NET_ERROR_ECONNRESET:
    socket_error = S3E_SOCKET_ERR_CONNRESET;
    break;
  case SCE_NET_ERROR_EISCONN:
    socket_error = S3E_SOCKET_ERR_ISCONN;
    break;
  case SCE_NET_ERROR_ENOTCONN:
    socket_error = S3E_SOCKET_ERR_NOTCONN;
    break;
  case SCE_NET_ERROR_EPIPE:
  case SCE_NET_ERROR_ESHUTDOWN:
    socket_error = S3E_SOCKET_ERR_SHUTDOWN;
    break;
  case SCE_NET_ERROR_ETIMEDOUT:
    socket_error = S3E_SOCKET_ERR_TIMEDOUT;
    break;
  case SCE_NET_ERROR_ECONNREFUSED:
    socket_error = S3E_SOCKET_ERR_CONNREFUSED;
    break;
  case SCE_NET_ERROR_EPERM:
  case SCE_NET_ERROR_EACCES:
    socket_error = S3E_SOCKET_ERR_NOTPERM;
    break;
  default:
    socket_error = S3E_SOCKET_ERR_UNAVAIL;
    break;
  }
}

static void set_socket_error_from_sce_result(int result) { set_socket_error_from_sce_code(sce_net_errno_value(result)); }

static int sce_socket_error_is_async(int code) {
  uint32 ucode = (uint32)code;
  return code == SCE_NET_EINPROGRESS || code == SCE_NET_EALREADY || code == SCE_NET_EWOULDBLOCK || ucode == SCE_NET_ERROR_EINPROGRESS ||
         ucode == SCE_NET_ERROR_EALREADY || ucode == SCE_NET_ERROR_EWOULDBLOCK;
}

static int sce_socket_error_is_connected(int code) { return code == 0 || code == SCE_NET_EISCONN || (uint32)code == SCE_NET_ERROR_EISCONN; }

static int sce_net_init_result_is_ok(int result) {
  return result >= 0 || result == SCE_NET_EBUSY || result == SCE_NET_EALREADY || (uint32)result == SCE_NET_ERROR_EBUSY ||
         (uint32)result == SCE_NET_ERROR_EALREADY;
}

static int sce_net_error_is_not_init(int code) { return code == SCE_NET_ENOTINIT || (uint32)code == SCE_NET_ERROR_ENOTINIT; }

static int ensure_sce_net(void) {
  if (sce_net_ready) {
    return 1;
  }

  if (!sce_net_memory) {
    sce_net_memory = malloc(BOZ_NET_MEMORY_SIZE);
    if (!sce_net_memory) {
      socket_error = S3E_SOCKET_ERR_UNAVAIL;

      return 0;
    }
    memset(sce_net_memory, 0, BOZ_NET_MEMORY_SIZE);
  }

  int module_result = sceSysmoduleLoadModule(SCE_SYSMODULE_NET);

  if (module_result < 0 && module_result != SCE_SYSMODULE_LOADED) {
    socket_error = S3E_SOCKET_ERR_UNAVAIL;

    return 0;
  }

  SceNetInitParam net_init;
  net_init.memory = sce_net_memory;
  net_init.size = BOZ_NET_MEMORY_SIZE;
  net_init.flags = 0;
  int net_result = sceNetInit(&net_init);

  if (!sce_net_init_result_is_ok(net_result)) {
    set_socket_error_from_sce_result(net_result);

    return 0;
  }

  sce_net_ready = 1;

  return 1;
}

static void strip(char *text) {
  char *start = text;
  while (*start && isspace((unsigned char)*start)) {
    start++;
  }

  if (start != text) {
    memmove(text, start, strlen(start) + 1);
  }

  size_t len = strlen(text);
  while (len && isspace((unsigned char)text[len - 1])) {
    text[--len] = '\0';
  }

  if (len >= 2 && text[0] == '"' && text[len - 1] == '"') {
    memmove(text, text + 1, len - 2);
    text[len - 2] = '\0';
  }
}

static int string_ends_with_case(const char *text, const char *suffix) {
  if (!text || !suffix) {
    return 0;
  }

  size_t text_len = strlen(text);
  size_t suffix_len = strlen(suffix);
  return text_len >= suffix_len && strcasecmp(text + text_len - suffix_len, suffix) == 0;
}

static int is_resource_archive_index_path(const char *filename) { return filename && string_ends_with_case(filename, ".dz.dat"); }

static int gles_archive_exists_in_dir(const char *dir_path) {
  DIR *dir = opendir(dir_path);
  if (!dir) {
    return 0;
  }

  int found = 0;
  struct dirent *entry;
  while (!found && (entry = readdir(dir)) != NULL) {
    if (!string_ends_with_case(entry->d_name, s3e_vita_resource_archive_suffix())) {
      continue;
    }

    char path[512];
    if (snprintf(path, sizeof(path), "%s%s", dir_path, entry->d_name) >= (int)sizeof(path)) {
      continue;
    }

    struct stat st;
    found = stat(path, &st) == 0 && S_ISREG(st.st_mode);
  }

  closedir(dir);
  return found;
}

static int local_gles_archive_exists(void) { return gles_archive_exists_in_dir(s3e_vita_data_path()); }

static void config_set(const char *group, const char *key, const char *value) {
  if (config_count >= BOZ_MAX_CONFIG) {
    return;
  }

  copy_string_truncated(config_entries[config_count].group, sizeof(config_entries[config_count].group), group);
  copy_string_truncated(config_entries[config_count].key, sizeof(config_entries[config_count].key), key);
  copy_string_truncated(config_entries[config_count].value, sizeof(config_entries[config_count].value), value);
  config_count++;
}

static int32 get_free_memory_bytes(void) {
  SceKernelFreeMemorySizeInfo info;
  memset(&info, 0, sizeof(info));
  info.size = sizeof(info);

  if (sceKernelGetFreeMemorySize(&info) >= 0) {
    uint64 total = (uint64)info.size_user + (uint64)info.size_cdram + (uint64)info.size_phycont;
    if (total < BOZ_VIRTUAL_FREE_RAM_SIZE) {
      return BOZ_VIRTUAL_FREE_RAM_SIZE;
    }
    return total > INT32_MAX ? INT32_MAX : (int32)total;
  }

  return BOZ_VIRTUAL_FREE_RAM_SIZE;
}

static void *lzma_alloc(ISzAllocPtr alloc, size_t size) {
  (void)alloc;
  return malloc(size);
}

static void lzma_free(ISzAllocPtr alloc, void *address) {
  (void)alloc;
  free(address);
}

static ISzAlloc lzma_allocator = {lzma_alloc, lzma_free};

static int read_lzma_alone_size(const uint8 *data, uint32 len, size_t *out_size) {
  if (len < 13 || !out_size) {
    return 0;
  }

  uint64 size = 0;
  for (int i = 0; i < 8; i++) {
    size |= (uint64)data[5 + i] << (i * 8);
  }

  if (size == UINT64_MAX || size > SIZE_MAX) {
    return 0;
  }

  *out_size = (size_t)size;
  return 1;
}

static s3eResult decomp_lzma_alone(void *bufferIn, uint32 lenIn, void **bufferOut, uint32 *lenOut) {
  uint8 *input = bufferIn;
  size_t output_size = 0;

  if (!read_lzma_alone_size(input, lenIn, &output_size)) {
    return S3E_RESULT_ERROR;
  }

  uint8 *output = *bufferOut;
  if (output) {
    if (!lenOut || *lenOut < output_size) {
      return S3E_RESULT_ERROR;
    }
  } else {
    output = s3eMallocBase(output_size ?: 1);
    if (!output) {
      return S3E_RESULT_ERROR;
    }
  }

  SizeT dest_len = output_size;
  SizeT src_len = lenIn - 13;
  ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
  SRes result = LzmaDecode(output, &dest_len, input + 13, &src_len, input, 5, LZMA_FINISH_ANY, &status, &lzma_allocator);
  int finished = status == LZMA_STATUS_FINISHED_WITH_MARK || status == LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK ||
                 (status == LZMA_STATUS_NOT_FINISHED && dest_len == output_size);
  if (result != SZ_OK || !finished) {
    if (!*bufferOut) {
      s3eFreeBase(output);
    }
    return S3E_RESULT_ERROR;
  }

  *bufferOut = output;
  if (lenOut) {
    *lenOut = (uint32)dest_len;
  }
  return S3E_RESULT_SUCCESS;
}

static int16 clamp_sample(int value) {
  if (value > 32767) {
    return 32767;
  }
  if (value < -32768) {
    return -32768;
  }
  return (int16)value;
}

static uint32 channel_rate(const BozSoundChannel *channel) {
  if (channel->rate >= 1000) {
    return (uint32)channel->rate;
  }
  if (channel->pitch > 0) {
    return (uint32)((int64)sound_default_freq * channel->pitch / 0x10000);
  }
  return (uint32)sound_default_freq;
}

static int sound_clip_volume(int32 value) {
  if (value < 0) {
    return 0;
  }
  if (value > 0x100) {
    return 0x100;
  }
  return (int)value;
}

static int sound_clip_rate(int32 value) {
  if (value <= 0) {
    return 0;
  }
  if (value > 0x40000) {
    return 0x40000;
  }
  return (int)value;
}

static int sound_pitch_from_rate(int rate) {
  if (sound_default_freq <= 0) {
    return 0x10000;
  }
  int64 pitch = ((int64)rate * 0x10000) / sound_default_freq;
  if (pitch <= 0) {
    return 1;
  }
  if (pitch > INT32_MAX) {
    return INT32_MAX;
  }
  return (int)pitch;
}

static int sound_rate_from_pitch(int32 pitch) {
  if (pitch <= 0) {
    return 0;
  }
  int64 rate = ((int64)sound_default_freq * pitch) / 0x10000;
  if (rate <= 0) {
    rate = 1;
  }
  if (rate > 0x40000) {
    rate = 0x40000;
  }
  return (int)rate;
}

static void sound_channel_init_defaults_locked(BozSoundChannel *channel) {
  memset(channel, 0, sizeof(*channel));
  channel->status = BOZ_SOUND_CHANNEL_STOPPED;
  channel->volume = 0x100;
  channel->rate = sound_default_freq;
  channel->pitch = 0x10000;
  channel->rate_uses_default = 1;
  channel->generation = ++sound_generation_counter;
}

static void sound_init_channels_locked(void) {
  if (sound_channels_initialized) {
    return;
  }
  for (int i = 0; i < BOZ_SOUND_CHANNELS; i++) {
    sound_channel_init_defaults_locked(&sound_channels[i]);
  }
  sound_channels_initialized = 1;
}

static int sound_callback_is_current_thread_locked(const BozSoundChannel *channel, s3eSoundChannelCallback callback_id) {
  ptrdiff_t channel_index = channel - sound_channels;
  if (channel_index < 0 || channel_index >= BOZ_SOUND_CHANNELS) {
    return 0;
  }
  const BozSoundCallbackState *state = &sound_callback_states[channel_index];
  return state->callback_in_flight[callback_id] != 0 && pthread_equal(state->callback_thread[callback_id], pthread_self());
}

static void sound_callback_begin_locked(BozSoundChannel *channel, s3eSoundChannelCallback callback_id) {
  ptrdiff_t channel_index = channel - sound_channels;
  if (channel_index < 0 || channel_index >= BOZ_SOUND_CHANNELS) {
    return;
  }
  BozSoundCallbackState *state = &sound_callback_states[channel_index];
  if (state->callback_in_flight[callback_id] == 0) {
    state->callback_thread[callback_id] = pthread_self();
  }
  state->callback_in_flight[callback_id]++;
}

static void sound_callback_end_locked(BozSoundChannel *channel, s3eSoundChannelCallback callback_id) {
  ptrdiff_t channel_index = channel - sound_channels;
  if (channel_index < 0 || channel_index >= BOZ_SOUND_CHANNELS) {
    return;
  }
  BozSoundCallbackState *state = &sound_callback_states[channel_index];
  if (state->callback_in_flight[callback_id] == 0) {
    return;
  }
  state->callback_in_flight[callback_id]--;
  if (state->callback_in_flight[callback_id] == 0) {
    memset(&state->callback_thread[callback_id], 0, sizeof(state->callback_thread[callback_id]));
    pthread_cond_broadcast(&sound_callback_cond);
  }
}

static void sound_callback_wait_idle_locked(BozSoundChannel *channel, s3eSoundChannelCallback callback_id) {
  ptrdiff_t channel_index = channel - sound_channels;
  if (channel_index < 0 || channel_index >= BOZ_SOUND_CHANNELS) {
    return;
  }
  BozSoundCallbackState *state = &sound_callback_states[channel_index];
  while (state->callback_in_flight[callback_id] != 0 && !sound_callback_is_current_thread_locked(channel, callback_id)) {
    pthread_cond_wait(&sound_callback_cond, &sound_mutex);
  }
}

static void sound_callbacks_wait_idle_locked(BozSoundChannel *channel) {
  for (int callback_id = 0; callback_id < S3E_CHANNEL_CALLBACK_MAX; callback_id++) {
    sound_callback_wait_idle_locked(channel, (s3eSoundChannelCallback)callback_id);
  }
}

static int sound_callback_claim_locked(BozSoundChannel *channel, s3eSoundChannelCallback callback_id, s3eCallback callback, void *user_data) {
  sound_callback_wait_idle_locked(channel, callback_id);
  if (!callback || channel->callbacks[callback_id] != callback || channel->callback_user_data[callback_id] != user_data) {
    return 0;
  }
  sound_callback_begin_locked(channel, callback_id);
  return 1;
}

static void sound_invoke_callback_if_registered(int channel_index, s3eSoundChannelCallback callback_id, s3eCallback callback, void *user_data,
                                                s3eSoundEndSampleInfo *info) {
  pthread_mutex_lock(&sound_mutex);
  BozSoundChannel *channel = &sound_channels[channel_index];
  int claimed = sound_callback_claim_locked(channel, callback_id, callback, user_data);
  pthread_mutex_unlock(&sound_mutex);
  if (!claimed) {
    return;
  }

  callback(info, user_data);

  pthread_mutex_lock(&sound_mutex);
  sound_callback_end_locked(&sound_channels[channel_index], callback_id);
  pthread_mutex_unlock(&sound_mutex);
}

static int32 audio_lerp_sample(int16 a, int16 b, uint32 frac) {
  int32 delta = (int32)b - (int32)a;
  return (int32)a + (int32)(((int64)delta * frac) >> 16);
}

static int32 audio_ring_sample_at_locked(uint32 frame_offset, int channel_index) {
  if (frame_offset >= audio_ring_count || audio_stream_channels <= 0) {
    return 0;
  }
  if (channel_index < 0) {
    channel_index = 0;
  }
  if (channel_index >= audio_stream_channels) {
    channel_index = audio_stream_channels - 1;
  }

  uint32 frame_index = (audio_ring_read + frame_offset) % BOZ_AUDIO_RING_FRAMES;
  return audio_ring[(size_t)frame_index * 2 + channel_index];
}

static float sound_sample_to_float(int32 sample) {
  if (sample <= -32768) {
    return -1.0f;
  }
  if (sample >= 32767) {
    return 1.0f;
  }
  return (float)sample / 32768.0f;
}

static float sound_gain_from_volumes(int volume, int master_volume) {
  int clipped_volume = sound_clip_volume(volume);
  int clipped_master_volume = sound_clip_volume(master_volume);
  return ((float)clipped_volume * (float)clipped_master_volume) / (float)(0x100 * 0x100);
}

static void sound_mix_pair(float *mix, int frame_index, int32 left, int32 right, int volume, int master_volume) {
  int offset = frame_index * 2;
  float gain = sound_gain_from_volumes(volume, master_volume);
  mix[offset] += sound_sample_to_float(left) * gain;
  mix[offset + 1] += sound_sample_to_float(right) * gain;
}

static int16 sound_float_to_sample(float sample) {
  if (sample > 1.0f) {
    sample = 1.0f;
  } else if (sample < -1.0f) {
    sample = -1.0f;
  }

  float scaled = sample * 32767.0f;
  int32 rounded = (int32)(scaled + (scaled >= 0.0f ? 0.5f : -0.5f));
  return clamp_sample(rounded);
}

static void sound_finalize_mix_buffer(const float *mix, int16 *output, int frame_count) {
  for (int i = 0; i < frame_count * 2; i++) {
    output[i] = sound_float_to_sample(mix[i] * BOZ_AUDIO_MIX_HEADROOM);
  }
}

static void sound_channel_stop_locked(BozSoundChannel *channel, int notify_stop) {
  channel->generation = ++sound_generation_counter;
  channel->status = BOZ_SOUND_CHANNEL_STOPPED;
  channel->position = 0;
  channel->position_fp = 0;
  channel->samples = NULL;
  channel->num_samples = 0;
  channel->loop_from = 0;
  if (notify_stop) {
    channel->stop_pending = 1;
  }
}

static int sound_channel_apply_end_locked(BozSoundChannel *channel, const s3eSoundEndSampleInfo *info, int32 cb_result) {
  if (!cb_result) {
    sound_channel_stop_locked(channel, 0);
    return 0;
  }

  channel->generation = ++sound_generation_counter;
  if (info->m_NewData && info->m_NumSamples) {
    channel->samples = info->m_NewData;
    channel->num_samples = info->m_NumSamples;
    channel->orig_start = info->m_NewData;
    channel->orig_num_samples = info->m_NumSamples;
  } else {
    channel->samples = channel->orig_start;
    channel->num_samples = channel->orig_num_samples;
  }
  if (!channel->samples || !channel->num_samples) {
    sound_channel_stop_locked(channel, 0);
    return 0;
  }
  /* Marmalade represents an infinite raw repeat count as -1 in the
   * END_SAMPLE notification.  Keep that state as repeat == 0 internally;
   * zero is reserved for a callback-supplied one-shot continuation. */
  channel->repeat =
      info->m_RepsRemaining < 0 ? 0 : (info->m_RepsRemaining > 0 ? info->m_RepsRemaining : 1);
  channel->position = 0;
  channel->position_fp = 0;
  channel->status = BOZ_SOUND_CHANNEL_PLAYING;
  return 1;
}

static void sound_channel_queue_end_locked(BozSoundChannel *channel, int channel_index, int32 reps_remaining) {
  channel->end_info.m_Channel = channel_index;
  channel->end_info.m_RepsRemaining = reps_remaining;
  channel->end_info.m_NewData = NULL;
  channel->end_info.m_NumSamples = 0;
  channel->end_pending = 1;
  sound_channel_stop_locked(channel, 0);
}

static void sound_channel_loop_locked(BozSoundChannel *channel, uint64 overflow) {
  uint32 loop_from = channel->loop_from < channel->num_samples ? channel->loop_from : 0;
  channel->position_fp = ((uint64)loop_from << 16) + overflow;
  channel->position = (int)(channel->position_fp >> 16);
}

static int sound_channel_sample_locked(int channel_index, BozSoundChannel *channel, int32 *sample_out) {
  if (channel->status != BOZ_SOUND_CHANNEL_PLAYING || !channel->samples || !channel->num_samples) {
    return 0;
  }

  const uint64 end_fp = (uint64)channel->num_samples << 16;
  while (channel->position_fp >= end_fp) {
    uint64 overflow = channel->position_fp - end_fp;

    if (channel->repeat == 0 && channel->callbacks[S3E_CHANNEL_END_SAMPLE]) {
      sound_channel_queue_end_locked(channel, channel_index, -1);
      return 0;
    }

    if (channel->repeat == 0) {
      sound_channel_loop_locked(channel, overflow);
      if ((channel->position_fp >> 16) >= channel->num_samples) {
        sound_channel_stop_locked(channel, 1);
        return 0;
      }
      continue;
    }

    int32 reps_remaining = channel->repeat > 0 ? channel->repeat - 1 : 0;
    if (channel->callbacks[S3E_CHANNEL_END_SAMPLE]) {
      sound_channel_queue_end_locked(channel, channel_index, reps_remaining);
      return 0;
    }

    if (reps_remaining > 0) {
      channel->repeat = reps_remaining;
      sound_channel_loop_locked(channel, overflow);
    } else {
      sound_channel_stop_locked(channel, 1);
      return 0;
    }

    if ((channel->position_fp >> 16) >= channel->num_samples) {
      sound_channel_stop_locked(channel, 1);
      return 0;
    }
  }

  uint32 sample_index = (uint32)(channel->position_fp >> 16);
  *sample_out = channel->samples[sample_index];

  uint64 step = ((uint64)channel_rate(channel) << 16) / BOZ_AUDIO_OUTPUT_FREQ;
  channel->position_fp += step ?: 1;
  channel->position = (int)(channel->position_fp >> 16);
  return 1;
}

static int sound_handle_generated_audio_end(int channel_index, s3eCallback callback, int stereo) {
  s3eCallback end_fn = NULL;
  void *end_user_data = NULL;
  s3eCallback stop_fn = NULL;
  void *stop_user_data = NULL;
  s3eSoundEndSampleInfo info;
  uint32 generation = 0;
  int should_stop = 0;

  pthread_mutex_lock(&sound_mutex);
  BozSoundChannel *channel = &sound_channels[channel_index];
  s3eSoundChannelCallback callback_id = stereo ? S3E_CHANNEL_GEN_AUDIO_STEREO : S3E_CHANNEL_GEN_AUDIO;
  if (channel->status != BOZ_SOUND_CHANNEL_PLAYING || channel->callbacks[callback_id] != callback) {
    pthread_mutex_unlock(&sound_mutex);
    return 0;
  }

  int32 reps_remaining = channel->repeat == 0 ? -1 : channel->repeat - 1;
  if (channel->callbacks[S3E_CHANNEL_END_SAMPLE]) {
    memset(&info, 0, sizeof(info));
    info.m_Channel = channel_index;
    info.m_RepsRemaining = reps_remaining;
    end_fn = channel->callbacks[S3E_CHANNEL_END_SAMPLE];
    end_user_data = channel->callback_user_data[S3E_CHANNEL_END_SAMPLE];
    int end_claimed = sound_callback_claim_locked(channel, S3E_CHANNEL_END_SAMPLE, end_fn, end_user_data);
    if (!end_claimed || channel->status != BOZ_SOUND_CHANNEL_PLAYING || channel->callbacks[callback_id] != callback) {
      if (end_claimed) {
        sound_callback_end_locked(channel, S3E_CHANNEL_END_SAMPLE);
      }
      pthread_mutex_unlock(&sound_mutex);
      return 0;
    }
    stop_fn = channel->callbacks[S3E_CHANNEL_STOP_AUDIO];
    stop_user_data = channel->callback_user_data[S3E_CHANNEL_STOP_AUDIO];
    generation = channel->generation;
  } else if (channel->repeat == 0 || reps_remaining > 0) {
    channel->repeat = channel->repeat == 0 ? 0 : reps_remaining;
    channel->position = 0;
    channel->position_fp = 0;
    channel->generation = ++sound_generation_counter;
    pthread_mutex_unlock(&sound_mutex);
    return 1;
  } else {
    sound_channel_stop_locked(channel, 0);
    stop_fn = channel->callbacks[S3E_CHANNEL_STOP_AUDIO];
    stop_user_data = channel->callback_user_data[S3E_CHANNEL_STOP_AUDIO];
    should_stop = 1;
  }
  pthread_mutex_unlock(&sound_mutex);

  if (end_fn) {
    int32 cb_result = end_fn(&info, end_user_data);
    int resumed = 0;

    pthread_mutex_lock(&sound_mutex);
    channel = &sound_channels[channel_index];
    if (channel->generation == generation && channel->callbacks[callback_id] == callback && channel->callbacks[S3E_CHANNEL_END_SAMPLE] == end_fn) {
      resumed = sound_channel_apply_end_locked(channel, &info, cb_result);
      if (!resumed) {
        should_stop = 1;
      }
    }
    sound_callback_end_locked(channel, S3E_CHANNEL_END_SAMPLE);
    pthread_mutex_unlock(&sound_mutex);

    if (should_stop && stop_fn) {
      s3eSoundEndSampleInfo stop_info;
      memset(&stop_info, 0, sizeof(stop_info));
      stop_info.m_Channel = channel_index;
      sound_invoke_callback_if_registered(channel_index, S3E_CHANNEL_STOP_AUDIO, stop_fn, stop_user_data, &stop_info);
    }
    return resumed;
  }

  if (should_stop && stop_fn) {
    s3eSoundEndSampleInfo stop_info;
    memset(&stop_info, 0, sizeof(stop_info));
    stop_info.m_Channel = channel_index;
    sound_invoke_callback_if_registered(channel_index, S3E_CHANNEL_STOP_AUDIO, stop_fn, stop_user_data, &stop_info);
  }
  return 0;
}

static int sound_mix_generated_audio_channel(int channel_index, float *mix, int frame_count) {
  int mixed_any = 0;
  int filled = 0;

  while (filled < frame_count) {
    s3eCallback callback = NULL;
    void *user_data = NULL;
    int stereo = 0;
    const int16 *orig_start = NULL;
    uint32 orig_num_samples = 0;
    uint32 orig_repeat = 0;
    uint32 generation = 0;
    s3eSoundChannelCallback callback_id = S3E_CHANNEL_GEN_AUDIO;

    pthread_mutex_lock(&sound_mutex);
    BozSoundChannel *channel = &sound_channels[channel_index];
    if (channel->status == BOZ_SOUND_CHANNEL_PLAYING) {
      callback = channel->callbacks[S3E_CHANNEL_GEN_AUDIO_STEREO];
      if (callback) {
        callback_id = S3E_CHANNEL_GEN_AUDIO_STEREO;
        user_data = channel->callback_user_data[S3E_CHANNEL_GEN_AUDIO_STEREO];
        stereo = 1;
      } else {
        callback = channel->callbacks[S3E_CHANNEL_GEN_AUDIO];
        if (callback) {
          user_data = channel->callback_user_data[S3E_CHANNEL_GEN_AUDIO];
        }
      }
      orig_start = channel->orig_start;
      orig_num_samples = channel->orig_num_samples;
      orig_repeat = channel->orig_repeat;
      if (callback) {
        int callback_claimed = sound_callback_claim_locked(channel, callback_id, callback, user_data);
        if (callback_claimed && channel->status == BOZ_SOUND_CHANNEL_PLAYING) {
          generation = channel->generation;
        } else {
          if (callback_claimed) {
            sound_callback_end_locked(channel, callback_id);
          }
          callback = NULL;
        }
      }
    }
    pthread_mutex_unlock(&sound_mutex);

    if (!callback) {
      break;
    }

    int want = frame_count - filled;
    if (want > BOZ_SOUND_GEN_CHUNK_SAMPLES) {
      want = BOZ_SOUND_GEN_CHUNK_SAMPLES;
    }
    int16 generated[BOZ_SOUND_GEN_CHUNK_SAMPLES * 2];
    int target_samples = stereo ? want * 2 : want;
    memset(generated, 0, (size_t)target_samples * sizeof(generated[0]));

    s3eSoundGenAudioInfo info;
    memset(&info, 0, sizeof(info));
    info.m_Channel = channel_index;
    info.m_Target = generated;
    info.m_NumSamples = (uint32)want;
    info.m_Mix = 0;
    info.m_OrigStart = (int16 *)orig_start;
    info.m_OrigNumSamples = orig_num_samples;
    info.m_OrigRepeat = orig_repeat;
    info.m_EndSample = S3E_FALSE;
    info.m_Stereo = stereo ? S3E_TRUE : S3E_FALSE;

    int32 produced = callback(&info, user_data);
    if (produced < 0) {
      produced = 0;
    }
    if (produced > want) {
      produced = want;
    }

    pthread_mutex_lock(&sound_mutex);
    channel = &sound_channels[channel_index];
    int callback_is_current = channel->generation == generation && channel->status == BOZ_SOUND_CHANNEL_PLAYING && channel->callbacks[callback_id] == callback &&
                              channel->callback_user_data[callback_id] == user_data;

    if (callback_is_current) {
      for (int i = 0; i < produced; i++) {
        if (stereo) {
          sound_mix_pair(mix, filled + i, generated[i * 2], generated[i * 2 + 1], sound_volume, 0x100);
        } else {
          sound_mix_pair(mix, filled + i, generated[i], generated[i], sound_volume, 0x100);
        }
      }
    }
    sound_callback_end_locked(channel, callback_id);
    pthread_mutex_unlock(&sound_mutex);

    if (!callback_is_current) {
      break;
    }
    filled += produced;
    mixed_any |= produced != 0;

    /* A generator may consume its final source sample while exactly filling
     * the requested target.  Its next callback then legally returns zero and
     * sets m_EndSample.  END_SAMPLE must be processed before the zero-output
     * early exit or the generator state resets and the sound starts again. */
    if (info.m_EndSample) {
      if (!sound_handle_generated_audio_end(channel_index, callback, stereo)) {
        break;
      }
      /* A callback can continue with replacement data, but do not spin in the
       * mixer if that replacement also produces no samples this cycle. */
      if (!produced) {
        break;
      }
      continue;
    }
    if (!produced || produced < want) {
      break;
    }
  }

  return mixed_any;
}

static void audio_mix_stream(float *mix, int frame_count) {
  pthread_mutex_lock(&audio_mutex);
  if (audio_status != S3E_AUDIO_PLAYING || !audio_stream_started || audio_rate <= 0) {
    pthread_mutex_unlock(&audio_mutex);
    return;
  }

  uint64 step = (((uint64)audio_rate << 16) + (BOZ_AUDIO_OUTPUT_FREQ / 2)) / BOZ_AUDIO_OUTPUT_FREQ;
  if (!step) {
    step = 1;
  }

  for (int i = 0; i < frame_count; i++) {
    if (!audio_ring_count) {
      if (audio_stream_final_eof) {
        if (audio_duration_frames) {
          audio_position_fp = audio_duration_frames << 16;
        }
        audio_stream_started = 0;
        audio_status = S3E_AUDIO_STOPPED;
        audio_stop_pending = 1;
      }
      break;
    }

    uint64 phase_total = (uint64)audio_resample_phase + step;
    uint32 advance = (uint32)(phase_total >> 16);
    uint32 required = advance + 1;
    if (required < 2) {
      required = 2;
    }
    if (audio_ring_count < required && !audio_stream_final_eof) {
      break;
    }

    uint32 next_offset = audio_ring_count > 1 ? 1 : 0;
    uint32 frac = audio_resample_phase;
    int32 left_sample = audio_lerp_sample((int16)audio_ring_sample_at_locked(0, 0), (int16)audio_ring_sample_at_locked(next_offset, 0), frac);
    int32 right_sample = audio_lerp_sample((int16)audio_ring_sample_at_locked(0, 1), (int16)audio_ring_sample_at_locked(next_offset, 1), frac);
    sound_mix_pair(mix, i, left_sample, right_sample, audio_volume, BOZ_AUDIO_OUTPUT_VOLUME);

    if (advance > audio_ring_count) {
      advance = audio_ring_count;
    }
    audio_ring_read = (audio_ring_read + advance) % BOZ_AUDIO_RING_FRAMES;
    audio_ring_count -= advance;
    audio_resample_phase = (uint32)(phase_total & 0xffffu);
    audio_position_fp += step;
    if (audio_duration_frames) {
      uint64 end_fp = audio_duration_frames << 16;
      while (audio_position_fp >= end_fp && (!audio_stream_final_eof || audio_ring_count != 0)) {
        audio_position_fp -= end_fp;
      }
    }
  }

  pthread_cond_broadcast(&audio_cond);
  pthread_mutex_unlock(&audio_mutex);
}

static void *sound_thread_main(void *arg) {
  (void)arg;
  float mix[BOZ_AUDIO_FRAME_SAMPLES * 2];
  int16 output[BOZ_AUDIO_FRAME_SAMPLES * 2];

  while (sound_thread_running) {
    memset(mix, 0, sizeof(mix));

    for (int channel_index = 0; channel_index < BOZ_SOUND_CHANNELS; channel_index++) {
      sound_mix_generated_audio_channel(channel_index, mix, BOZ_AUDIO_FRAME_SAMPLES);
    }

    pthread_mutex_lock(&sound_mutex);
    for (int i = 0; i < BOZ_AUDIO_FRAME_SAMPLES; i++) {
      for (int channel_index = 0; channel_index < BOZ_SOUND_CHANNELS; channel_index++) {
        BozSoundChannel *channel = &sound_channels[channel_index];
        if (channel->callbacks[S3E_CHANNEL_GEN_AUDIO] || channel->callbacks[S3E_CHANNEL_GEN_AUDIO_STEREO]) {
          continue;
        }

        int32 sample = 0;
        if (!sound_channel_sample_locked(channel_index, channel, &sample)) {
          continue;
        }

        int volume = channel->volume;
        sound_mix_pair(mix, i, sample, sample, volume, sound_volume);
      }
    }
    pthread_mutex_unlock(&sound_mutex);

    audio_mix_stream(mix, BOZ_AUDIO_FRAME_SAMPLES);
    sound_finalize_mix_buffer(mix, output, BOZ_AUDIO_FRAME_SAMPLES);

    if (sound_port >= 0) {
      sceAudioOutOutput(sound_port, output);
    } else {
      sceKernelDelayThread(10000);
    }
  }

  return NULL;
}

static void sound_init(void) {
  if (sound_thread_started) {
    return;
  }

  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  pthread_mutex_unlock(&sound_mutex);

  sound_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, BOZ_AUDIO_FRAME_SAMPLES, BOZ_AUDIO_OUTPUT_FREQ, SCE_AUDIO_OUT_MODE_STEREO);
  if (sound_port < 0) {
    return;
  }
  (void)sceAudioOutSetAlcMode(SCE_AUDIO_ALC_OFF);

  sound_thread_running = 1;
  if (pthread_create(&sound_thread, NULL, sound_thread_main, NULL) != 0) {
    sound_thread_running = 0;
    sceAudioOutReleasePort(sound_port);
    sound_port = -1;
    return;
  }

  sound_thread_started = 1;
}

static void sound_shutdown(void) {
  if (sound_thread_started) {
    sound_thread_running = 0;
    pthread_join(sound_thread, NULL);
    sound_thread_started = 0;
  }

  if (sound_port >= 0) {
    sceAudioOutReleasePort(sound_port);
    sound_port = -1;
  }
}

static void sound_record_set_error_locked(BozSoundRecordError error) {
  sound_record.error = error;
  sound_record.error_string = error;
}

static BozSoundRecordError sound_record_translate_sce_error(int error) {
  switch ((uint32)error) {
  case SCE_AUDIO_IN_ERROR_INVALID_PORT:
  case SCE_AUDIO_IN_ERROR_INVALID_SIZE:
  case SCE_AUDIO_IN_ERROR_INVALID_SAMPLE_FREQ:
  case SCE_AUDIO_IN_ERROR_INVALID_PORT_TYPE:
  case SCE_AUDIO_IN_ERROR_INVALID_POINTER:
  case SCE_AUDIO_IN_ERROR_INVALID_PARAMETER:
    return BOZ_SOUND_RECORD_ERR_PARAM;
  case SCE_AUDIO_IN_ERROR_PORT_FULL:
    return BOZ_SOUND_RECORD_ERR_UNAVAIL;
  case SCE_AUDIO_IN_ERROR_NOT_OPENED:
  case SCE_AUDIO_IN_ERROR_BUSY:
    return BOZ_SOUND_RECORD_ERR_STATE;
  case SCE_AUDIO_IN_ERROR_FATAL:
  case SCE_AUDIO_IN_ERROR_OUT_OF_MEMORY:
  default:
    return BOZ_SOUND_RECORD_ERR_DEVICE;
  }
}

static const char *sound_record_error_string(BozSoundRecordError error) {
  switch (error) {
  case BOZ_SOUND_RECORD_ERR_NONE:
    return "No error";
  case BOZ_SOUND_RECORD_ERR_PARAM:
    return "Invalid sound recording parameter";
  case BOZ_SOUND_RECORD_ERR_ALREADY_REG:
    return "Sound recording is already registered";
  case BOZ_SOUND_RECORD_ERR_UNAVAIL:
    return "Sound recording is unavailable";
  case BOZ_SOUND_RECORD_ERR_DEVICE:
    return "Sound recording device failed";
  case BOZ_SOUND_RECORD_ERR_ACCESS:
    return "Sound recording access denied";
  case BOZ_SOUND_RECORD_ERR_STATE:
    return "Sound recording device is in the wrong state";
  default:
    return "Unknown sound recording error";
  }
}

static const char *sound_record_get_error_string(void) {
  pthread_mutex_lock(&sound_record.mutex);
  BozSoundRecordError error = (BozSoundRecordError)sound_record.error_string;
  pthread_mutex_unlock(&sound_record.mutex);
  return sound_record_error_string(error);
}

static int32 sound_record_get_error(void) {
  pthread_mutex_lock(&sound_record.mutex);
  int error = sound_record.error;
  sound_record.error = BOZ_SOUND_RECORD_ERR_NONE;
  pthread_mutex_unlock(&sound_record.mutex);
  return error;
}

static int32 sound_record_get_int(int32 property) {
  pthread_mutex_lock(&sound_record.mutex);
  int32 value;
  switch (property) {
  case BOZ_SOUND_RECORD_STATUS:
    value = sound_record.status;
    break;
  case BOZ_SOUND_RECORD_VOLUME:
    value = sound_record.settings.volume;
    break;
  case BOZ_SOUND_RECORD_STEREO:
    value = sound_record.settings.stereo;
    break;
  case BOZ_SOUND_RECORD_FREQUENCY:
    value = sound_record.settings.frequency;
    break;
  case BOZ_SOUND_RECORD_INPUT_AVAILABLE:
    /* Every retail Vita has built-in microphone hardware. Adoption is a
       temporary usage right, not Marmalade's hardware-capability property. */
    value = 1;
    break;
  case BOZ_SOUND_RECORD_HINT_MILLISECONDS:
    value = sound_record.settings.hint_milliseconds;
    break;
  default:
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_PARAM);
    value = -1;
    break;
  }
  pthread_mutex_unlock(&sound_record.mutex);
  return value;
}

static s3eResult sound_record_set_int(int32 property, int32 value) {
  pthread_mutex_lock(&sound_record.mutex);
  int format_locked = sound_record.opening || sound_record.status == BOZ_SOUND_RECORD_RECORDING;
  BozSoundRecordError error =
      boz_sound_record_settings_set(&sound_record.settings, (BozSoundRecordProperty)property, value, format_locked);
  if (error != BOZ_SOUND_RECORD_ERR_NONE) {
    sound_record_set_error_locked(error);
    pthread_mutex_unlock(&sound_record.mutex);
    return S3E_RESULT_ERROR;
  }

  if (property == BOZ_SOUND_RECORD_HINT_MILLISECONDS) {
    pthread_cond_broadcast(&sound_record.cond);
  }
  pthread_mutex_unlock(&sound_record.mutex);
  return S3E_RESULT_SUCCESS;
}

static void sound_record_ring_reset_locked(void) {
  sound_record.ring_read = 0;
  sound_record.ring_write = 0;
  sound_record.ring_count = 0;
  sound_record.dropped_samples = 0;
}

static void sound_record_ring_write_locked(const int16 *samples, uint32 num_samples) {
  if (num_samples >= BOZ_SOUND_RECORD_RING_SAMPLES) {
    samples += num_samples - BOZ_SOUND_RECORD_RING_SAMPLES;
    num_samples = BOZ_SOUND_RECORD_RING_SAMPLES;
    sound_record_ring_reset_locked();
  }

  uint32 overflow =
      sound_record.ring_count + num_samples > BOZ_SOUND_RECORD_RING_SAMPLES
          ? sound_record.ring_count + num_samples - BOZ_SOUND_RECORD_RING_SAMPLES
          : 0;
  if (overflow) {
    sound_record.ring_read = (sound_record.ring_read + overflow) % BOZ_SOUND_RECORD_RING_SAMPLES;
    sound_record.ring_count -= overflow;
    sound_record.dropped_samples += overflow;
  }

  uint32 first = BOZ_SOUND_RECORD_RING_SAMPLES - sound_record.ring_write;
  if (first > num_samples) {
    first = num_samples;
  }
  memcpy(&sound_record.ring[sound_record.ring_write], samples, (size_t)first * sizeof(*samples));
  if (first < num_samples) {
    memcpy(sound_record.ring, samples + first, (size_t)(num_samples - first) * sizeof(*samples));
  }
  sound_record.ring_write = (sound_record.ring_write + num_samples) % BOZ_SOUND_RECORD_RING_SAMPLES;
  sound_record.ring_count += num_samples;
  pthread_cond_signal(&sound_record.cond);
}

static void sound_record_ring_read_locked(int16 *samples, uint32 num_samples) {
  uint32 first = BOZ_SOUND_RECORD_RING_SAMPLES - sound_record.ring_read;
  if (first > num_samples) {
    first = num_samples;
  }
  memcpy(samples, &sound_record.ring[sound_record.ring_read], (size_t)first * sizeof(*samples));
  if (first < num_samples) {
    memcpy(samples + first, sound_record.ring, (size_t)(num_samples - first) * sizeof(*samples));
  }
  sound_record.ring_read = (sound_record.ring_read + num_samples) % BOZ_SOUND_RECORD_RING_SAMPLES;
  sound_record.ring_count -= num_samples;
}

static int sound_record_convert_samples(int16 *output, const int16 *capture, int frequency) {
  if (frequency == 8000) {
    for (int i = 0; i < BOZ_SOUND_RECORD_CAPTURE_GRAIN / 2; i++) {
      int32 pair = (int32)capture[i * 2] + (int32)capture[i * 2 + 1];
      output[i] = (int16)(pair / 2);
    }
    return BOZ_SOUND_RECORD_CAPTURE_GRAIN / 2;
  }

  if (frequency == BOZ_SOUND_RECORD_CAPTURE_FREQ) {
    memcpy(output, capture, sizeof(int16) * BOZ_SOUND_RECORD_CAPTURE_GRAIN);
    return BOZ_SOUND_RECORD_CAPTURE_GRAIN;
  }

  const int64 one_sample = (int64)1 << 32;
  const int64 block_end = (int64)(BOZ_SOUND_RECORD_CAPTURE_GRAIN - 1) << 32;
  const int64 block_span = (int64)BOZ_SOUND_RECORD_CAPTURE_GRAIN << 32;
  const int64 step = ((int64)BOZ_SOUND_RECORD_CAPTURE_FREQ << 32) / frequency;
  int64 position = sound_record.resample_position_q32;
  int output_count = 0;

  while (position < block_end && output_count < BOZ_SOUND_RECORD_MAX_CONVERTED_GRAIN) {
    int32 first_sample;
    int32 second_sample;
    uint32 fraction;
    if (position < 0) {
      first_sample = sound_record.resample_has_previous ? sound_record.resample_previous : capture[0];
      second_sample = capture[0];
      fraction = (uint32)(position + one_sample);
    } else {
      int index = (int)(position >> 32);
      first_sample = capture[index];
      second_sample = capture[index + 1];
      fraction = (uint32)position;
    }
    int64 interpolated =
        (int64)first_sample + ((int64)(second_sample - first_sample) * fraction) / ((int64)UINT32_MAX + 1);
    output[output_count++] = (int16)interpolated;
    position += step;
  }

  sound_record.resample_position_q32 = position - block_span;
  sound_record.resample_previous = capture[BOZ_SOUND_RECORD_CAPTURE_GRAIN - 1];
  sound_record.resample_has_previous = 1;
  return output_count;
}

static void sound_record_fail_input_locked(int input_result) {
  BozSoundRecordError error = sound_record_translate_sce_error(input_result);
  sound_record_set_error_locked(error);
  sound_record.pending_callback_error = error;
  sound_record.status = error == BOZ_SOUND_RECORD_ERR_UNAVAIL ? BOZ_SOUND_RECORD_STOPPED : BOZ_SOUND_RECORD_FAILED;
  sound_record.stop_requested = 1;
  pthread_cond_broadcast(&sound_record.cond);
}

static void *sound_record_capture_thread_main(void *arg) {
  (void)arg;
  int16 capture[BOZ_SOUND_RECORD_CAPTURE_GRAIN];
  int16 converted[BOZ_SOUND_RECORD_MAX_CONVERTED_GRAIN];

  for (;;) {
    pthread_mutex_lock(&sound_record.mutex);
    int should_stop = sound_record.stop_requested || sound_record.status != BOZ_SOUND_RECORD_RECORDING;
    int port = sound_record.port;
    int frequency = sound_record.settings.frequency;
    pthread_mutex_unlock(&sound_record.mutex);
    if (should_stop || port < 0) {
      break;
    }

    int input_result = sceAudioInInput(port, capture);
    if (input_result < 0) {
      pthread_mutex_lock(&sound_record.mutex);
      if (!sound_record.stop_requested && sound_record.status == BOZ_SOUND_RECORD_RECORDING) {
        sound_record_fail_input_locked(input_result);
      }
      pthread_mutex_unlock(&sound_record.mutex);
      break;
    }

    int converted_count = sound_record_convert_samples(converted, capture, frequency);

    /*
     * Match the Android Marmalade runtime used by BOZ: property 1 is stored
     * as the record-volume setting, but SoundRecord's Java/JNI capture path
     * dispatches PCM with platformAppliesVolume=false. Consequently BOZ's
     * SetInt(VOLUME, 128) must not attenuate the microphone stream by 50%.
     */

    pthread_mutex_lock(&sound_record.mutex);
    if (!sound_record.stop_requested && sound_record.status == BOZ_SOUND_RECORD_RECORDING) {
      sound_record_ring_write_locked(converted, (uint32)converted_count);
    }
    pthread_mutex_unlock(&sound_record.mutex);
  }

  pthread_mutex_lock(&sound_record.mutex);
  int port = sound_record.port;
  sound_record.port = -1;
  pthread_cond_broadcast(&sound_record.cond);
  pthread_mutex_unlock(&sound_record.mutex);
  if (port >= 0) {
    (void)sceAudioInReleasePort(port);
  }
  return NULL;
}

static void *sound_record_dispatch_thread_main(void *arg) {
  (void)arg;

  for (;;) {
    pthread_mutex_lock(&sound_record.mutex);
    s3eCallback callback = NULL;
    void *user_data = NULL;
    BozSoundRecordError callback_error = BOZ_SOUND_RECORD_ERR_NONE;
    int callback_samples = 0;
    int stereo = 0;

    for (;;) {
      if (sound_record.pending_callback_error != BOZ_SOUND_RECORD_ERR_NONE) {
        callback_error = (BozSoundRecordError)sound_record.pending_callback_error;
        sound_record.pending_callback_error = BOZ_SOUND_RECORD_ERR_NONE;
        callback = sound_record.callback;
        user_data = sound_record.user_data;
        break;
      }

      int target_samples = boz_sound_record_callback_samples(&sound_record.settings);
      if (!sound_record.stop_requested && sound_record.status == BOZ_SOUND_RECORD_RECORDING &&
          sound_record.ring_count >= (uint32)target_samples) {
        callback_samples = target_samples;
        sound_record_ring_read_locked(sound_record.callback_samples, (uint32)callback_samples);
        callback = sound_record.callback;
        user_data = sound_record.user_data;
        stereo = sound_record.settings.stereo;
        break;
      }

      if (sound_record.stop_requested || sound_record.status != BOZ_SOUND_RECORD_RECORDING) {
        pthread_mutex_unlock(&sound_record.mutex);
        return NULL;
      }
      pthread_cond_wait(&sound_record.cond, &sound_record.mutex);
    }
    pthread_mutex_unlock(&sound_record.mutex);

    if (!callback) {
      continue;
    }

    if (callback_error != BOZ_SOUND_RECORD_ERR_NONE) {
      BozSoundRecordData info = {
          .m_Data = NULL,
          .m_NumSamples = 0,
          .m_Error = callback_error,
      };
      callback(&info, user_data);
      continue;
    }

    if (stereo) {
      for (int i = callback_samples - 1; i >= 0; i--) {
        int16 sample = sound_record.callback_samples[i];
        sound_record.callback_samples[i * 2] = sample;
        sound_record.callback_samples[i * 2 + 1] = sample;
      }
    }

    BozSoundRecordData info = {
        .m_Data = sound_record.callback_samples,
        .m_NumSamples = callback_samples,
        .m_Error = BOZ_SOUND_RECORD_ERR_NONE,
    };
    callback(&info, user_data);
  }
}

static int sound_record_reap_stopped_threads(void) {
  pthread_mutex_lock(&sound_record.mutex);
  if (sound_record.opening || sound_record.status == BOZ_SOUND_RECORD_RECORDING) {
    pthread_mutex_unlock(&sound_record.mutex);
    return 0;
  }

  int capture_started = sound_record.capture_thread_started;
  int dispatch_started = sound_record.dispatch_thread_started;
  pthread_t capture_thread = sound_record.capture_thread;
  pthread_t dispatch_thread = sound_record.dispatch_thread;
  if ((!capture_started && !dispatch_started) ||
      (capture_started && pthread_equal(capture_thread, pthread_self())) ||
      (dispatch_started && pthread_equal(dispatch_thread, pthread_self()))) {
    pthread_mutex_unlock(&sound_record.mutex);
    return !capture_started && !dispatch_started;
  }
  pthread_mutex_unlock(&sound_record.mutex);

  int capture_join_result = capture_started ? pthread_join(capture_thread, NULL) : 0;
  int dispatch_join_result = dispatch_started ? pthread_join(dispatch_thread, NULL) : 0;

  pthread_mutex_lock(&sound_record.mutex);
  if (capture_started && capture_join_result == 0) {
    sound_record.capture_thread_started = 0;
    memset(&sound_record.capture_thread, 0, sizeof(sound_record.capture_thread));
  }
  if (dispatch_started && dispatch_join_result == 0) {
    sound_record.dispatch_thread_started = 0;
    memset(&sound_record.dispatch_thread, 0, sizeof(sound_record.dispatch_thread));
  }
  if (capture_join_result == 0 && dispatch_join_result == 0) {
    sound_record.stop_requested = 0;
    sound_record.callback = NULL;
    sound_record.user_data = NULL;
    sound_record_ring_reset_locked();
  } else {
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_DEVICE);
  }
  pthread_mutex_unlock(&sound_record.mutex);
  return capture_join_result == 0 && dispatch_join_result == 0;
}

static s3eResult sound_record_register(s3eCallback callback, void *user_data) {
  if (!callback) {
    pthread_mutex_lock(&sound_record.mutex);
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_PARAM);
    pthread_mutex_unlock(&sound_record.mutex);
    return S3E_RESULT_ERROR;
  }
  if (!sound_record_reap_stopped_threads()) {
    pthread_mutex_lock(&sound_record.mutex);
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_ALREADY_REG);
    pthread_mutex_unlock(&sound_record.mutex);
    return S3E_RESULT_ERROR;
  }

  pthread_mutex_lock(&sound_record.mutex);
  if (sound_record.opening || sound_record.capture_thread_started || sound_record.dispatch_thread_started) {
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_ALREADY_REG);
    pthread_mutex_unlock(&sound_record.mutex);
    return S3E_RESULT_ERROR;
  }

  sound_record.opening = 1;
  sound_record.stop_requested = 0;
  sound_record.callback = callback;
  sound_record.user_data = user_data;
  sound_record.pending_callback_error = BOZ_SOUND_RECORD_ERR_NONE;
  sound_record.resample_position_q32 = 0;
  sound_record.resample_previous = 0;
  sound_record.resample_has_previous = 0;
  sound_record_ring_reset_locked();
  pthread_mutex_unlock(&sound_record.mutex);

  int port = sceAudioInOpenPort(SCE_AUDIO_IN_PORT_TYPE_VOICE, BOZ_SOUND_RECORD_CAPTURE_GRAIN,
                                BOZ_SOUND_RECORD_CAPTURE_FREQ, SCE_AUDIO_IN_PARAM_FORMAT_S16_MONO);
  if (port < 0) {
    pthread_mutex_lock(&sound_record.mutex);
    sound_record.opening = 0;
    sound_record.callback = NULL;
    sound_record.user_data = NULL;
    sound_record.status = BOZ_SOUND_RECORD_STOPPED;
    sound_record_set_error_locked(sound_record_translate_sce_error(port));
    pthread_mutex_unlock(&sound_record.mutex);
    return S3E_RESULT_ERROR;
  }

  pthread_mutex_lock(&sound_record.mutex);
  sound_record.port = port;
  sound_record.status = BOZ_SOUND_RECORD_RECORDING;
  int dispatch_create_result =
      pthread_create(&sound_record.dispatch_thread, NULL, sound_record_dispatch_thread_main, NULL);
  if (dispatch_create_result != 0) {
    sound_record.port = -1;
    sound_record.opening = 0;
    sound_record.status = BOZ_SOUND_RECORD_STOPPED;
    sound_record.callback = NULL;
    sound_record.user_data = NULL;
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_DEVICE);
    pthread_mutex_unlock(&sound_record.mutex);
    sceAudioInReleasePort(port);
    return S3E_RESULT_ERROR;
  }
  sound_record.dispatch_thread_started = 1;

  int capture_create_result =
      pthread_create(&sound_record.capture_thread, NULL, sound_record_capture_thread_main, NULL);
  if (capture_create_result != 0) {
    pthread_t dispatch_thread = sound_record.dispatch_thread;
    sound_record.port = -1;
    sound_record.opening = 0;
    sound_record.stop_requested = 1;
    sound_record.status = BOZ_SOUND_RECORD_STOPPED;
    sound_record.callback = NULL;
    sound_record.user_data = NULL;
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_DEVICE);
    pthread_cond_broadcast(&sound_record.cond);
    pthread_mutex_unlock(&sound_record.mutex);
    sceAudioInReleasePort(port);
    pthread_join(dispatch_thread, NULL);
    pthread_mutex_lock(&sound_record.mutex);
    sound_record.dispatch_thread_started = 0;
    memset(&sound_record.dispatch_thread, 0, sizeof(sound_record.dispatch_thread));
    sound_record.stop_requested = 0;
    pthread_mutex_unlock(&sound_record.mutex);
    return S3E_RESULT_ERROR;
  }
  sound_record.capture_thread_started = 1;
  sound_record.opening = 0;
  pthread_mutex_unlock(&sound_record.mutex);

  return S3E_RESULT_SUCCESS;
}

static s3eResult sound_record_unregister(void) {
  pthread_mutex_lock(&sound_record.mutex);
  if (sound_record.opening) {
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_STATE);
    pthread_mutex_unlock(&sound_record.mutex);
    return S3E_RESULT_ERROR;
  }
  if (!sound_record.capture_thread_started && !sound_record.dispatch_thread_started) {
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_STATE);
    pthread_mutex_unlock(&sound_record.mutex);
    return S3E_RESULT_ERROR;
  }

  int capture_started = sound_record.capture_thread_started;
  int dispatch_started = sound_record.dispatch_thread_started;
  pthread_t capture_thread = sound_record.capture_thread;
  pthread_t dispatch_thread = sound_record.dispatch_thread;
  int capture_is_self = capture_started && pthread_equal(capture_thread, pthread_self());
  int dispatch_is_self = dispatch_started && pthread_equal(dispatch_thread, pthread_self());
  sound_record.stop_requested = 1;
  sound_record.status = BOZ_SOUND_RECORD_STOPPED;
  sound_record.pending_callback_error = BOZ_SOUND_RECORD_ERR_NONE;
  sound_record.callback = NULL;
  sound_record.user_data = NULL;
  sound_record.ring_count = 0;
  pthread_cond_broadcast(&sound_record.cond);
  pthread_mutex_unlock(&sound_record.mutex);

  int capture_join_result = capture_started && !capture_is_self ? pthread_join(capture_thread, NULL) : 0;
  int dispatch_join_result = dispatch_started && !dispatch_is_self ? pthread_join(dispatch_thread, NULL) : 0;

  pthread_mutex_lock(&sound_record.mutex);
  if (capture_started && !capture_is_self && capture_join_result == 0) {
    sound_record.capture_thread_started = 0;
    memset(&sound_record.capture_thread, 0, sizeof(sound_record.capture_thread));
  }
  if (dispatch_started && !dispatch_is_self && dispatch_join_result == 0) {
    sound_record.dispatch_thread_started = 0;
    memset(&sound_record.dispatch_thread, 0, sizeof(sound_record.dispatch_thread));
  }
  if (!sound_record.capture_thread_started && !sound_record.dispatch_thread_started) {
    sound_record.stop_requested = 0;
    sound_record_ring_reset_locked();
  }
  if (capture_join_result != 0 || dispatch_join_result != 0) {
    sound_record_set_error_locked(BOZ_SOUND_RECORD_ERR_DEVICE);
  }
  pthread_mutex_unlock(&sound_record.mutex);
  return capture_join_result == 0 && dispatch_join_result == 0 ? S3E_RESULT_SUCCESS : S3E_RESULT_ERROR;
}

static void sound_record_init(void) {
  sound_record_reap_stopped_threads();
  pthread_mutex_lock(&sound_record.mutex);
  boz_sound_record_settings_init(&sound_record.settings);
  sound_record.status = BOZ_SOUND_RECORD_STOPPED;
  sound_record.opening = 0;
  sound_record.stop_requested = 0;
  sound_record.port = -1;
  sound_record.callback = NULL;
  sound_record.user_data = NULL;
  sound_record.pending_callback_error = BOZ_SOUND_RECORD_ERR_NONE;
  sound_record.error = BOZ_SOUND_RECORD_ERR_NONE;
  sound_record.error_string = BOZ_SOUND_RECORD_ERR_NONE;
  sound_record_ring_reset_locked();
  pthread_mutex_unlock(&sound_record.mutex);
}

static void sound_record_shutdown(void) {
  pthread_mutex_lock(&sound_record.mutex);
  int started = sound_record.capture_thread_started || sound_record.dispatch_thread_started;
  pthread_mutex_unlock(&sound_record.mutex);
  if (started) {
    sound_record_unregister();
  }
}

static void pump_sound_callbacks(void) {
  struct {
    int channel_index;
    s3eCallback fn;
    void *user_data;
    s3eCallback stop_fn;
    void *stop_user_data;
    s3eSoundEndSampleInfo info;
    uint32 generation;
    int is_end;
  } pending[BOZ_SOUND_CHANNELS];
  int pending_count = 0;

  pthread_mutex_lock(&sound_mutex);
  for (int i = 0; i < BOZ_SOUND_CHANNELS; i++) {
    BozSoundChannel *channel = &sound_channels[i];
    if (channel->end_pending) {
      channel->end_pending = 0;
      if (channel->callbacks[S3E_CHANNEL_END_SAMPLE]) {
        pending[pending_count].channel_index = i;
        pending[pending_count].fn = channel->callbacks[S3E_CHANNEL_END_SAMPLE];
        pending[pending_count].user_data = channel->callback_user_data[S3E_CHANNEL_END_SAMPLE];
        pending[pending_count].stop_fn = channel->callbacks[S3E_CHANNEL_STOP_AUDIO];
        pending[pending_count].stop_user_data = channel->callback_user_data[S3E_CHANNEL_STOP_AUDIO];
        pending[pending_count].info = channel->end_info;
        pending[pending_count].generation = channel->generation;
        pending[pending_count].is_end = 1;
        pending_count++;
        continue;
      }
      channel->stop_pending = 1;
    }
    if (channel->stop_pending) {
      channel->stop_pending = 0;
      if (channel->callbacks[S3E_CHANNEL_STOP_AUDIO]) {
        pending[pending_count].channel_index = i;
        pending[pending_count].fn = channel->callbacks[S3E_CHANNEL_STOP_AUDIO];
        pending[pending_count].user_data = channel->callback_user_data[S3E_CHANNEL_STOP_AUDIO];
        pending[pending_count].stop_fn = NULL;
        pending[pending_count].stop_user_data = NULL;
        memset(&pending[pending_count].info, 0, sizeof(pending[pending_count].info));
        pending[pending_count].info.m_Channel = i;
        pending[pending_count].generation = channel->generation;
        pending[pending_count].is_end = 0;
        pending_count++;
      }
    }
  }
  pthread_mutex_unlock(&sound_mutex);

  for (int i = 0; i < pending_count; i++) {
    int resume = 0;
    if (pending[i].is_end) {
      int handled_current = 0;
      pthread_mutex_lock(&sound_mutex);
      BozSoundChannel *channel = &sound_channels[pending[i].channel_index];
      int claimed = channel->generation == pending[i].generation &&
                    sound_callback_claim_locked(channel, S3E_CHANNEL_END_SAMPLE, pending[i].fn, pending[i].user_data);
      pthread_mutex_unlock(&sound_mutex);
      if (!claimed) {
        continue;
      }

      int32 cb_result = pending[i].fn(&pending[i].info, pending[i].user_data);
      pthread_mutex_lock(&sound_mutex);
      channel = &sound_channels[pending[i].channel_index];
      if (channel->generation == pending[i].generation && channel->callbacks[S3E_CHANNEL_END_SAMPLE] == pending[i].fn &&
          channel->callback_user_data[S3E_CHANNEL_END_SAMPLE] == pending[i].user_data) {
        handled_current = 1;
        resume = sound_channel_apply_end_locked(channel, &pending[i].info, cb_result);
      }
      sound_callback_end_locked(channel, S3E_CHANNEL_END_SAMPLE);
      pthread_mutex_unlock(&sound_mutex);
      if (!resume && handled_current && pending[i].stop_fn) {
        s3eSoundEndSampleInfo stop_info;
        memset(&stop_info, 0, sizeof(stop_info));
        stop_info.m_Channel = pending[i].channel_index;
        sound_invoke_callback_if_registered(pending[i].channel_index, S3E_CHANNEL_STOP_AUDIO, pending[i].stop_fn, pending[i].stop_user_data, &stop_info);
      }
    } else {
      pthread_mutex_lock(&sound_mutex);
      BozSoundChannel *channel = &sound_channels[pending[i].channel_index];
      int claimed = channel->generation == pending[i].generation &&
                    sound_callback_claim_locked(channel, S3E_CHANNEL_STOP_AUDIO, pending[i].fn, pending[i].user_data);
      pthread_mutex_unlock(&sound_mutex);
      if (!claimed) {
        continue;
      }
      pending[i].fn(&pending[i].info, pending[i].user_data);
      pthread_mutex_lock(&sound_mutex);
      sound_callback_end_locked(&sound_channels[pending[i].channel_index], S3E_CHANNEL_STOP_AUDIO);
      pthread_mutex_unlock(&sound_mutex);
    }
  }
}

static sf_count_t audio_sndfile_memory_get_filelen(void *user_data) {
  BozAudioMemory *memory = (BozAudioMemory *)user_data;
  return memory ? memory->size : 0;
}

static sf_count_t audio_sndfile_memory_seek(sf_count_t offset, int whence, void *user_data) {
  BozAudioMemory *memory = (BozAudioMemory *)user_data;
  if (!memory) {
    return -1;
  }

  sf_count_t next = 0;
  switch (whence) {
  case SEEK_SET:
    next = offset;
    break;
  case SEEK_CUR:
    next = memory->pos + offset;
    break;
  case SEEK_END:
    next = memory->size + offset;
    break;
  default:
    return -1;
  }

  if (next < 0) {
    next = 0;
  } else if (next > memory->size) {
    next = memory->size;
  }
  memory->pos = next;
  return memory->pos;
}

static sf_count_t audio_sndfile_memory_read(void *ptr, sf_count_t count, void *user_data) {
  BozAudioMemory *memory = (BozAudioMemory *)user_data;
  if (!memory || !ptr || count <= 0) {
    return 0;
  }

  sf_count_t available = memory->size - memory->pos;
  if (count > available) {
    count = available;
  }
  if (count > 0) {
    memcpy(ptr, memory->data + memory->pos, (size_t)count);
    memory->pos += count;
  }
  return count;
}

static sf_count_t audio_sndfile_memory_write(const void *ptr, sf_count_t count, void *user_data) {
  (void)ptr;
  (void)count;
  (void)user_data;
  return 0;
}

static sf_count_t audio_sndfile_memory_tell(void *user_data) {
  BozAudioMemory *memory = (BozAudioMemory *)user_data;
  return memory ? memory->pos : 0;
}

static int audio_mpg123_ensure_ready(void) {
  static int mpg123_ready = 0;

  if (!mpg123_ready) {
    if (mpg123_init() != MPG123_OK) {
      return 0;
    }
    mpg123_ready = 1;
  }

  return 1;
}

static int audio_mpg123_force_signed16(mpg123_handle *mpg) {
  if (!mpg) {
    return 0;
  }

  const long *rates = NULL;
  size_t rate_count = 0;
  mpg123_rates(&rates, &rate_count);
  if (!rates || !rate_count || mpg123_format_none(mpg) != MPG123_OK) {
    return 0;
  }

  int configured = 0;
  for (size_t i = 0; i < rate_count; i++) {
    if (mpg123_format(mpg, rates[i], MPG123_MONO | MPG123_STEREO, MPG123_ENC_SIGNED_16) == MPG123_OK) {
      configured = 1;
    }
  }
  return configured;
}

typedef enum {
  BOZ_AUDIO_DECODER_NONE = 0,
  BOZ_AUDIO_DECODER_MPG123,
  BOZ_AUDIO_DECODER_SNDFILE,
} BozAudioDecoderKind;

typedef struct {
  BozAudioDecoderKind kind;
  mpg123_handle *mpg;
  SNDFILE *snd;
  SF_INFO sf_info;
  BozAudioMemory memory;
  int16 *sndfile_input;
  int source_channels;
  int channels;
  int rate;
  uint64 total_frames;
} BozAudioDecoder;

static void audio_stream_reset_locked(void) {
  audio_ring_read = 0;
  audio_ring_write = 0;
  audio_ring_count = 0;
  audio_resample_phase = 0;
  audio_position_fp = 0;
  audio_duration_frames = 0;
  audio_rate = BOZ_AUDIO_OUTPUT_FREQ;
  audio_stream_channels = 1;
  audio_repeat = 1;
  audio_stream_format_ready = 0;
  audio_stream_started = 0;
  audio_stream_final_eof = 0;
}

static uint32 audio_stream_next_generation_locked(void) {
  audio_stream_generation++;
  if (!audio_stream_generation) {
    audio_stream_generation++;
  }
  return audio_stream_generation;
}

static void audio_stream_discard_pending_locked(void) {
  free(audio_pending_request.buffer);
  memset(&audio_pending_request, 0, sizeof(audio_pending_request));
}

static void audio_stream_decoder_close(BozAudioDecoder *decoder) {
  if (!decoder) {
    return;
  }
  if (decoder->kind == BOZ_AUDIO_DECODER_MPG123 && decoder->mpg) {
    mpg123_close(decoder->mpg);
    mpg123_delete(decoder->mpg);
  } else if (decoder->kind == BOZ_AUDIO_DECODER_SNDFILE && decoder->snd) {
    sf_close(decoder->snd);
  }
  free(decoder->sndfile_input);
  memset(decoder, 0, sizeof(*decoder));
}

static int audio_stream_decoder_open_mpg123(BozAudioDecoder *decoder, const BozAudioRequest *request) {
  if (!decoder || !request || !audio_mpg123_ensure_ready()) {
    return 0;
  }

  int error = MPG123_OK;
  mpg123_handle *mpg = mpg123_new(NULL, &error);
  if (!mpg) {
    return 0;
  }
  if (!audio_mpg123_force_signed16(mpg)) {
    mpg123_delete(mpg);
    return 0;
  }

  int result;
  if (request->kind == BOZ_AUDIO_SOURCE_PATH) {
    result = mpg123_open(mpg, request->path);
  } else {
    result = mpg123_open_feed(mpg);
    if (result == MPG123_OK) {
      result = mpg123_feed(mpg, request->buffer, request->buffer_len);
    }
  }
  if (result != MPG123_OK) {
    mpg123_delete(mpg);
    return 0;
  }

  decoder->kind = BOZ_AUDIO_DECODER_MPG123;
  decoder->mpg = mpg;
  return 1;
}

static int audio_stream_decoder_open_sndfile(BozAudioDecoder *decoder, const BozAudioRequest *request) {
  if (!decoder || !request) {
    return 0;
  }

  memset(&decoder->sf_info, 0, sizeof(decoder->sf_info));
  if (request->kind == BOZ_AUDIO_SOURCE_PATH) {
    decoder->snd = sf_open(request->path, SFM_READ, &decoder->sf_info);
  } else {
    static SF_VIRTUAL_IO vio = {
        audio_sndfile_memory_get_filelen, audio_sndfile_memory_seek, audio_sndfile_memory_read, audio_sndfile_memory_write, audio_sndfile_memory_tell,
    };
    decoder->memory.data = request->buffer;
    decoder->memory.size = request->buffer_len;
    decoder->memory.pos = 0;
    decoder->snd = sf_open_virtual(&vio, SFM_READ, &decoder->sf_info, &decoder->memory);
  }
  if (decoder->snd) {
    decoder->kind = BOZ_AUDIO_DECODER_SNDFILE;
  }
  if (!decoder->snd || decoder->sf_info.channels <= 0 || decoder->sf_info.samplerate <= 0) {
    audio_stream_decoder_close(decoder);
    return 0;
  }

  if ((uint64)decoder->sf_info.channels > SIZE_MAX / (BOZ_AUDIO_DECODE_CHUNK_FRAMES * sizeof(int16))) {
    audio_stream_decoder_close(decoder);
    return 0;
  }
  decoder->sndfile_input = malloc((size_t)BOZ_AUDIO_DECODE_CHUNK_FRAMES * (size_t)decoder->sf_info.channels * sizeof(int16));
  if (!decoder->sndfile_input) {
    memory_error = S3E_MEMORY_ERR_NO_MEM;
    audio_stream_decoder_close(decoder);
    return 0;
  }

  decoder->source_channels = decoder->sf_info.channels;
  decoder->channels = decoder->source_channels == 1 ? 1 : 2;
  decoder->rate = decoder->sf_info.samplerate;
  decoder->total_frames = decoder->sf_info.frames > 0 ? (uint64)decoder->sf_info.frames : 0;
  return 1;
}

static int audio_stream_request_looks_mp3(const BozAudioRequest *request) {
  if (request->kind == BOZ_AUDIO_SOURCE_PATH) {
    return string_ends_with_case(request->path, ".mp3");
  }
  if (request->kind != BOZ_AUDIO_SOURCE_MEMORY || !request->buffer || request->buffer_len < 2) {
    return 0;
  }
  return (request->buffer_len >= 3 && request->buffer[0] == 'I' && request->buffer[1] == 'D' && request->buffer[2] == '3') ||
         (request->buffer[0] == 0xff && (request->buffer[1] & 0xe0) == 0xe0);
}

static int audio_stream_decoder_open(BozAudioDecoder *decoder, const BozAudioRequest *request) {
  memset(decoder, 0, sizeof(*decoder));
  if (audio_stream_request_looks_mp3(request)) {
    if (audio_stream_decoder_open_mpg123(decoder, request)) {
      return 1;
    }
    memset(decoder, 0, sizeof(*decoder));
    return audio_stream_decoder_open_sndfile(decoder, request);
  }
  if (audio_stream_decoder_open_sndfile(decoder, request)) {
    return 1;
  }
  memset(decoder, 0, sizeof(*decoder));
  return audio_stream_decoder_open_mpg123(decoder, request);
}

/* Returns decoded frames, zero at EOF, or -1 on a decoder error. */
static int audio_stream_decoder_read(BozAudioDecoder *decoder, int16 *output, uint32 output_capacity_frames) {
  if (!decoder || !output || !output_capacity_frames) {
    return -1;
  }

  if (decoder->kind == BOZ_AUDIO_DECODER_MPG123) {
    for (;;) {
      size_t bytes_done = 0;
      /* Limit by mono frame size so a format discovered by this read can never
       * return more frames than the caller's frame capacity. */
      size_t output_bytes = (size_t)output_capacity_frames * sizeof(int16);
      int result = mpg123_read(decoder->mpg, (unsigned char *)output, output_bytes, &bytes_done);
      if (result == MPG123_NEW_FORMAT || !decoder->channels) {
        long rate = 0;
        int channels = 0;
        int encoding = 0;
        if (mpg123_getformat(decoder->mpg, &rate, &channels, &encoding) != MPG123_OK || rate <= 0 || channels <= 0 || channels > 2 ||
            !(encoding & MPG123_ENC_SIGNED_16)) {
          return -1;
        }
        decoder->rate = (int)rate;
        decoder->channels = channels;
        decoder->source_channels = channels;
        off_t length = mpg123_length(decoder->mpg);
        if (length > 0) {
          decoder->total_frames = (uint64)length;
        }
      }

      if (bytes_done) {
        size_t frame_bytes = (size_t)decoder->channels * sizeof(int16);
        return frame_bytes ? (int)(bytes_done / frame_bytes) : -1;
      }
      if (result == MPG123_DONE || result == MPG123_NEED_MORE) {
        return 0;
      }
      if (result != MPG123_OK && result != MPG123_NEW_FORMAT) {
        return -1;
      }
    }
  }

  if (decoder->kind != BOZ_AUDIO_DECODER_SNDFILE || !decoder->snd || !decoder->sndfile_input) {
    return -1;
  }
  sf_count_t wanted = output_capacity_frames < BOZ_AUDIO_DECODE_CHUNK_FRAMES ? output_capacity_frames : BOZ_AUDIO_DECODE_CHUNK_FRAMES;
  sf_count_t got = sf_readf_short(decoder->snd, decoder->sndfile_input, wanted);
  if (got <= 0) {
    return sf_error(decoder->snd) == SF_ERR_NO_ERROR ? 0 : -1;
  }

  for (sf_count_t frame = 0; frame < got; frame++) {
    const int16 *source = decoder->sndfile_input + (size_t)frame * decoder->source_channels;
    int16 *destination = output + (size_t)frame * decoder->channels;
    if (decoder->channels == 1) {
      destination[0] = source[0];
    } else if (decoder->source_channels == 2) {
      destination[0] = source[0];
      destination[1] = source[1];
    } else {
      int64 left_sum = 0;
      int64 right_sum = 0;
      int left_count = 0;
      int right_count = 0;
      for (int channel = 0; channel < decoder->source_channels; channel++) {
        if (channel & 1) {
          right_sum += source[channel];
          right_count++;
        } else {
          left_sum += source[channel];
          left_count++;
        }
      }
      destination[0] = (int16)(left_sum / (left_count ?: 1));
      destination[1] = (int16)(right_sum / (right_count ?: 1));
    }
  }
  return (int)got;
}

static void audio_ring_write_locked(const int16 *samples, uint32 frames, int channels) {
  for (uint32 frame = 0; frame < frames; frame++) {
    uint32 index = (audio_ring_write + frame) % BOZ_AUDIO_RING_FRAMES;
    audio_ring[(size_t)index * 2] = samples[(size_t)frame * channels];
    audio_ring[(size_t)index * 2 + 1] = channels == 1 ? samples[(size_t)frame * channels] : samples[(size_t)frame * channels + 1];
  }
  audio_ring_write = (audio_ring_write + frames) % BOZ_AUDIO_RING_FRAMES;
  audio_ring_count += frames;
}

static void audio_stream_update_prebuffer_locked(void) {
  uint32 target = audio_rate > 0 ? (uint32)(((uint64)audio_rate * BOZ_AUDIO_PREBUFFER_MS + 999) / 1000) : BOZ_AUDIO_DECODE_CHUNK_FRAMES;
  if (target >= BOZ_AUDIO_RING_FRAMES) {
    target = BOZ_AUDIO_RING_FRAMES - 1;
  }
  if (audio_ring_count >= target || (audio_stream_final_eof && audio_ring_count != 0)) {
    audio_stream_started = 1;
  }
}

static void audio_stream_fail_locked(uint32 generation) {
  if (generation != audio_stream_generation) {
    return;
  }
  audio_ring_read = 0;
  audio_ring_write = 0;
  audio_ring_count = 0;
  audio_stream_started = 0;
  audio_stream_final_eof = 1;
  audio_status = S3E_AUDIO_FAILED;
  audio_stop_pending = 1;
}

static int audio_stream_request_current_locked(uint32 generation) {
  return audio_worker_running && generation == audio_stream_generation;
}

static void *audio_stream_worker_main(void *unused) {
  (void)unused;
  int16 decoded[BOZ_AUDIO_DECODE_CHUNK_FRAMES * 2];

  for (;;) {
    pthread_mutex_lock(&audio_mutex);
    while (audio_worker_running && audio_pending_request.kind == BOZ_AUDIO_SOURCE_NONE) {
      pthread_cond_wait(&audio_cond, &audio_mutex);
    }
    if (!audio_worker_running) {
      pthread_mutex_unlock(&audio_mutex);
      break;
    }
    BozAudioRequest request = audio_pending_request;
    memset(&audio_pending_request, 0, sizeof(audio_pending_request));
    pthread_mutex_unlock(&audio_mutex);

    uint32 repeats_remaining = request.repeat;
    int first_pass = 1;
    int request_failed = 0;

    for (;;) {
      pthread_mutex_lock(&audio_mutex);
      int still_current = audio_stream_request_current_locked(request.generation);
      pthread_mutex_unlock(&audio_mutex);
      if (!still_current) {
        break;
      }

      BozAudioDecoder decoder;
      if (!audio_stream_decoder_open(&decoder, &request)) {
        pthread_mutex_lock(&audio_mutex);
        audio_stream_fail_locked(request.generation);
        pthread_mutex_unlock(&audio_mutex);
        request_failed = 1;
        break;
      }

      uint64 pass_frames = 0;
      int decoder_eof = 0;
      while (!decoder_eof) {
        pthread_mutex_lock(&audio_mutex);
        while (audio_stream_request_current_locked(request.generation) &&
               BOZ_AUDIO_RING_FRAMES - audio_ring_count < BOZ_AUDIO_DECODE_CHUNK_FRAMES) {
          pthread_cond_wait(&audio_cond, &audio_mutex);
        }
        still_current = audio_stream_request_current_locked(request.generation);
        pthread_mutex_unlock(&audio_mutex);
        if (!still_current) {
          break;
        }

        int frames = audio_stream_decoder_read(&decoder, decoded, BOZ_AUDIO_DECODE_CHUNK_FRAMES);
        if (frames < 0) {
          pthread_mutex_lock(&audio_mutex);
          audio_stream_fail_locked(request.generation);
          pthread_mutex_unlock(&audio_mutex);
          request_failed = 1;
          break;
        }
        if (!frames) {
          decoder_eof = 1;
          break;
        }

        pthread_mutex_lock(&audio_mutex);
        if (!audio_stream_request_current_locked(request.generation)) {
          pthread_mutex_unlock(&audio_mutex);
          break;
        }
        if (decoder.rate <= 0 || decoder.channels <= 0 || decoder.channels > 2 ||
            (audio_stream_format_ready && (audio_rate != decoder.rate || audio_stream_channels != decoder.channels))) {
          audio_stream_fail_locked(request.generation);
          pthread_mutex_unlock(&audio_mutex);
          request_failed = 1;
          break;
        }
        audio_rate = decoder.rate;
        audio_stream_channels = decoder.channels;
        audio_stream_format_ready = 1;
        if (first_pass && decoder.total_frames) {
          audio_duration_frames = decoder.total_frames;
        }
        audio_ring_write_locked(decoded, (uint32)frames, decoder.channels);
        pass_frames += (uint32)frames;
        audio_stream_update_prebuffer_locked();
        pthread_mutex_unlock(&audio_mutex);
      }

      audio_stream_decoder_close(&decoder);
      if (request_failed) {
        break;
      }

      pthread_mutex_lock(&audio_mutex);
      still_current = audio_stream_request_current_locked(request.generation);
      if (still_current && first_pass && !audio_duration_frames) {
        audio_duration_frames = pass_frames;
      }
      pthread_mutex_unlock(&audio_mutex);
      if (!still_current) {
        break;
      }
      if (!pass_frames) {
        pthread_mutex_lock(&audio_mutex);
        audio_stream_fail_locked(request.generation);
        pthread_mutex_unlock(&audio_mutex);
        request_failed = 1;
        break;
      }

      first_pass = 0;
      if (repeats_remaining == 0 || repeats_remaining > 1) {
        if (repeats_remaining > 1) {
          repeats_remaining--;
        }
        pthread_mutex_lock(&audio_mutex);
        if (request.generation == audio_stream_generation) {
          audio_repeat = repeats_remaining;
        }
        pthread_mutex_unlock(&audio_mutex);
        continue;
      }

      pthread_mutex_lock(&audio_mutex);
      if (request.generation == audio_stream_generation) {
        audio_stream_final_eof = 1;
        audio_stream_update_prebuffer_locked();
        pthread_cond_broadcast(&audio_cond);
      }
      pthread_mutex_unlock(&audio_mutex);
      break;
    }

    free(request.buffer);
    if (request_failed) {
      pthread_mutex_lock(&audio_mutex);
      pthread_cond_broadcast(&audio_cond);
      pthread_mutex_unlock(&audio_mutex);
    }
  }

  return NULL;
}

static int audio_stream_init(void) {
  pthread_mutex_lock(&audio_mutex);
  if (audio_worker_started) {
    pthread_mutex_unlock(&audio_mutex);
    return 1;
  }
  audio_stream_reset_locked();
  audio_stream_discard_pending_locked();
  audio_worker_running = 1;
  pthread_mutex_unlock(&audio_mutex);

  (void)audio_mpg123_ensure_ready();
  if (pthread_create(&audio_worker_thread, NULL, audio_stream_worker_main, NULL) != 0) {
    pthread_mutex_lock(&audio_mutex);
    audio_worker_running = 0;
    pthread_mutex_unlock(&audio_mutex);
    return 0;
  }

  pthread_mutex_lock(&audio_mutex);
  audio_worker_started = 1;
  pthread_mutex_unlock(&audio_mutex);
  return 1;
}

static void audio_stream_shutdown(void) {
  pthread_mutex_lock(&audio_mutex);
  int join_worker = audio_worker_started;
  audio_worker_running = 0;
  audio_stream_next_generation_locked();
  audio_stream_discard_pending_locked();
  audio_stream_reset_locked();
  audio_status = S3E_AUDIO_STOPPED;
  audio_stop_pending = 0;
  pthread_cond_broadcast(&audio_cond);
  pthread_mutex_unlock(&audio_mutex);

  if (join_worker) {
    pthread_join(audio_worker_thread, NULL);
  }

  pthread_mutex_lock(&audio_mutex);
  audio_worker_started = 0;
  pthread_mutex_unlock(&audio_mutex);
}

static s3eResult audio_stream_enqueue(BozAudioRequest *request) {
  if (!request || request->kind == BOZ_AUDIO_SOURCE_NONE) {
    return S3E_RESULT_ERROR;
  }

  pthread_mutex_lock(&audio_mutex);
  if (!audio_worker_started || !audio_worker_running) {
    pthread_mutex_unlock(&audio_mutex);
    return S3E_RESULT_ERROR;
  }
  audio_stream_discard_pending_locked();
  audio_stream_reset_locked();
  request->generation = audio_stream_next_generation_locked();
  audio_repeat = request->repeat;
  audio_status = S3E_AUDIO_PLAYING;
  audio_stop_pending = 0;
  audio_pending_request = *request;
  request->buffer = NULL;
  pthread_cond_broadcast(&audio_cond);
  pthread_mutex_unlock(&audio_mutex);
  return S3E_RESULT_SUCCESS;
}

static int audio_take_stop_pending(void) {
  pthread_mutex_lock(&audio_mutex);
  int pending = audio_stop_pending;
  audio_stop_pending = 0;
  pthread_mutex_unlock(&audio_mutex);
  return pending;
}

static int audio_fire_stop_callback(void) {
  s3eAudioCallbackData data;
  pthread_mutex_lock(&audio_mutex);
  int channel = audio_channel;
  pthread_mutex_unlock(&audio_mutex);
  int event_count = 0;
  if (channel < 0 || channel >= BOZ_SOUND_CHANNELS) {
    channel = 0;
  }
  for (int i = 0; i < BOZ_MAX_CALLBACKS; i++) {
    if (audio_callbacks[i].used && audio_callbacks[i].cbid == S3E_AUDIO_STOP && audio_callbacks[i].fn) {
      event_count++;
    }
  }
  data.m_ChannelID = (uint32)channel;
  callback_fire(audio_callbacks, BOZ_MAX_CALLBACKS, S3E_AUDIO_STOP, &data);
  return event_count;
}

static void unquote_config_value(char *value);
static int config_eval_int_value(const char *text, int depth, int *value_out);

static const char *config_find(const char *group, const char *key) {
  const char *wanted_group = group ?: "";

  for (int i = config_count - 1; i >= 0; i--) {
    if (strcasecmp(config_entries[i].key, key) != 0) {
      continue;
    }
    if (!group || strcasecmp(config_entries[i].group, wanted_group) == 0) {
      return config_entries[i].value;
    }
  }

  return NULL;
}

static uint32 config_hash_string_continue(const char *text, uint32 hash) {
  if (!text) {
    return hash;
  }
  while (*text) {
    int c = (unsigned char)*text++;
    if (c >= 'A' && c <= 'Z') {
      c = c - 'A' + 'a';
    }
    hash = ((hash << 5) + hash) + (uint32)c;
  }
  return hash;
}

static uint32 config_hash_string(const char *text) { return config_hash_string_continue(text, 5381u); }

static int config_hash_forces_zero(uint32 hash) {
  return s3e_vita_host && s3e_vita_host->is_disabled_config_hash && s3e_vita_host->is_disabled_config_hash(hash);
}

static int config_key_forces_zero(const char *name) { return name && config_hash_forces_zero(config_hash_string(name)); }

static uint32 config_hash_group_key(const char *group, const char *separator, const char *key) {
  uint32 hash = config_hash_string_continue(group ?: "", 5381u);
  hash = config_hash_string_continue(separator, hash);
  return config_hash_string_continue(key ?: "", hash);
}

static const BozConfigEntry *config_find_hash(uint32 hash) {
  for (int i = config_count - 1; i >= 0; i--) {
    BozConfigEntry *entry = &config_entries[i];
    if (config_hash_string(entry->key) == hash || config_hash_group_key(entry->group, "/", entry->key) == hash ||
        config_hash_group_key(entry->group, ".", entry->key) == hash || config_hash_group_key(entry->group, ":", entry->key) == hash) {
      return entry;
    }
  }
  return NULL;
}

static const char *skip_ws_const(const char *text) {
  while (text && *text && isspace((unsigned char)*text)) {
    text++;
  }
  return text ?: "";
}

static int parse_int_literal(const char *text, const char **end_out, int *value_out) {
  char *end = NULL;
  long value;

  if (!text || !value_out) {
    return 0;
  }

  text = skip_ws_const(text);
  if (strncasecmp(text, "true", 4) == 0 && !isalnum((unsigned char)text[4]) && text[4] != '_') {
    *value_out = 1;
    if (end_out) {
      *end_out = text + 4;
    }
    return 1;
  }
  if (strncasecmp(text, "on", 2) == 0 && !isalnum((unsigned char)text[2]) && text[2] != '_') {
    *value_out = 1;
    if (end_out) {
      *end_out = text + 2;
    }
    return 1;
  }
  if (strncasecmp(text, "false", 5) == 0 && !isalnum((unsigned char)text[5]) && text[5] != '_') {
    *value_out = 0;
    if (end_out) {
      *end_out = text + 5;
    }
    return 1;
  }
  if (strncasecmp(text, "off", 3) == 0 && !isalnum((unsigned char)text[3]) && text[3] != '_') {
    *value_out = 0;
    if (end_out) {
      *end_out = text + 3;
    }
    return 1;
  }

  errno = 0;
  value = strtol(text, &end, 0);
  if (end == text || errno == ERANGE || value < INT32_MIN || value > INT32_MAX) {
    return 0;
  }
  *value_out = (int)value;
  if (end_out) {
    *end_out = end;
  }
  return 1;
}

static int config_eval_expr(const char **cursor, int depth, int *value_out);

static int config_eval_factor(const char **cursor, int depth, int *value_out) {
  const char *p;
  int sign = 1;

  if (!cursor || !*cursor || !value_out || depth > 16) {
    return 0;
  }

  p = skip_ws_const(*cursor);
  if (*p == '+') {
    p++;
  } else if (*p == '-') {
    sign = -1;
    p++;
  }
  p = skip_ws_const(p);

  if (*p == '(') {
    int value = 0;
    p++;
    if (!config_eval_expr(&p, depth + 1, &value)) {
      return 0;
    }
    p = skip_ws_const(p);
    if (*p != ')') {
      return 0;
    }
    *cursor = p + 1;
    *value_out = value * sign;
    return 1;
  }

  if (*p == '[') {
    char group[64];
    char key[96];
    const char *end = strchr(p + 1, ']');
    const char *value_text;
    size_t len;

    if (!end) {
      return 0;
    }
    len = (size_t)(end - (p + 1));
    if (len >= sizeof(group)) {
      len = sizeof(group) - 1;
    }
    memcpy(group, p + 1, len);
    group[len] = '\0';
    p = skip_ws_const(end + 1);

    len = 0;
    while (p[len] && !isspace((unsigned char)p[len]) && p[len] != '+' && p[len] != '-' && p[len] != '*' && p[len] != '/' && p[len] != '%' && p[len] != ')') {
      if (len + 1 < sizeof(key)) {
        key[len] = p[len];
      }
      len++;
    }
    if (!len) {
      return 0;
    }
    key[len < sizeof(key) ? len : sizeof(key) - 1] = '\0';
    p += len;

    value_text = config_find(group, key);
    if (!value_text || !config_eval_int_value(value_text, depth + 1, value_out)) {
      return 0;
    }
    *value_out *= sign;
    *cursor = p;
    return 1;
  }

  if (*p == '"') {
    char quoted[BOZ_CONFIG_STRING_MAX];
    const char *end = strchr(p + 1, '"');
    size_t len;
    if (!end) {
      return 0;
    }
    len = (size_t)(end - (p + 1));
    if (len >= sizeof(quoted)) {
      len = sizeof(quoted) - 1;
    }
    memcpy(quoted, p + 1, len);
    quoted[len] = '\0';
    if (!parse_int_literal(quoted, NULL, value_out)) {
      return 0;
    }
    *value_out *= sign;
    *cursor = end + 1;
    return 1;
  }

  if (!parse_int_literal(p, &p, value_out)) {
    return 0;
  }
  *value_out *= sign;
  *cursor = p;
  return 1;
}

static int config_eval_term(const char **cursor, int depth, int *value_out) {
  int lhs = 0;

  if (!config_eval_factor(cursor, depth, &lhs)) {
    return 0;
  }

  for (;;) {
    const char *p = skip_ws_const(*cursor);
    char op = *p;
    int rhs = 0;

    if (op != '*' && op != '/' && op != '%') {
      break;
    }
    p++;
    if (!config_eval_factor(&p, depth, &rhs)) {
      return 0;
    }
    if ((op == '/' || op == '%') && rhs == 0) {
      return 0;
    }
    if (op == '*') {
      lhs *= rhs;
    } else if (op == '/') {
      lhs /= rhs;
    } else {
      lhs %= rhs;
    }
    *cursor = p;
  }

  *value_out = lhs;
  return 1;
}

static int config_eval_expr(const char **cursor, int depth, int *value_out) {
  int lhs = 0;

  if (!config_eval_term(cursor, depth, &lhs)) {
    return 0;
  }

  for (;;) {
    const char *p = skip_ws_const(*cursor);
    char op = *p;
    int rhs = 0;

    if (op != '+' && op != '-') {
      break;
    }
    p++;
    if (!config_eval_term(&p, depth, &rhs)) {
      return 0;
    }
    lhs = op == '+' ? lhs + rhs : lhs - rhs;
    *cursor = p;
  }

  *value_out = lhs;
  return 1;
}

static int config_eval_int_value(const char *text, int depth, int *value_out) {
  const char *cursor = text;

  if (!config_eval_expr(&cursor, depth, value_out)) {
    return 0;
  }
  cursor = skip_ws_const(cursor);
  return *cursor == '\0';
}

static void trim_copy(char *dst, size_t dst_size, const char *start, size_t len) {
  if (!dst || !dst_size) {
    return;
  }
  while (len && isspace((unsigned char)*start)) {
    start++;
    len--;
  }
  while (len && isspace((unsigned char)start[len - 1])) {
    len--;
  }
  if (len >= dst_size) {
    len = dst_size - 1;
  }
  memcpy(dst, start, len);
  dst[len] = '\0';
  unquote_config_value(dst);
  strip(dst);
}

static int config_compare_values(const char *actual, const char *expected, const char *op) {
  int actual_int = 0;
  int expected_int = 0;
  int actual_is_int = config_eval_int_value(actual, 0, &actual_int);
  int expected_is_int = config_eval_int_value(expected, 0, &expected_int);
  int equals;

  if (actual_is_int && expected_is_int) {
    equals = actual_int == expected_int;
  } else {
    equals = strcasecmp(actual ?: "", expected ?: "") == 0;
  }

  if (strcmp(op, "==") == 0 || strcmp(op, "=") == 0) {
    return equals;
  }
  if (strcmp(op, "!=") == 0) {
    return !equals;
  }
  return 0;
}

static int config_eval_setting_condition(const char *condition) {
  const char *group_end;
  const char *cursor;
  const char *op = NULL;
  char group[64];
  char key[96];
  char expected[BOZ_CONFIG_STRING_MAX];
  const char *actual;
  size_t len;

  if (!condition || condition[0] != '[') {
    return 0;
  }

  group_end = strchr(condition + 1, ']');
  if (!group_end) {
    return 0;
  }
  len = (size_t)(group_end - (condition + 1));
  if (len >= sizeof(group)) {
    len = sizeof(group) - 1;
  }
  memcpy(group, condition + 1, len);
  group[len] = '\0';

  cursor = skip_ws_const(group_end + 1);
  for (const char *p = cursor; *p; p++) {
    if ((p[0] == '=' && p[1] == '=') || (p[0] == '!' && p[1] == '=')) {
      op = p;
      break;
    }
    if (p[0] == '=') {
      op = p;
      break;
    }
  }
  if (!op) {
    return 0;
  }

  trim_copy(key, sizeof(key), cursor, (size_t)(op - cursor));
  if (op[0] == '=' && op[1] == '=') {
    trim_copy(expected, sizeof(expected), op + 2, strlen(op + 2));
    op = "==";
  } else if (op[0] == '!' && op[1] == '=') {
    trim_copy(expected, sizeof(expected), op + 2, strlen(op + 2));
    op = "!=";
  } else {
    trim_copy(expected, sizeof(expected), op + 1, strlen(op + 1));
    op = "=";
  }

  actual = config_find(group, key);
  return actual && config_compare_values(actual, expected, op);
}

static int quoted_list_contains(const char *text, const char *needle) {
  const char *cursor = text;
  int saw_quoted_value = 0;

  while ((cursor = strchr(cursor, '"')) != NULL) {
    const char *end = strchr(cursor + 1, '"');
    size_t len;
    if (!end) {
      break;
    }
    saw_quoted_value = 1;
    len = (size_t)(end - (cursor + 1));
    if (strlen(needle) == len && strncasecmp(cursor + 1, needle, len) == 0) {
      return 1;
    }
    cursor = end + 1;
  }

  return !saw_quoted_value;
}

static int config_eval_platform_condition(const char *condition) {
  char key[64];
  char value[BOZ_CONFIG_STRING_MAX];
  const char *equals = strchr(condition, '=');
  const char *expected;
  size_t len;

  if (!equals) {
    return 0;
  }
  trim_copy(key, sizeof(key), condition, (size_t)(equals - condition));
  trim_copy(value, sizeof(value), equals + 1, strlen(equals + 1));
  expected = value;

  if (strcasecmp(key, "OS") == 0) {
    return strcasecmp(expected, "ANY") == 0 || strcasecmp(expected, s3e_vita_profile_os()) == 0;
  }
  if (strcasecmp(key, "CLASS") == 0) {
    return strcasecmp(expected, "ANY") == 0 || strcasecmp(expected, s3e_vita_profile_class()) == 0;
  }
  if (strcasecmp(key, "ID") == 0) {
    char platform[64];
    const char *cursor = skip_ws_const(expected);
    len = 0;
    while (cursor[len] && !isspace((unsigned char)cursor[len])) {
      if (len + 1 < sizeof(platform)) {
        platform[len] = cursor[len];
      }
      len++;
    }
    platform[len < sizeof(platform) ? len : sizeof(platform) - 1] = '\0';
    if (strcasecmp(platform, "ANY") == 0) {
      return 1;
    }
    if (strcasecmp(platform, s3e_vita_profile_class()) != 0 && strcasecmp(platform, s3e_vita_profile_os()) != 0) {
      return 0;
    }
    return quoted_list_contains(cursor + len, s3e_vita_profile_device_id()) || quoted_list_contains(cursor + len, s3e_vita_profile_device_name());
  }
  if (strcasecmp(key, "ARCH") == 0) {
    return strcasecmp(expected, s3e_vita_profile_arch()) == 0;
  }
  if (strcasecmp(key, "RUNTIME") == 0) {
    return strcasecmp(expected, s3e_vita_profile_runtime()) == 0;
  }
  if (strcasecmp(key, "SCREENSIZE") == 0) {
    int expected_area = 0;
    return config_eval_int_value(expected, 0, &expected_area) && expected_area == s3e_vita_profile_screen_width() * s3e_vita_profile_screen_height();
  }

  return 0;
}

static int config_condition_matches(char *line) {
  char *end;

  if (!line || line[0] != '{') {
    return 1;
  }

  end = strrchr(line, '}');
  if (!end) {
    return 0;
  }
  *end = '\0';
  line++;
  strip(line);
  if (!line[0]) {
    return 1;
  }
  if (line[0] == '[') {
    return config_eval_setting_condition(line);
  }
  return config_eval_platform_condition(line);
}

static void strip_inline_config_comment(char *line) {
  int in_quote = 0;

  for (char *p = line; *p; p++) {
    if (*p == '"') {
      in_quote = !in_quote;
      continue;
    }
    if (!in_quote && (*p == '#' || *p == ';')) {
      *p = '\0';
      return;
    }
  }
}

static void unquote_config_value(char *value) {
  size_t len = strlen(value);
  if (len >= 2 && value[0] == '"' && value[len - 1] == '"') {
    memmove(value, value + 1, len - 2);
    value[len - 2] = '\0';
  }
}

static void parse_config_text(const char *text) {
  char group[64] = "";
  const char *cursor = text;
  int condition_active = 1;

  while (cursor && *cursor) {
    char line[2048];
    const char *next = strchr(cursor, '\n');
    size_t len = next ? (size_t)(next - cursor) : strlen(cursor);
    if (len >= sizeof(line)) {
      len = sizeof(line) - 1;
    }
    memcpy(line, cursor, len);
    line[len] = '\0';
    strip_inline_config_comment(line);
    strip(line);

    if (line[0] == '/' && line[1] == '/') {
      cursor = next ? next + 1 : NULL;
      continue;
    }

    if (line[0] == '{') {
      condition_active = config_condition_matches(line);
    } else if (condition_active && line[0] == '[') {
      char *end = strchr(line, ']');
      if (end) {
        *end = '\0';
        copy_string_truncated(group, sizeof(group), line + 1);
      }
    } else if (condition_active && line[0] && line[0] != '#' && line[0] != ';') {
      char *equals = strchr(line, '=');
      if (equals) {
        *equals = '\0';
        char *key = line;
        char *value = equals + 1;
        strip(key);
        strip(value);
        unquote_config_value(value);
        strip(value);
        config_set(group, key, value);
      }
    }

    cursor = next ? next + 1 : NULL;
  }
}

static s3eResult callback_register(BozCallbackSlot *slots, int max_slots, int cbid, s3eCallback fn, void *user_data) {
  if (!fn || cbid < 0) {
    return S3E_RESULT_ERROR;
  }

  for (int i = 0; i < max_slots; i++) {
    if (slots[i].used && slots[i].cbid == cbid && slots[i].fn == fn) {
      return S3E_RESULT_ERROR;
    }
  }

  for (int i = 0; i < max_slots; i++) {
    if (!slots[i].used) {
      slots[i].used = 1;
      slots[i].cbid = cbid;
      slots[i].fn = fn;
      slots[i].user_data = user_data;
      return S3E_RESULT_SUCCESS;
    }
  }

  return S3E_RESULT_ERROR;
}

static s3eResult callback_unregister(BozCallbackSlot *slots, int max_slots, int cbid, s3eCallback fn) {
  for (int i = 0; i < max_slots; i++) {
    if (slots[i].used && slots[i].cbid == cbid && slots[i].fn == fn) {
      memset(&slots[i], 0, sizeof(slots[i]));
      return S3E_RESULT_SUCCESS;
    }
  }

  return S3E_RESULT_ERROR;
}

static void callback_fire(BozCallbackSlot *slots, int max_slots, int cbid, void *system_data) {
  for (int i = 0; i < max_slots; i++) {
    if (slots[i].used && slots[i].cbid == cbid && slots[i].fn) {
      slots[i].fn(system_data, slots[i].user_data);
    }
  }
}

static int callback_fire_first_handled(BozCallbackSlot *slots, int max_slots, int cbid, void *system_data) {
  for (int i = 0; i < max_slots; i++) {
    if (slots[i].used && slots[i].cbid == cbid && slots[i].fn) {
      if (slots[i].fn(system_data, slots[i].user_data)) {
        return 1;
      }
    }
  }
  return 0;
}

static s3eResult touchpad_register(int32 cbid, s3eCallback fn, void *userData) {
    if (cbid < 0 || cbid >= S3E_TOUCHPAD_CALLBACK_MAX || !fn) {
    touchpad_error = S3E_TOUCHPAD_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  for (int i = 0; i < BOZ_MAX_CALLBACKS; i++) {
    if (touchpad_callbacks[i].used && touchpad_callbacks[i].cbid == cbid && touchpad_callbacks[i].fn == fn) {
      touchpad_error = S3E_TOUCHPAD_ERR_ALREADY_REG;
      return S3E_RESULT_ERROR;
    }
  }

  for (int i = 0; i < BOZ_MAX_CALLBACKS; i++) {
    if (!touchpad_callbacks[i].used) {
      touchpad_callbacks[i].used = 1;
      touchpad_callbacks[i].cbid = cbid;
      touchpad_callbacks[i].fn = fn;
      touchpad_callbacks[i].user_data = userData;
      touchpad_error = S3E_TOUCHPAD_ERR_NONE;
      return S3E_RESULT_SUCCESS;
    }
  }

  touchpad_error = S3E_TOUCHPAD_ERR_TOO_MANY;
  return S3E_RESULT_ERROR;
}

static s3eResult touchpad_unregister(int32 cbid, s3eCallback fn) {
  if (cbid < 0 || cbid >= S3E_TOUCHPAD_CALLBACK_MAX || !fn) {
    touchpad_error = S3E_TOUCHPAD_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  s3eResult result = callback_unregister(touchpad_callbacks, BOZ_MAX_CALLBACKS, cbid, fn);
  if (result != S3E_RESULT_SUCCESS) {
    touchpad_error = S3E_TOUCHPAD_ERR_NOT_FOUND;
  } else {
    touchpad_error = S3E_TOUCHPAD_ERR_NONE;
  }
  return result;
}

static const char *touchpad_get_error_string(void) {
  switch (touchpad_error) {
  case S3E_TOUCHPAD_ERR_NONE:
    return "S3E_TOUCHPAD_ERR_NONE";
  case S3E_TOUCHPAD_ERR_PARAM:
    return "S3E_TOUCHPAD_ERR_PARAM";
  case S3E_TOUCHPAD_ERR_TOO_MANY:
    return "S3E_TOUCHPAD_ERR_TOO_MANY";
  case S3E_TOUCHPAD_ERR_ALREADY_REG:
    return "S3E_TOUCHPAD_ERR_ALREADY_REG";
  case S3E_TOUCHPAD_ERR_NOT_FOUND:
    return "S3E_TOUCHPAD_ERR_NOT_FOUND";
  case S3E_TOUCHPAD_ERR_UNAVAIL:
    return "S3E_TOUCHPAD_ERR_UNAVAIL";
  default:
    return "S3E_TOUCHPAD_ERR_UNKNOWN";
  }
}

static int32 touchpad_get_error(void) {
  int32 error = touchpad_error;
  touchpad_error = S3E_TOUCHPAD_ERR_NONE;
  return error;
}

static int32 touchpad_get_int(int32 property) {
  switch (property) {
  case S3E_TOUCHPAD_AVAILABLE:
    touchpad_error = S3E_TOUCHPAD_ERR_NONE;
    return 1;
  case S3E_TOUCHPAD_WIDTH:
    touchpad_error = S3E_TOUCHPAD_ERR_NONE;
    return BOZ_SURFACE_WIDTH;
  case S3E_TOUCHPAD_HEIGHT:
    touchpad_error = S3E_TOUCHPAD_ERR_NONE;
    return BOZ_SURFACE_HEIGHT;
  default:
    touchpad_error = S3E_TOUCHPAD_ERR_PARAM;
    return -1;
  }
}

static s3eResult isdevice_set_option3(int32 option, const char *value, int32 flags) {
  (void)option;
  (void)value;
  (void)flags;
  return S3E_RESULT_SUCCESS;
}

static s3eResult isdevice_set_option2(int32 option, const char *value) {
  (void)option;
  (void)value;
  return S3E_RESULT_SUCCESS;
}

static void isdevice_set_mode(int32 mode) { (void)mode; }

static int32 isdevice_get_screen_bucket(void) {
  int bucket = s3e_vita_profile_screen_bucket();

  return bucket;
}

static void *isdevice_get_resource_info(void) {
  static uint8 resource_info[BOZ_ISDEVICE_RESOURCE_INFO_SIZE];
  static int initialized = 0;
  if (!initialized) {
    memset(resource_info, 0, sizeof(resource_info));
    initialized = 1;
  }

  return resource_info;
}

static void resolve_resource_payload_path(const char *payload, char *out, size_t out_size) {
  while (*payload == '/') {
    payload++;
  }
  if (strcasecmp(payload, "data-gles1") == 0) {
    snprintf(out, out_size, "%s", s3e_vita_resource_path());
  } else if (strncasecmp(payload, "data-gles1/", 11) == 0) {
    snprintf(out, out_size, "%s%s", s3e_vita_resource_path(), payload + 11);
  } else if (strcasecmp(payload, "assets") == 0) {
    snprintf(out, out_size, "%s", s3e_vita_apk_assets_path());
  } else if (strncmp(payload, "assets/", 7) == 0) {
    snprintf(out, out_size, "%s%s", s3e_vita_apk_assets_path(), payload + 7);
  } else {
    snprintf(out, out_size, "%s%s", s3e_vita_resource_path(), payload);
  }
}

static void resolve_game_data_payload_path(const char *payload, char *out, size_t out_size) {
  while (*payload == '/') {
    payload++;
  }
  if (strcasecmp(payload, "data-gles1") == 0) {
    payload += 10;
  } else if (strncasecmp(payload, "data-gles1/", 11) == 0) {
    payload += 11;
  }
  if (is_resource_archive_index_path(payload)) {
    join_strings_truncated(out, out_size, s3e_vita_resource_path(), payload);
    return;
  }
  join_strings_truncated(out, out_size, s3e_vita_game_data_path(), payload);
}

static int resolve_resource_read_path(const char *filename, char *out, size_t out_size) {
  if (resolve_gles_archive_root_path(filename, out, out_size)) {
    return 1;
  }

  const char *raw_payload = raw_path_payload(filename);
  if (raw_payload) {
    resolve_resource_payload_path(raw_payload, out, out_size);
    return 1;
  }

  if (strncmp(filename, "rom://", 6) == 0) {
    const char *rom_payload = filename + 6;
    resolve_resource_payload_path(rom_payload, out, out_size);
    return 1;
  }

  if (strcasecmp(filename, "data-gles1") == 0) {
    snprintf(out, out_size, "%s", s3e_vita_resource_path());
    return 1;
  }

  if (strncmp(filename, "data-gles1/", 11) == 0) {
    snprintf(out, out_size, "%s%s", s3e_vita_resource_path(), filename + 11);
    return 1;
  }

  if (strcasecmp(filename, "assets") == 0) {
    snprintf(out, out_size, "%s", s3e_vita_apk_assets_path());
    return 1;
  }

  if (strncmp(filename, "assets/", 7) == 0) {
    snprintf(out, out_size, "%s%s", s3e_vita_apk_assets_path(), filename + 7);
    return 1;
  }

  if (strncmp(filename, "ram://", 6) == 0 || strchr(filename, ':')) {
    return 0;
  }

  if (!should_try_user_file_system(filename)) {
    return 0;
  }

  snprintf(out, out_size, "%s%s", s3e_vita_resource_path(), filename);
  return 1;
}

static int resolve_path(const char *filename, char *out, size_t out_size) {
  if (!filename || !filename[0]) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return 0;
  }

  if (strstr(filename, "..")) {
    set_file_error(S3E_FILE_ERR_INVALID_PATH);
    return 0;
  }

  if (resolve_gles_archive_root_path(filename, out, out_size)) {
    return 1;
  }

  const char *raw_payload = raw_path_payload(filename);
  if (raw_payload) {
    resolve_resource_payload_path(raw_payload, out, out_size);
  } else if (strncmp(filename, "rom://", 6) == 0) {
    const char *rom_payload = filename + 6;
    resolve_resource_payload_path(rom_payload, out, out_size);
  } else if (strncmp(filename, "ram://", 6) == 0) {
    snprintf(out, out_size, "%s%s", s3e_vita_ram_path(), filename + 6);
  } else if (strcasecmp(filename, "data-gles1") == 0) {
    snprintf(out, out_size, "%s", s3e_vita_resource_path());
  } else if (strncmp(filename, "data-gles1/", 11) == 0) {
    snprintf(out, out_size, "%s%s", s3e_vita_resource_path(), filename + 11);
  } else if (strcasecmp(filename, "assets") == 0) {
    snprintf(out, out_size, "%s", s3e_vita_apk_assets_path());
  } else if (strncmp(filename, "assets/", 7) == 0) {
    snprintf(out, out_size, "%s%s", s3e_vita_apk_assets_path(), filename + 7);
  } else if (strchr(filename, ':')) {
    snprintf(out, out_size, "%s", filename);
  } else {
    snprintf(out, out_size, "%s%s", s3e_vita_game_data_path(), filename);
  }

  return 1;
}

static int resolve_writable_path(const char *filename, char *out, size_t out_size) {
  if (!filename || !filename[0]) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return 0;
  }

  if (strstr(filename, "..")) {
    set_file_error(S3E_FILE_ERR_INVALID_PATH);
    return 0;
  }

  if (resolve_gles_archive_root_path(filename, out, out_size)) {
    return 1;
  }

  const char *raw_payload = raw_path_payload(filename);
  if (raw_payload) {
    resolve_game_data_payload_path(raw_payload, out, out_size);
  } else if (strncmp(filename, "rom://", 6) == 0) {
    const char *rom_payload = filename + 6;
    resolve_game_data_payload_path(rom_payload, out, out_size);
  } else if (strncmp(filename, "ram://", 6) == 0) {
    snprintf(out, out_size, "%s%s", s3e_vita_ram_path(), filename + 6);
  } else if (strchr(filename, ':')) {
    snprintf(out, out_size, "%s", filename);
  } else {
    resolve_game_data_payload_path(filename, out, out_size);
  }

  return 1;
}

static int is_persistent_game_file_path(const char *filename) {
  if (s3e_vita_host && s3e_vita_host->is_persistent_file_path) {
    return s3e_vita_host->is_persistent_file_path(filename);
  }

  if (!filename || !filename[0]) {
    return 0;
  }

  const char *payload = raw_path_payload(filename);
  if (!payload) {
    payload = filename;
  }
  if (strncmp(payload, "rom://", 6) == 0) {
    payload += 6;
  }
  while (*payload == '/') {
    payload++;
  }

  char logical[512];
  snprintf(logical, sizeof(logical), "%s", payload);
  normalize_archive_path(logical);

  const char *base = strrchr(logical, '/');
  base = base ? base + 1 : logical;

  return string_ends_with_case(logical, ".i3d") || strcasecmp(base, "__ng__.dat") == 0;
}

static int resolve_gles_archive_root_path(const char *filename, char *out, size_t out_size) {
  const char *logical_src = raw_path_payload(filename);
  if (!logical_src) {
    logical_src = filename;
  }
  while (*logical_src == '/') {
    logical_src++;
  }

  char logical[512];
  snprintf(logical, sizeof(logical), "%s", logical_src);
  normalize_archive_path(logical);

  if (strncasecmp(logical, "data-gles1/", 11) == 0) {
    memmove(logical, logical + 11, strlen(logical + 11) + 1);
  }
  if (strncasecmp(logical, "files/", 6) == 0) {
    memmove(logical, logical + 6, strlen(logical + 6) + 1);
  }
  if (!string_ends_with_case(logical, s3e_vita_resource_archive_suffix()) && !string_ends_with_case(logical, s3e_vita_resource_archive_tmp_suffix())) {
    return 0;
  }

  const char *base = strrchr(logical, '/');
  base = base ? base + 1 : logical;
  if (!base[0]) {
    return 0;
  }
  return snprintf(out, out_size, "%s%s", s3e_vita_data_path(), base) < (int)out_size;
}

static int resolve_existing_read_path(const char *filename, char *out, size_t out_size) {
  if (is_persistent_game_file_path(filename)) {
    return resolve_writable_path(filename, out, out_size);
  }

  if (!resolve_path(filename, out, out_size)) {
    return 0;
  }
  if (access(out, F_OK) == 0) {
    return 1;
  }
  if (resolve_apk_asset_read_path(filename, out, out_size)) {
    return 1;
  }

  char resource_path[512];
  if (resolve_resource_read_path(filename, resource_path, sizeof(resource_path))) {
    if (access(resource_path, F_OK) == 0) {
      snprintf(out, out_size, "%s", resource_path);
      return 1;
    }
    ensure_dzip_resource_for_path(filename, resource_path);
    snprintf(out, out_size, "%s", resource_path);
  }
  return 1;
}

static int mode_is_writing(const char *mode) { return mode && (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')); }

static char ascii_tolower_char(char ch) {
  if (ch >= 'A' && ch <= 'Z') {
    return (char)(ch + ('a' - 'A'));
  }
  return ch;
}

static int path_equals_ignore_case(const char *left, const char *right) {
  if (!left || !right) {
    return 0;
  }
  while (*left && *right) {
    if (ascii_tolower_char(*left) != ascii_tolower_char(*right)) {
      return 0;
    }
    left++;
    right++;
  }
  return *left == '\0' && *right == '\0';
}

static const char *raw_path_payload(const char *filename) {
  if (!filename) {
    return NULL;
  }
  if (strncmp(filename, "raw://", 6) == 0) {
    return filename + 6;
  }
  if (strncmp(filename, "raw:/", 5) == 0) {
    return filename + 5;
  }
  if (strncmp(filename, "data-gles1/raw://", 17) == 0) {
    return filename + 17;
  }
  if (strncmp(filename, "data-gles1/raw:/", 16) == 0) {
    return filename + 16;
  }
  return NULL;
}

static int dzip_read_exact(FILE *fp, void *buffer, size_t size) { return fread(buffer, 1, size, fp) == size ? 0 : -1; }

static int dzip_read_u16(FILE *fp, uint16 *out) {
  uint8 bytes[2];
  if (dzip_read_exact(fp, bytes, sizeof(bytes)) != 0) {
    return -1;
  }
  *out = (uint16)(bytes[0] | ((uint16)bytes[1] << 8));
  return 0;
}

static int dzip_read_u32(FILE *fp, uint32 *out) {
  uint8 bytes[4];
  if (dzip_read_exact(fp, bytes, sizeof(bytes)) != 0) {
    return -1;
  }
  *out = (uint32)bytes[0] | ((uint32)bytes[1] << 8) | ((uint32)bytes[2] << 16) | ((uint32)bytes[3] << 24);
  return 0;
}

static char *dzip_read_c_string(FILE *fp) {
  char buffer[512];
  size_t length = 0;

  for (;;) {
    uint8 ch = 0;
    if (dzip_read_exact(fp, &ch, sizeof(ch)) != 0) {
      return NULL;
    }
    if (ch == 0) {
      buffer[length] = '\0';
      return strdup(buffer);
    }
    if (length + 1 >= sizeof(buffer)) {
      return NULL;
    }
    buffer[length++] = (char)ch;
  }
}

static void dzip_free_strings(char **strings, uint16 count) {
  if (!strings) {
    return;
  }
  for (uint16 i = 0; i < count; i++) {
    free(strings[i]);
  }
  free(strings);
}

static void normalize_archive_path(char *path) {
  if (!path) {
    return;
  }

  char *read = path;
  char *write = path;
  int previous_slash = 0;
  while (*read) {
    char ch = *read++;
    if (ch == '\\') {
      ch = '/';
    }
    if (ch == '/') {
      if (previous_slash || write == path) {
        continue;
      }
      previous_slash = 1;
    } else {
      previous_slash = 0;
    }
    *write++ = ch;
  }
  *write = '\0';
}

static void set_embedded_resource_path_prefix(const char *resource_path) {
  embedded_resource_path_prefix[0] = '\0';
  if (!resource_path || !resource_path[0]) {
    return;
  }

  const char *path = resource_path;
  if (strncmp(path, "rom://", 6) == 0) {
    path += 6;
  }
  while (*path == '/') {
    path++;
  }

  snprintf(embedded_resource_path_prefix, sizeof(embedded_resource_path_prefix), "%s", path);
  normalize_archive_path(embedded_resource_path_prefix);

  size_t len = strlen(embedded_resource_path_prefix);
  while (len && embedded_resource_path_prefix[len - 1] == '/') {
    embedded_resource_path_prefix[--len] = '\0';
  }
  if (len && len + 1 < sizeof(embedded_resource_path_prefix)) {
    embedded_resource_path_prefix[len] = '/';
    embedded_resource_path_prefix[len + 1] = '\0';
  }
}

static const char *strip_embedded_resource_prefix(const char *path) {
  const char *logical = path ?: "";
  if (strncmp(logical, "rom://", 6) == 0) {
    logical += 6;
  }
  while (*logical == '/') {
    logical++;
  }

  size_t prefix_len = strlen(embedded_resource_path_prefix);
  if (prefix_len && strncasecmp(logical, embedded_resource_path_prefix, prefix_len) == 0) {
    logical += prefix_len;
    while (*logical == '/') {
      logical++;
    }
  }
  return logical;
}

static void logical_archive_path(const char *filename, char *out, size_t out_size, int strip_data_gles1) {
  const char *logical = strip_embedded_resource_prefix(filename);

  while (*logical == '/') {
    logical++;
  }
  if (strip_data_gles1) {
    if (strncasecmp(logical, "data-gles1/", 11) == 0) {
      logical += 11;
    }
  }

  snprintf(out, out_size, "%s", logical);
  normalize_archive_path(out);
}

static int resolve_apk_asset_read_path(const char *filename, char *out, size_t out_size) {
  char logical[512];
  char logical_no_gles[512];
  logical_archive_path(filename, logical, sizeof(logical), 0);
  logical_archive_path(filename, logical_no_gles, sizeof(logical_no_gles), 1);
  const char *candidates[] = {logical, logical_no_gles, NULL};

  for (int i = 0; candidates[i]; i++) {
    if (!candidates[i][0] || (i > 0 && strcmp(candidates[i], candidates[0]) == 0)) {
      continue;
    }

    char path[512];
    if (snprintf(path, sizeof(path), "%s%s", s3e_vita_apk_assets_path(), candidates[i]) >= (int)sizeof(path)) {
      continue;
    }
    if (access(path, F_OK) == 0) {
      snprintf(out, out_size, "%s", path);
      return 1;
    }
  }

  return 0;
}

static int copy_dzip_payload_to_file(FILE *archive, uint32 offset, uint32 size, const char *destination_path) {
  if (!file_mkpath(destination_path, 0777)) {
    return 0;
  }

  FILE *out = fopen(destination_path, "wb");
  if (!out) {
    return 0;
  }

  uint8 *buffer = malloc(64 * 1024);
  if (!buffer) {
    fclose(out);
    remove(destination_path);
    memory_error = S3E_MEMORY_ERR_NO_MEM;
    return 0;
  }

  int ok = fseek(archive, (long)offset, SEEK_SET) == 0;
  uint32 remaining = size;
  while (ok && remaining > 0) {
    size_t chunk = remaining < (64 * 1024) ? remaining : (64 * 1024);
    if (fread(buffer, 1, chunk, archive) != chunk || fwrite(buffer, 1, chunk, out) != chunk) {
      ok = 0;
      break;
    }
    remaining -= (uint32)chunk;
  }

  free(buffer);
  if (fclose(out) != 0) {
    ok = 0;
  }
  if (!ok) {
    remove(destination_path);
    return 0;
  }

  return 1;
}

static int extract_dzip_entry_to_file(const char *archive_path, const char *entry_name, const char *destination_path) {
  FILE *fp = fopen(archive_path, "rb");
  if (!fp) {
    return 0;
  }

  uint8 magic[4];
  uint16 file_count = 0;
  uint16 folder_count_raw = 0;
  char **file_names = NULL;
  char **folder_names = NULL;
  uint16 folder_slots = 0;
  uint16 candidate_index = 0xffffu;
  uint32 candidate_offset = 0;
  uint32 candidate_size = 0;
  int ok = 0;

  if (dzip_read_exact(fp, magic, sizeof(magic)) != 0 || memcmp(magic, "DTRZ", sizeof(magic)) != 0 || dzip_read_u16(fp, &file_count) != 0 ||
      dzip_read_u16(fp, &folder_count_raw) != 0) {
    goto done;
  }

  uint8 unused = 0;
  if (dzip_read_exact(fp, &unused, sizeof(unused)) != 0) {
    goto done;
  }

  file_names = calloc(file_count, sizeof(*file_names));
  folder_slots = folder_count_raw ?: 1;
  folder_names = calloc(folder_slots, sizeof(*folder_names));
  if (!file_names || !folder_names) {
    goto done;
  }
  folder_names[0] = strdup("");
  if (!folder_names[0]) {
    goto done;
  }

  for (uint16 i = 0; i < file_count; i++) {
    file_names[i] = dzip_read_c_string(fp);
    if (!file_names[i]) {
      goto done;
    }
  }

  uint16 named_folders = folder_count_raw ? (uint16)(folder_count_raw - 1) : 0;
  for (uint16 i = 1; i <= named_folders; i++) {
    folder_names[i] = dzip_read_c_string(fp);
    if (!folder_names[i]) {
      goto done;
    }
  }

  for (uint16 i = 0; i < file_count; i++) {
    uint16 folder = 0;
    uint16 number = 0;
    uint16 flags = 0;
    if (dzip_read_u16(fp, &folder) != 0 || dzip_read_u16(fp, &number) != 0 || dzip_read_u16(fp, &flags) != 0) {
      goto done;
    }
    (void)flags;

    const char *file_name = file_names[i] ?: "";
    const char *folder_name = (folder < folder_slots && folder_names[folder]) ? folder_names[folder] : "";
    char full_name[768];
    if (folder_name[0]) {
      snprintf(full_name, sizeof(full_name), "%s/%s", folder_name, file_name);
    } else {
      snprintf(full_name, sizeof(full_name), "%s", file_name);
    }
    normalize_archive_path(full_name);
    if (path_equals_ignore_case(full_name, entry_name)) {
      candidate_index = number;
    }
  }

  uint16 unknown = 0;
  uint16 length_count = 0;
  if (dzip_read_u16(fp, &unknown) != 0 || dzip_read_u16(fp, &length_count) != 0) {
    goto done;
  }
  (void)unknown;

  for (uint16 i = 0; i < length_count; i++) {
    uint32 offset = 0;
    uint32 size0 = 0;
    uint32 size1 = 0;
    uint32 method = 0;
    if (dzip_read_u32(fp, &offset) != 0 || dzip_read_u32(fp, &size0) != 0 || dzip_read_u32(fp, &size1) != 0 || dzip_read_u32(fp, &method) != 0) {
      goto done;
    }
    (void)size1;
    (void)method;
    if (i == candidate_index) {
      candidate_offset = offset;
      candidate_size = size0;
    }
  }

  if (candidate_index != 0xffffu && candidate_size > 0) {
    ok = copy_dzip_payload_to_file(fp, candidate_offset, candidate_size, destination_path);
  }

done:
  dzip_free_strings(file_names, file_count);
  dzip_free_strings(folder_names, folder_slots);
  fclose(fp);
  return ok;
}

static int find_cached_dzip_archive(const char *dir_path, const char *archive_suffix, char *out, size_t out_size) {
  if (!dir_path || !archive_suffix || !out || out_size == 0) {
    return 0;
  }

  pthread_mutex_lock(&dzip_archive_cache_mutex);
  for (int i = 0; i < BOZ_DZIP_ARCHIVE_CACHE_SLOTS; i++) {
    BozDzipArchiveCache *slot = &dzip_archive_cache[i];
    if (!slot->valid || strcmp(slot->dir_path, dir_path) != 0 || strcmp(slot->archive_suffix, archive_suffix) != 0) {
      continue;
    }

    int ok = snprintf(out, out_size, "%s", slot->archive_path) < (int)out_size;
    pthread_mutex_unlock(&dzip_archive_cache_mutex);
    return ok;
  }
  pthread_mutex_unlock(&dzip_archive_cache_mutex);
  return 0;
}

static void cache_dzip_archive_result(const char *dir_path, const char *archive_suffix, const char *archive_path) {
  if (!dir_path || !archive_suffix || !archive_path || !archive_path[0]) {
    return;
  }

  BozDzipArchiveCache next;
  memset(&next, 0, sizeof(next));
  if (snprintf(next.dir_path, sizeof(next.dir_path), "%s", dir_path) >= (int)sizeof(next.dir_path) ||
      snprintf(next.archive_suffix, sizeof(next.archive_suffix), "%s", archive_suffix) >= (int)sizeof(next.archive_suffix) ||
      snprintf(next.archive_path, sizeof(next.archive_path), "%s", archive_path) >= (int)sizeof(next.archive_path)) {
    return;
  }
  next.valid = 1;

  pthread_mutex_lock(&dzip_archive_cache_mutex);
  BozDzipArchiveCache *target = NULL;
  for (int i = 0; i < BOZ_DZIP_ARCHIVE_CACHE_SLOTS; i++) {
    BozDzipArchiveCache *slot = &dzip_archive_cache[i];
    if (slot->valid && strcmp(slot->dir_path, dir_path) == 0 && strcmp(slot->archive_suffix, archive_suffix) == 0) {
      target = slot;
      break;
    }
    if (!slot->valid && !target) {
      target = slot;
    }
  }
  if (!target) {
    target = &dzip_archive_cache[0];
  }
  *target = next;
  pthread_mutex_unlock(&dzip_archive_cache_mutex);
}

static int extract_dzip_entry_from_archive(const char *archive_path, const char **candidates, const char *destination_path) {
  for (int candidate_idx = 0; candidates[candidate_idx]; candidate_idx++) {
    if (candidate_idx > 0 && strcmp(candidates[candidate_idx], candidates[0]) == 0) {
      continue;
    }
    if (extract_dzip_entry_to_file(archive_path, candidates[candidate_idx], destination_path)) {
      return 1;
    }
  }
  return 0;
}

static int extract_dzip_entry_from_archive_dir(const char *dir_path, const char *archive_suffix, const char **candidates, const char *destination_path) {
  char archive_path[512];
  if (find_cached_dzip_archive(dir_path, archive_suffix, archive_path, sizeof(archive_path))) {
    return extract_dzip_entry_from_archive(archive_path, candidates, destination_path);
  }

  DIR *dir = opendir(dir_path);
  if (!dir) {
    return 0;
  }

  int ok = 0;
  struct dirent *entry;
  while (!ok && (entry = readdir(dir)) != NULL) {
    if (!string_ends_with_case(entry->d_name, archive_suffix)) {
      continue;
    }

    char archive_path[512];
    if (snprintf(archive_path, sizeof(archive_path), "%s%s", dir_path, entry->d_name) >= (int)sizeof(archive_path)) {
      continue;
    }

    struct stat st;
    if (stat(archive_path, &st) != 0 || !S_ISREG(st.st_mode)) {
      continue;
    }

    cache_dzip_archive_result(dir_path, archive_suffix, archive_path);
    ok = extract_dzip_entry_from_archive(archive_path, candidates, destination_path);
    break;
  }

  closedir(dir);
  return ok;
}

static int ensure_dzip_resource_for_path(const char *filename, const char *destination_path) {
  if (!filename || !destination_path || access(destination_path, F_OK) == 0 || !should_try_user_file_system(filename)) {
    return 0;
  }

  char logical[512];
  char logical_no_gles[512];
  logical_archive_path(filename, logical, sizeof(logical), 0);
  logical_archive_path(filename, logical_no_gles, sizeof(logical_no_gles), 1);
  if (!logical[0]) {
    return 0;
  }

  const char *candidates[] = {logical, logical_no_gles, NULL};

  if (extract_dzip_entry_from_archive_dir(s3e_vita_data_path(), s3e_vita_resource_archive_suffix(), candidates, destination_path)) {
    return 1;
  }
  if (extract_dzip_entry_from_archive_dir(s3e_vita_apk_assets_path(), s3e_vita_loader_archive_suffix(), candidates, destination_path)) {
    return 1;
  }

  return 0;
}

static s3eFile *alloc_file(void) {
  s3eFile *file = calloc(1, sizeof(*file));
  if (file) {
    file->magic = 0x424f5a46;
    file->file_id = __sync_add_and_fetch(&file_id_counter, 1);
    file->known_size = -1;
  }
  return file;
}

static int valid_file(s3eFile *file) { return file && file->magic == 0x424f5a46; }

static int valid_socket(s3eSocket *socket) {
  if (!socket) {
    return 0;
  }
  for (unsigned i = 0; i < sizeof(socket_list) / sizeof(socket_list[0]); i++) {
    if (socket_list[i] == socket) {
      return socket->magic == 0x424f5a53 && socket->fd >= 0;
    }
  }
  return 0;
}

static int track_socket(s3eSocket *socket) {
  for (unsigned i = 0; i < sizeof(socket_list) / sizeof(socket_list[0]); i++) {
    if (!socket_list[i]) {
      socket_list[i] = socket;
      return 1;
    }
  }
  return 0;
}

static void s3e_vita_after_file_read(s3eFile *file, void *buffer, size_t bytes_read, long start_pos) {
  if (!s3e_vita_host || !s3e_vita_host->after_file_read) {
    return;
  }

  S3eVitaFileReadEvent event = {
      .source_name = file ? file->source_name : NULL,
      .buffer = buffer,
      .bytes_read = bytes_read,
      .start_pos = start_pos,
      .file_size = file ? file->known_size : -1,
      .file_id = file ? file->file_id : 0,
  };
  s3e_vita_host->after_file_read(&event);
}

static int should_try_user_file_system(const char *filename) {
  if (s3e_vita_host && s3e_vita_host->should_try_user_file_system) {
    return s3e_vita_host->should_try_user_file_system(filename);
  }

  if (!filename || !filename[0]) {
    return 0;
  }

  const char *path = strip_embedded_resource_prefix(filename);

  if (strstr(path, "music/") || strstr(path, "save_") || strstr(path, "profile_") || strstr(path, "rcpt.i3d") || strstr(path, "bostik.i3d") ||
      strstr(path, "mm.i3d")) {
    return 0;
  }

  return 1;
}

static int mode_uses_user_file_system(const char *mode) { return !mode || !strchr(mode, 'U'); }

static void native_file_mode(const char *mode, char *out, size_t out_size) {
  size_t used = 0;
  if (!out || out_size == 0) {
    return;
  }
  if (!mode) {
    snprintf(out, out_size, "r");
    return;
  }
  for (const char *p = mode; *p && used + 1 < out_size; p++) {
    if (*p == 'U') {
      continue;
    }
    out[used++] = *p;
  }
  if (used == 0 && out_size > 1) {
    out[used++] = 'r';
  }
  out[used] = '\0';
}

static s3eUsrFile *user_file_try_open(const char *filename, const char *mode, s3eFileUserCallbacks **callbacks_out) {
  for (int i = 0; i < BOZ_MAX_USER_FILE_SYSTEMS; i++) {
    s3eFileUserCallbacks *callbacks = user_file_systems[i];
    if (!callbacks || !callbacks->m_Open) {
      continue;
    }

    s3eUsrFile *user_file = callbacks->m_Open(filename, mode);
    if (user_file) {
      if (callbacks_out) {
        *callbacks_out = callbacks;
      }
      return user_file;
    }
  }

  return NULL;
}

static s3eBool user_file_check_exists(const char *filename) {
  s3eFileUserCallbacks *callbacks = NULL;
  s3eUsrFile *user_file = user_file_try_open(filename, "rb", &callbacks);
  if (!user_file) {
    user_file = user_file_try_open(filename, "r", &callbacks);
  }
  if (!user_file) {
    return S3E_FALSE;
  }

  callbacks->m_Close(user_file);
  return S3E_TRUE;
}

static int64 user_file_get_size(const char *filename) {
  s3eFileUserCallbacks *callbacks = NULL;
  s3eUsrFile *user_file = user_file_try_open(filename, "rb", &callbacks);
  if (!user_file) {
    user_file = user_file_try_open(filename, "r", &callbacks);
  }
  if (!user_file) {
    return -1;
  }

  long pos = callbacks->m_Tell(user_file);
  int64 size = -1;
  if (callbacks->m_Seek(user_file, 0, S3E_FILESEEK_END) == S3E_RESULT_SUCCESS) {
    size = callbacks->m_Tell(user_file);
    if (pos >= 0) {
      callbacks->m_Seek(user_file, pos, S3E_FILESEEK_SET);
    }
  }
  callbacks->m_Close(user_file);
  return size;
}

void s3e_vita_set_image(void *load_base, uint32 base_addr, uint32 image_size) {
  boz_image_base = (uint8 *)load_base;
  boz_image_original_base = base_addr;
  boz_image_size = image_size;
  boz_manager_seen_valid = 0;
}

static void fill_s3e_address(s3eInetAddress *addr, const struct sockaddr_in *sin) {
  if (!addr) {
    return;
  }
  memset(addr, 0, sizeof(*addr));
  addr->m_Type = S3E_SOCKET_ADDR_IPV4;
  addr->m_IPAddress = sin->sin_addr.s_addr;
  addr->m_Port = sin->sin_port;
  inet_ntop(AF_INET, &sin->sin_addr, addr->m_String, sizeof(addr->m_String));
}

static unsigned int fill_sce_sockaddr(const s3eInetAddress *addr, SceNetSockaddrIn *sin) {
  memset(sin, 0, sizeof(*sin));
  sin->sin_len = sizeof(*sin);
  sin->sin_family = SCE_NET_AF_INET;
  sin->sin_addr.s_addr = addr ? addr->m_IPAddress : SCE_NET_INADDR_ANY;
  sin->sin_port = addr ? addr->m_Port : 0;
  return sizeof(*sin);
}

static void fill_s3e_address_from_sce(s3eInetAddress *addr, const SceNetSockaddrIn *sin) {
  if (!addr) {
    return;
  }
  memset(addr, 0, sizeof(*addr));
  addr->m_Type = S3E_SOCKET_ADDR_IPV4;
  addr->m_IPAddress = sin->sin_addr.s_addr;
  addr->m_Port = sin->sin_port;
  inet_ntop(AF_INET, &addr->m_IPAddress, addr->m_String, sizeof(addr->m_String));
}

static int set_sce_nonblocking(int fd) {
  int nonblocking = 1;
  int result = sceNetSetsockopt(fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &nonblocking, sizeof(nonblocking));
  if (result < 0) {
    set_socket_error_from_sce_result(result);
    return 0;
  }
  return 1;
}

static uint64 runtime_ms(void) {
  uint64 now_us = sceKernelGetProcessTimeWide();
  if (!s3e_start_process_us || now_us < s3e_start_process_us) {
    s3e_start_process_us = now_us;
  }
  return (now_us - s3e_start_process_us) / 1000;
}

static uint64 now_ms(void) { return runtime_ms(); }

enum {
  BOZ_ZEROCONF_QUERY = 1,
  BOZ_ZEROCONF_ANNOUNCE = 2,
  BOZ_ZEROCONF_REMOVE = 3,
};

static void zeroconf_copy_text(char *dst, size_t dst_size, const char *src) {
  if (!dst || !dst_size) {
    return;
  }
  snprintf(dst, dst_size, "%s", src ?: "");
}

static const char *zeroconf_domain(const char *domain) { return (domain && *domain) ? domain : "local"; }

static int zeroconf_same_id(const uint8 *left, const uint8 *right, size_t size) { return memcmp(left, right, size) == 0; }

static void zeroconf_init_instance_id(void) {
  const char *text = s3e_vita_unique_id();
  memset(zeroconf_instance_id, 0, sizeof(zeroconf_instance_id));
  for (unsigned i = 0; i < sizeof(zeroconf_instance_id); i++) {
    unsigned high = text[i * 2];
    unsigned low = text[i * 2 + 1];
    high = high >= '0' && high <= '9' ? high - '0' : (high | 32u) - 'a' + 10u;
    low = low >= '0' && low <= '9' ? low - '0' : (low | 32u) - 'a' + 10u;
    zeroconf_instance_id[i] = (uint8)((high << 4) | low);
  }
}

static void zeroconf_make_service_id(uint8 service_id[8]) {
  if (sceKernelGetRandomNumber(service_id, 8) < 0) {
    uint64 value = sceKernelGetProcessTimeWide() ^ (uintptr_t)service_id ^ ((uint64)++zeroconf_service_counter << 32);
    memcpy(service_id, &value, sizeof(value));
  } else {
    uint32 counter = ++zeroconf_service_counter;
    for (unsigned i = 0; i < sizeof(counter); i++) {
      service_id[4 + i] ^= ((uint8 *)&counter)[i];
    }
  }
}

static uint32 zeroconf_group_address(void) { return htonl(0xEFFF4D07u); }

static void zeroconf_fill_address(SceNetSockaddrIn *address, uint32 ip, uint16 port) {
  memset(address, 0, sizeof(*address));
  address->sin_len = sizeof(*address);
  address->sin_family = SCE_NET_AF_INET;
  address->sin_addr.s_addr = ip;
  address->sin_port = htons(port);
}

static int zeroconf_ensure_socket(void) {
  if (zeroconf_fd >= 0) {
    return 1;
  }
  if (!ensure_sce_net()) {
    return 0;
  }

  int fd = sceNetSocket("boz_zeroconf", SCE_NET_AF_INET, SCE_NET_SOCK_DGRAM, SCE_NET_IPPROTO_UDP);
  if (fd < 0) {

    return 0;
  }

  int enabled = 1;
  sceNetSetsockopt(fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_REUSEADDR, &enabled, sizeof(enabled));
  sceNetSetsockopt(fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_REUSEPORT, &enabled, sizeof(enabled));
  sceNetSetsockopt(fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_BROADCAST, &enabled, sizeof(enabled));
  if (!set_sce_nonblocking(fd)) {
    sceNetSocketClose(fd);
    return 0;
  }

  SceNetSockaddrIn address;
  zeroconf_fill_address(&address, SCE_NET_INADDR_ANY, BOZ_ZEROCONF_PORT);
  int result = sceNetBind(fd, (const SceNetSockaddr *)&address, sizeof(address));
  if (result < 0) {

    sceNetSocketClose(fd);
    return 0;
  }

  SceNetIpMreq membership;
  membership.imr_multiaddr.s_addr = zeroconf_group_address();
  membership.imr_interface.s_addr = SCE_NET_INADDR_ANY;
  result = sceNetSetsockopt(fd, SCE_NET_IPPROTO_IP, SCE_NET_IP_ADD_MEMBERSHIP, &membership, sizeof(membership));
  zeroconf_multicast_joined = result >= 0;
  if (zeroconf_multicast_joined) {
    sceNetSetsockopt(fd, SCE_NET_IPPROTO_IP, SCE_NET_IP_MULTICAST_LOOP, &enabled, sizeof(enabled));
    sceNetSetsockopt(fd, SCE_NET_IPPROTO_IP, SCE_NET_IP_MULTICAST_TTL, &enabled, sizeof(enabled));
  }

  zeroconf_fd = fd;

  return 1;
}

static uint32 zeroconf_local_ip(void) {
  if (zeroconf_local_ip_cache) {
    return zeroconf_local_ip_cache;
  }
  if (!ensure_sce_net()) {
    return htonl(0x7F000001u);
  }

  SceNetCtlInfo info;
  memset(&info, 0, sizeof(info));
  sceNetCtlInit();
  if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &info) >= 0) {
    uint32 address = 0;
    if (inet_pton(AF_INET, info.ip_address, &address) == 1 && address) {
      zeroconf_local_ip_cache = address;
    }
  }

  if (!zeroconf_local_ip_cache) {
    int fd = sceNetSocket("boz_zc_addr", SCE_NET_AF_INET, SCE_NET_SOCK_DGRAM, SCE_NET_IPPROTO_UDP);
    if (fd >= 0) {
      SceNetSockaddrIn remote;
      zeroconf_fill_address(&remote, zeroconf_group_address(), BOZ_ZEROCONF_PORT);
      if (sceNetConnect(fd, (const SceNetSockaddr *)&remote, sizeof(remote)) >= 0) {
        SceNetSockaddrIn local;
        unsigned int local_size = sizeof(local);
        if (sceNetGetsockname(fd, (SceNetSockaddr *)&local, &local_size) >= 0 && local.sin_addr.s_addr) {
          zeroconf_local_ip_cache = local.sin_addr.s_addr;
        }
      }
      sceNetSocketClose(fd);
    }
  }
  if (!zeroconf_local_ip_cache) {
    zeroconf_local_ip_cache = htonl(0x7F000001u);
  }
  return zeroconf_local_ip_cache;
}

static int zeroconf_send_packet(const BozZeroConfPacket *packet) {
  if (!packet || !zeroconf_ensure_socket()) {
    return 0;
  }

  int sent = 0;
  SceNetSockaddrIn destination;
  if (zeroconf_multicast_joined) {
    zeroconf_fill_address(&destination, zeroconf_group_address(), BOZ_ZEROCONF_PORT);
    if (sceNetSendto(zeroconf_fd, packet, sizeof(*packet), SCE_NET_MSG_DONTWAIT, (const SceNetSockaddr *)&destination, sizeof(destination)) ==
        (int)sizeof(*packet)) {
      sent = 1;
    }
  }

  zeroconf_fill_address(&destination, SCE_NET_INADDR_BROADCAST, BOZ_ZEROCONF_PORT);
  if (sceNetSendto(zeroconf_fd, packet, sizeof(*packet), SCE_NET_MSG_DONTWAIT, (const SceNetSockaddr *)&destination, sizeof(destination)) ==
      (int)sizeof(*packet)) {
    sent = 1;
  }
  return sent;
}

static void zeroconf_shutdown(void) {
  if (zeroconf_fd >= 0) {
    sceNetSocketClose(zeroconf_fd);
    zeroconf_fd = -1;
  }
  zeroconf_multicast_joined = 0;
  zeroconf_local_ip_cache = 0;
  memset(zeroconf_searches, 0, sizeof(zeroconf_searches));
  memset(zeroconf_published, 0, sizeof(zeroconf_published));
}

static void zeroconf_reset(void) {
  zeroconf_shutdown();
  zeroconf_service_counter = 0;
  zeroconf_init_instance_id();
}

static int zeroconf_packet_valid(const BozZeroConfPacket *packet) {
  if (!packet || memcmp(packet->magic, "BZC1", sizeof(packet->magic)) || packet->version != 1 || packet->operation < BOZ_ZEROCONF_QUERY ||
      packet->operation > BOZ_ZEROCONF_REMOVE || ntohs(packet->txt_count_be) > BOZ_ZEROCONF_MAX_TXT_RECORDS) {
    return 0;
  }
  if (!memchr(packet->name, '\0', sizeof(packet->name)) || !memchr(packet->service_type, '\0', sizeof(packet->service_type)) ||
      !memchr(packet->domain, '\0', sizeof(packet->domain))) {
    return 0;
  }
  for (uint16 i = 0; i < ntohs(packet->txt_count_be); i++) {
    if (!memchr(packet->txt[i], '\0', sizeof(packet->txt[i]))) {
      return 0;
    }
  }
  return 1;
}

static void zeroconf_packet_init(BozZeroConfPacket *packet, uint8 operation) {
  memset(packet, 0, sizeof(*packet));
  memcpy(packet->magic, "BZC1", sizeof(packet->magic));
  packet->version = 1;
  packet->operation = operation;
  memcpy(packet->instance_id, zeroconf_instance_id, sizeof(packet->instance_id));
}

static void zeroconf_copy_txt(char destination[BOZ_ZEROCONF_MAX_TXT_RECORDS][BOZ_ZEROCONF_TXT_MAX], uint16 *destination_count, uint16 source_count,
                              const char **source) {
  uint16 count = source && source_count < BOZ_ZEROCONF_MAX_TXT_RECORDS ? source_count : source ? BOZ_ZEROCONF_MAX_TXT_RECORDS : 0;
  memset(destination, 0, BOZ_ZEROCONF_MAX_TXT_RECORDS * BOZ_ZEROCONF_TXT_MAX);
  for (uint16 i = 0; i < count; i++) {
    zeroconf_copy_text(destination[i], BOZ_ZEROCONF_TXT_MAX, source[i]);
  }
  *destination_count = count;
}

static void zeroconf_packet_from_published(BozZeroConfPacket *packet, const BozZeroConfPublished *published, uint8 operation) {
  zeroconf_packet_init(packet, operation);
  packet->host_ip = zeroconf_local_ip();
  memcpy(packet->service_id, published->service_id, sizeof(packet->service_id));
  uint16 port_be = htons(published->port);
  memcpy(packet->port, &port_be, sizeof(port_be));
  packet->txt_count_be = htons(published->txt_count);
  zeroconf_copy_text(packet->name, sizeof(packet->name), published->name);
  zeroconf_copy_text(packet->service_type, sizeof(packet->service_type), published->service_type);
  zeroconf_copy_text(packet->domain, sizeof(packet->domain), published->domain);
  for (uint16 i = 0; i < published->txt_count; i++) {
    zeroconf_copy_text(packet->txt[i], sizeof(packet->txt[i]), published->txt[i]);
  }
}

static uint16 zeroconf_packet_port(const BozZeroConfPacket *packet) {
  uint16 port_be = 0;
  memcpy(&port_be, packet->port, sizeof(port_be));
  return ntohs(port_be);
}

static int zeroconf_service_matches(const char *left_type, const char *left_domain, const char *right_type, const char *right_domain) {
  return left_type && right_type && strcasecmp(left_type, right_type) == 0 && strcasecmp(zeroconf_domain(left_domain), zeroconf_domain(right_domain)) == 0;
}

static BozZeroConfSearch *zeroconf_valid_search(BozZeroConfSearch *search) {
  for (unsigned i = 0; i < BOZ_ZEROCONF_MAX_SEARCHES; i++) {
    if (search == &zeroconf_searches[i] && search->active && search->magic == BOZ_ZEROCONF_SEARCH_MAGIC) {
      return search;
    }
  }
  return NULL;
}

static BozZeroConfPublished *zeroconf_valid_published(BozZeroConfPublished *published) {
  for (unsigned i = 0; i < BOZ_ZEROCONF_MAX_PUBLISHED; i++) {
    if (published == &zeroconf_published[i] && published->active && published->magic == BOZ_ZEROCONF_PUBLISHED_MAGIC) {
      return published;
    }
  }
  return NULL;
}

static BozZeroConfRecord *zeroconf_find_record(BozZeroConfSearch *search, const BozZeroConfPacket *packet) {
  for (unsigned i = 0; i < BOZ_ZEROCONF_MAX_RECORDS; i++) {
    BozZeroConfRecord *record = &search->records[i];
    if (record->active && zeroconf_same_id(record->instance_id, packet->instance_id, sizeof(record->instance_id)) &&
        zeroconf_same_id(record->service_id, packet->service_id, sizeof(record->service_id))) {
      return record;
    }
  }
  return NULL;
}

static BozZeroConfRecord *zeroconf_allocate_record(BozZeroConfSearch *search) {
  for (unsigned i = 0; i < BOZ_ZEROCONF_MAX_RECORDS; i++) {
    if (!search->records[i].active) {
      return &search->records[i];
    }
  }
  return NULL;
}

static void zeroconf_configure_record(BozZeroConfRecord *record, const BozZeroConfPacket *packet, uint32 host_ip, uint64 seen_ms) {
  uint16 txt_count = ntohs(packet->txt_count_be);
  record->active = 1;
  record->last_seen_ms = seen_ms;
  record->host_ip = host_ip;
  record->port = zeroconf_packet_port(packet);
  memcpy(record->instance_id, packet->instance_id, sizeof(record->instance_id));
  memcpy(record->service_id, packet->service_id, sizeof(record->service_id));
  zeroconf_copy_text(record->name, sizeof(record->name), packet->name);
  zeroconf_copy_text(record->service_type, sizeof(record->service_type), packet->service_type);
  zeroconf_copy_text(record->domain, sizeof(record->domain), packet->domain);
  inet_ntop(AF_INET, &host_ip, record->hostname, sizeof(record->hostname));
  memset(record->txt, 0, sizeof(record->txt));
  for (uint16 i = 0; i < txt_count; i++) {
    zeroconf_copy_text(record->txt[i], sizeof(record->txt[i]), packet->txt[i]);
    record->txt_ptrs[i] = record->txt[i];
  }
  for (uint16 i = txt_count; i < BOZ_ZEROCONF_MAX_TXT_RECORDS; i++) {
    record->txt_ptrs[i] = NULL;
  }

  record->api.m_RecordRef = record;
  record->api.m_Error = S3E_RESULT_SUCCESS;
  record->api.m_Name = record->name;
  record->api.m_ServiceType = record->service_type;
  record->api.m_Domain = record->domain;
  record->api.m_Hostname = record->hostname;
  record->api.m_Port = record->port;
  record->api.m_NumTxtRecords = txt_count;
  record->api.m_TxtRecords = record->txt_ptrs;
  record->api.m_HostIP = host_ip;
  for (unsigned i = 0; i < sizeof(record->api.m_HostIPv6) / sizeof(uint32); i++) {
    memcpy(&record->api.m_HostIPv6[i * sizeof(uint32)], &(uint32){BOZ_ZEROCONF_INVALID_ADDRESS}, sizeof(uint32));
  }
  record->api.m_IsIPv4 = 1;
}

static int zeroconf_txt_changed(const BozZeroConfRecord *record, const BozZeroConfPacket *packet) {
  uint16 txt_count = ntohs(packet->txt_count_be);
  if (record->api.m_NumTxtRecords != txt_count) {
    return 1;
  }
  for (uint16 i = 0; i < txt_count; i++) {
    if (strcmp(record->txt[i], packet->txt[i])) {
      return 1;
    }
  }
  return 0;
}

static int zeroconf_endpoint_changed(const BozZeroConfRecord *record, const BozZeroConfPacket *packet, uint32 host_ip) {
  return record->host_ip != host_ip || record->port != zeroconf_packet_port(packet) || strcasecmp(record->name, packet->name) ||
         strcasecmp(record->service_type, packet->service_type) || strcasecmp(record->domain, packet->domain);
}

static int zeroconf_remove_record(BozZeroConfSearch *search, BozZeroConfRecord *record) {
  if (!search || !record || !record->active) {
    return 0;
  }
  BozZeroConfRemoveCallback callback = search->remove_callback;
  void *user_data = search->user_data;
  void *record_ref = record->api.m_RecordRef;

  memset(record, 0, sizeof(*record));
  if (callback && search->active) {
    callback(search, record_ref, user_data);
    return 1;
  }
  return 0;
}

static int zeroconf_process_service_packet(const BozZeroConfPacket *packet, uint32 host_ip, uint64 seen_ms) {
  int callback_count = 0;
  for (unsigned search_index = 0; search_index < BOZ_ZEROCONF_MAX_SEARCHES; search_index++) {
    BozZeroConfSearch *search = &zeroconf_searches[search_index];
    if (!search->active || !zeroconf_service_matches(search->service_type, search->domain, packet->service_type, packet->domain)) {
      continue;
    }

    BozZeroConfRecord *record = zeroconf_find_record(search, packet);
    if (packet->operation == BOZ_ZEROCONF_REMOVE) {
      callback_count += zeroconf_remove_record(search, record);
      continue;
    }

    if (record && zeroconf_endpoint_changed(record, packet, host_ip)) {
      callback_count += zeroconf_remove_record(search, record);
      if (!search->active) {
        continue;
      }
      record = NULL;
    }

    if (!record) {
      record = zeroconf_allocate_record(search);
      if (!record) {

        continue;
      }
      memset(record, 0, sizeof(*record));
      zeroconf_configure_record(record, packet, host_ip, seen_ms);

      if (search->add_callback) {
        search->add_callback(search, &record->api, search->user_data);
        callback_count++;
      }
      continue;
    }

    int txt_changed = zeroconf_txt_changed(record, packet);
    zeroconf_configure_record(record, packet, host_ip, seen_ms);
    if (txt_changed && search->update_callback) {
      BozZeroConfUpdateRecord update;
      update.m_RecordRef = record->api.m_RecordRef;
      update.m_Pad = 0;
      update.m_NumTxtRecords = (int16)record->api.m_NumTxtRecords;
      update.m_TxtRecords = record->txt_ptrs;

      search->update_callback(search, &update, search->user_data);
      callback_count++;
    }
  }
  return callback_count;
}

static int zeroconf_send_published(BozZeroConfPublished *published, uint8 operation) {
  BozZeroConfPacket packet;
  zeroconf_packet_from_published(&packet, published, operation);
  int sent = zeroconf_send_packet(&packet);

  return sent;
}

static void zeroconf_respond_to_query(const BozZeroConfPacket *query) {
  for (unsigned i = 0; i < BOZ_ZEROCONF_MAX_PUBLISHED; i++) {
    BozZeroConfPublished *published = &zeroconf_published[i];
    if (published->active && zeroconf_service_matches(published->service_type, published->domain, query->service_type, query->domain)) {
      zeroconf_send_published(published, BOZ_ZEROCONF_ANNOUNCE);
    }
  }
}

static void zeroconf_send_query(BozZeroConfSearch *search) {
  BozZeroConfPacket packet;
  zeroconf_packet_init(&packet, BOZ_ZEROCONF_QUERY);
  zeroconf_copy_text(packet.service_type, sizeof(packet.service_type), search->service_type);
  zeroconf_copy_text(packet.domain, sizeof(packet.domain), search->domain);
  zeroconf_send_packet(&packet);
}

static BozZeroConfSearch *zeroconf_start_search(const char *service_type, const char *domain, BozZeroConfAddCallback add_callback,
                                                BozZeroConfUpdateCallback update_callback, BozZeroConfRemoveCallback remove_callback, void *user_data) {
  if (!service_type || !*service_type || !zeroconf_ensure_socket()) {
    return NULL;
  }
  for (unsigned i = 0; i < BOZ_ZEROCONF_MAX_SEARCHES; i++) {
    BozZeroConfSearch *search = &zeroconf_searches[i];
    if (!search->active) {
      memset(search, 0, sizeof(*search));
      search->magic = BOZ_ZEROCONF_SEARCH_MAGIC;
      search->active = 1;
      zeroconf_copy_text(search->service_type, sizeof(search->service_type), service_type);
      zeroconf_copy_text(search->domain, sizeof(search->domain), zeroconf_domain(domain));
      search->add_callback = add_callback;
      search->update_callback = update_callback;
      search->remove_callback = remove_callback;
      search->user_data = user_data;
      search->next_query_ms = 0;

      return search;
    }
  }
  return NULL;
}

static s3eResult zeroconf_stop_search(BozZeroConfSearch *search) {
  search = zeroconf_valid_search(search);
  if (!search) {
    return S3E_RESULT_ERROR;
  }

  memset(search, 0, sizeof(*search));
  return S3E_RESULT_SUCCESS;
}

static BozZeroConfPublished *zeroconf_publish(uint16 port, const char *name, const char *service_type, const char *domain, uint16 txt_count,
                                              const char **txt_records) {
  if (!port || !service_type || !*service_type || !zeroconf_ensure_socket()) {
    return NULL;
  }
  for (unsigned i = 0; i < BOZ_ZEROCONF_MAX_PUBLISHED; i++) {
    BozZeroConfPublished *published = &zeroconf_published[i];
    if (!published->active) {
      memset(published, 0, sizeof(*published));
      published->magic = BOZ_ZEROCONF_PUBLISHED_MAGIC;
      published->active = 1;
      zeroconf_make_service_id(published->service_id);
      published->port = port;
      zeroconf_copy_text(published->name, sizeof(published->name), name);
      zeroconf_copy_text(published->service_type, sizeof(published->service_type), service_type);
      zeroconf_copy_text(published->domain, sizeof(published->domain), zeroconf_domain(domain));
      zeroconf_copy_txt(published->txt, &published->txt_count, txt_count, txt_records);
      published->next_announce_ms = now_ms() + BOZ_ZEROCONF_ANNOUNCE_INTERVAL_MS;

      zeroconf_send_published(published, BOZ_ZEROCONF_ANNOUNCE);
      return published;
    }
  }
  return NULL;
}

static s3eResult zeroconf_update_txt_record(BozZeroConfPublished *published, uint16 txt_count, const char **txt_records) {
  published = zeroconf_valid_published(published);
  if (!published) {
    return S3E_RESULT_ERROR;
  }

  uint16 bounded_count = txt_records && txt_count < BOZ_ZEROCONF_MAX_TXT_RECORDS ? txt_count : txt_records ? BOZ_ZEROCONF_MAX_TXT_RECORDS : 0;
  int changed = published->txt_count != bounded_count;
  for (uint16 i = 0; !changed && i < bounded_count; i++) {
    if (strcmp(published->txt[i], txt_records[i] ?: "")) {
      changed = 1;
    }
  }
  if (!changed) {
    return S3E_RESULT_SUCCESS;
  }

  zeroconf_copy_txt(published->txt, &published->txt_count, txt_count, txt_records);
  published->next_announce_ms = now_ms() + BOZ_ZEROCONF_ANNOUNCE_INTERVAL_MS;
  zeroconf_send_published(published, BOZ_ZEROCONF_ANNOUNCE);
  return S3E_RESULT_SUCCESS;
}

static s3eResult zeroconf_unpublish(BozZeroConfPublished *published) {
  published = zeroconf_valid_published(published);
  if (!published) {
    return S3E_RESULT_ERROR;
  }
  BozZeroConfPacket packet;
  zeroconf_packet_from_published(&packet, published, BOZ_ZEROCONF_REMOVE);
  zeroconf_send_published(published, BOZ_ZEROCONF_REMOVE);
  zeroconf_process_service_packet(&packet, zeroconf_local_ip(), now_ms());
  memset(published, 0, sizeof(*published));
  return S3E_RESULT_SUCCESS;
}

static int zeroconf_has_work(void) {
  for (unsigned i = 0; i < BOZ_ZEROCONF_MAX_SEARCHES; i++) {
    if (zeroconf_searches[i].active) {
      return 1;
    }
  }
  for (unsigned i = 0; i < BOZ_ZEROCONF_MAX_PUBLISHED; i++) {
    if (zeroconf_published[i].active) {
      return 1;
    }
  }
  return 0;
}

static int pump_zeroconf(void) {
  if (!zeroconf_has_work() || !zeroconf_ensure_socket()) {
    return 0;
  }

  int callback_count = 0;
  uint64 current_ms = now_ms();
  uint32 local_ip = zeroconf_local_ip();
  for (unsigned published_index = 0; published_index < BOZ_ZEROCONF_MAX_PUBLISHED; published_index++) {
    BozZeroConfPublished *published = &zeroconf_published[published_index];
    if (!published->active) {
      continue;
    }
    BozZeroConfPacket packet;
    zeroconf_packet_from_published(&packet, published, BOZ_ZEROCONF_ANNOUNCE);
    callback_count += zeroconf_process_service_packet(&packet, local_ip, current_ms);
  }

  for (unsigned packet_index = 0; packet_index < 32; packet_index++) {
    BozZeroConfPacket packet;
    SceNetSockaddrIn sender;
    unsigned sender_size = sizeof(sender);
    int received = sceNetRecvfrom(zeroconf_fd, &packet, sizeof(packet), SCE_NET_MSG_DONTWAIT, (SceNetSockaddr *)&sender, &sender_size);
    if (received < 0) {
      break;
    }
    if (received != (int)sizeof(packet) || !zeroconf_packet_valid(&packet)) {

      continue;
    }
    if (packet.operation == BOZ_ZEROCONF_QUERY) {
      zeroconf_respond_to_query(&packet);
    } else {
      callback_count += zeroconf_process_service_packet(&packet, packet.host_ip ? packet.host_ip : sender.sin_addr.s_addr, current_ms);
    }
  }

  for (unsigned search_index = 0; search_index < BOZ_ZEROCONF_MAX_SEARCHES; search_index++) {
    BozZeroConfSearch *search = &zeroconf_searches[search_index];
    if (search->active && current_ms >= search->next_query_ms) {
      zeroconf_send_query(search);
      search->next_query_ms = current_ms + BOZ_ZEROCONF_QUERY_INTERVAL_MS;
    }
  }
  for (unsigned published_index = 0; published_index < BOZ_ZEROCONF_MAX_PUBLISHED; published_index++) {
    BozZeroConfPublished *published = &zeroconf_published[published_index];
    if (published->active && current_ms >= published->next_announce_ms) {
      zeroconf_send_published(published, BOZ_ZEROCONF_ANNOUNCE);
      published->next_announce_ms = current_ms + BOZ_ZEROCONF_ANNOUNCE_INTERVAL_MS;
    }
  }

  for (unsigned search_index = 0; search_index < BOZ_ZEROCONF_MAX_SEARCHES; search_index++) {
    BozZeroConfSearch *search = &zeroconf_searches[search_index];
    if (!search->active) {
      continue;
    }
    for (unsigned record_index = 0; record_index < BOZ_ZEROCONF_MAX_RECORDS; record_index++) {
      BozZeroConfRecord *record = &search->records[record_index];
      if (record->active && current_ms - record->last_seen_ms > BOZ_ZEROCONF_RECORD_TIMEOUT_MS) {
        callback_count += zeroconf_remove_record(search, record);
      }
    }
  }
  return callback_count;
}

static int boz_guest_ptr_plausible(uintptr_t ptr) { return ptr >= 0x80000000u && ptr < 0xA0000000u; }

static int boz_image_ptr_plausible(uintptr_t ptr, uint32 bytes) {
  if (!boz_image_base || !boz_image_size) {
    return 0;
  }
  uintptr_t base = (uintptr_t)boz_image_base;
  uintptr_t end = base + boz_image_size;
  return bytes <= boz_image_size && ptr >= base && ptr + bytes >= ptr && ptr + bytes <= end;
}

static int boz_guest_range_readable(uintptr_t ptr, uint32 bytes) {
  if (!ptr || !bytes || ptr + bytes < ptr) {
    return 0;
  }

  SceKernelMemBlockInfo info;
  memset(&info, 0, sizeof(info));
  info.size = sizeof(info);
  if (sceKernelGetMemBlockInfoByRange((void *)ptr, bytes, &info) < 0) {
    return 0;
  }
  return (info.access & SCE_KERNEL_MEMORY_ACCESS_R) != 0;
}

int s3e_vita_read_guest_u32(uintptr_t ptr, uint32 *out) {
  if (!out) {
    return 0;
  }
  if (boz_image_ptr_plausible(ptr, sizeof(uint32))) {
    *out = *(volatile uint32 *)ptr;
    return 1;
  }
  if (!boz_guest_range_readable(ptr, sizeof(uint32))) {
    return 0;
  }
  *out = *(volatile uint32 *)ptr;
  return 1;
}

int s3e_vita_read_guest_i32(uintptr_t ptr, int32 *out) {
  uint32 value = 0;
  if (!out || !s3e_vita_read_guest_u32(ptr, &value)) {
    return 0;
  }
  *out = (int32)value;
  return 1;
}

uintptr_t s3e_vita_runtime_addr(uint32 original_addr) {
  if (!boz_image_base || original_addr < boz_image_original_base) {
    return 0;
  }
  uint32 offset = original_addr - boz_image_original_base;
  if (offset >= boz_image_size) {
    return 0;
  }
  return (uintptr_t)(boz_image_base + offset);
}

uint32 s3e_vita_original_addr_from_runtime(uint32 runtime_addr) {
  if (!boz_image_base || !boz_image_size) {
    return 0;
  }
  uintptr_t base = (uintptr_t)boz_image_base;
  uintptr_t addr = (uintptr_t)runtime_addr;
  if (addr < base || addr >= base + boz_image_size) {
    return 0;
  }
  return boz_image_original_base + (uint32)(addr - base);
}

static int boz_manager_singleton_is_transient(void) {
  uintptr_t slot = (uintptr_t)boz_image_base + BOZ_MANAGER_SINGLETON_SLOT_OFFSET;
  if (!boz_image_ptr_plausible(slot, 4)) {
    return 0;
  }

  uint32 manager_value = 0;
  if (!s3e_vita_read_guest_u32(slot, &manager_value)) {
    return 0;
  }
  uintptr_t manager = (uintptr_t)manager_value;
  if (!manager) {
    if (!boz_manager_seen_valid) {
      return 0;
    }
    return 1;
  }

  uint32 head = 0;
  uint32 list = 0;
  int invalid = 0;
  if (!boz_guest_ptr_plausible(manager)) {
    invalid = 1;
  } else {
    int have_head = s3e_vita_read_guest_u32(manager + 0x00, &head);
    int have_list = s3e_vita_read_guest_u32(manager + 0x0c, &list);
    invalid = !have_head || !have_list || list == 0;
  }

  if (!invalid) {
    boz_manager_seen_valid = 1;
    return 0;
  }

  return 1;
}

static int config_get_int_default(const char *group, const char *key, int fallback) {
  const char *text = config_find(group, key);
  int value = fallback;
  if (text && config_eval_int_value(text, 0, &value)) {
    return value;
  }
  return fallback;
}

static int memory_text_has_flag(const char *text, const char *flag) {
  char buffer[128];
  char *token = NULL;
  char *cursor = NULL;

  if (!text || !flag) {
    return 0;
  }
  snprintf(buffer, sizeof(buffer), "%s", text);
  for (token = strtok_r(buffer, ",| ", &cursor); token; token = strtok_r(NULL, ",| ", &cursor)) {
    strip(token);
    if (strcasecmp(token, flag) == 0) {
      return 1;
    }
  }
  return 0;
}

static int memory_parse_flags(const char *text) {
  int flags = 0;
  char buffer[128];
  char *token = NULL;
  char *cursor = NULL;

  if (!text || !*text) {
    return 0;
  }
  snprintf(buffer, sizeof(buffer), "%s", text);
  for (token = strtok_r(buffer, ",| ", &cursor); token; token = strtok_r(NULL, ",| ", &cursor)) {
    strip(token);
    if (strcasecmp(token, "NO_MSG_ON_FAIL") == 0) {
      flags |= S3E_MEMORY_NO_MSG_ON_FAIL;
    } else if (strcasecmp(token, "USE_STACK_ALLOCATOR") == 0) {
      flags |= S3E_MEMORY_USE_STACK_ALLOCATOR;
    } else if (strcasecmp(token, "INACTIVE") == 0) {
      flags |= S3E_MEMORY_INACTIVE;
    } else if (strcasecmp(token, "OS_DIRECT") == 0) {
      flags &= ~S3E_MEMORY_INACTIVE;
    }
  }
  return flags;
}

static void memory_thread_state_destroy(void *state) { free(state); }

static void memory_thread_key_create_once(void) { memory_thread_key_valid = pthread_key_create(&memory_thread_key, memory_thread_state_destroy) == 0; }

static void memory_thread_state_init(BozMemoryThreadState *state) {
  if (!state) {
    return;
  }
  memset(state, 0, sizeof(*state));
  state->active_heap = 0;
}

static BozMemoryThreadState *memory_thread_state(void) {
  if (pthread_once(&memory_thread_key_once, memory_thread_key_create_once) != 0 || !memory_thread_key_valid) {
    return &memory_main_thread_state;
  }

  BozMemoryThreadState *state = pthread_getspecific(memory_thread_key);
  if (state) {
    return state;
  }

  state = calloc(1, sizeof(*state));
  if (!state) {
    return &memory_main_thread_state;
  }
  memory_thread_state_init(state);
  if (pthread_setspecific(memory_thread_key, state) != 0) {
    free(state);
    return &memory_main_thread_state;
  }
  return state;
}

static void memory_init_heaps(void) {
  int default_size = config_get_int_default("S3E", "MemSize", BOZ_VIRTUAL_RAM_SIZE);
  if (default_size <= 0) {
    default_size = BOZ_VIRTUAL_RAM_SIZE;
  }

  for (int i = 0; i < S3E_MEMORY_MAX_HEAPS; i++) {
    char key[32];
    char flags_key[32];
    const char *flags_text = NULL;
    int heap_size = i == 0 ? default_size : 0;

    snprintf(key, sizeof(key), "MemSize%d", i);
    heap_size = config_get_int_default("S3E", key, heap_size);
    if (i == 0) {
      heap_size = config_get_int_default("S3E", "MemSize", heap_size);
    }

    snprintf(flags_key, sizeof(flags_key), "MemFlags%d", i);
    flags_text = config_find("S3E", flags_key);

    memory_heap_size[i] = heap_size > 0 ? heap_size : default_size;
    memory_heap_flags[i] = memory_parse_flags(flags_text);
    memory_heap_created[i] = (memory_heap_flags[i] & S3E_MEMORY_INACTIVE) ? 0 : 1;
    if (heap_size == 0 && memory_text_has_flag(flags_text, "OS_DIRECT")) {
      memory_heap_created[i] = 1;
    }
  }

  memory_thread_state_init(&memory_main_thread_state);
  BozMemoryThreadState *state = memory_thread_state();
  memory_thread_state_init(state);
}

static void s3e_vita_apply_host_config_entries(void) {
  if (!s3e_vita_host || !s3e_vita_host->config_entries) {
    return;
  }

  for (size_t i = 0; i < s3e_vita_host->config_entry_count; i++) {
    const S3eVitaConfigEntry *entry = &s3e_vita_host->config_entries[i];
    if (entry->key && entry->value) {
      config_set(entry->group, entry->key, entry->value);
    }
  }
}

void s3e_vita_init(const S3eVitaHost *host, const char *embedded_config) {
  s3e_vita_host = host;
  s3e_vita_init_system_language();

  s3e_start_process_us = sceKernelGetProcessTimeWide();
  memset(device_callbacks, 0, sizeof(device_callbacks));
  memset(keyboard_callbacks, 0, sizeof(keyboard_callbacks));
  memset(pointer_callbacks, 0, sizeof(pointer_callbacks));
  memset(surface_callbacks, 0, sizeof(surface_callbacks));
  memset(gl_callbacks, 0, sizeof(gl_callbacks));
  memset(audio_callbacks, 0, sizeof(audio_callbacks));
  memset(timers, 0, sizeof(timers));
  memset(key_state, 0, sizeof(key_state));
  memset(key_live_state, 0, sizeof(key_live_state));
  memset(key_pending_edge_state, 0, sizeof(key_pending_edge_state));
  memset(key_repeat_next_snapshot, 0, sizeof(key_repeat_next_snapshot));
  memset(&input_snapshot, 0, sizeof(input_snapshot));
  memset(input_event_queue, 0, sizeof(input_event_queue));
  input_event_head = 0;
  input_event_count = 0;
  input_sequence = 0;
  pointer_x = 0;
  pointer_y = 0;
  pointer_down = 0;
  pointer_state = S3E_POINTER_STATE_UP;
  pointer_event_x = 0;
  pointer_event_y = 0;
  pointer_event_down = 0;
  pointer_poll_down = 0;
  pointer_poll_hover_pending = 0;
  pointer_poll_x = 0;
  pointer_poll_y = 0;
  pointer_press_latched = 0;
  pointer_release_latched = 0;
  pointer_error = S3E_POINTER_ERR_NONE;
  pointer_hide_cursor = 0;
  pointer_min_hold_until_ms = 0;
  pointer_virtual_transform = 0;
  pointer_virtual_rotation = S3E_SURFACE_BLIT_DIR_NORMAL;
  pointer_virtual_left = 0;
  pointer_virtual_top = 0;
  pointer_virtual_width = BOZ_SURFACE_WIDTH;
  pointer_virtual_height = BOZ_SURFACE_HEIGHT;
  pointer_virtual_scale_x = 1 << 12;
  pointer_virtual_scale_y = 1 << 12;
  pointer_pressure_sensitivity = 100;
  memset(touchpad_down, 0, sizeof(touchpad_down));
  memset(touchpad_front_owned, 0, sizeof(touchpad_front_owned));
  memset(pointer_touch_down, 0, sizeof(pointer_touch_down));
  memset(pointer_touch_suppress_generic, 0, sizeof(pointer_touch_suppress_generic));
  for (int i = 0; i < BOZ_POINTER_TOUCH_MAX_TOUCHES; i++) {
    pointer_touch_report_id[i] = -1;
    analog_pointer_touch_slot[i] = -1;
  }
  touchpad_x[BOZ_TOUCHPAD_LEFT_TOUCH_ID] = BOZ_LEFT_STICK_CENTER_X;
  touchpad_y[BOZ_TOUCHPAD_LEFT_TOUCH_ID] = BOZ_LEFT_STICK_CENTER_Y;
  touchpad_x[BOZ_TOUCHPAD_RIGHT_TOUCH_ID] = BOZ_RIGHT_STICK_CENTER_X;
  touchpad_y[BOZ_TOUCHPAD_RIGHT_TOUCH_ID] = BOZ_RIGHT_STICK_CENTER_Y;
  pointer_touch_x[BOZ_POINTER_TOUCH_LEFT_STICK_ID] = BOZ_POINTER_TOUCH_LEFT_STICK_CENTER_X;
  pointer_touch_y[BOZ_POINTER_TOUCH_LEFT_STICK_ID] = BOZ_POINTER_TOUCH_STICK_CENTER_Y;
  pointer_touch_x[BOZ_POINTER_TOUCH_RIGHT_STICK_ID] = BOZ_POINTER_TOUCH_RIGHT_STICK_CENTER_X;
  pointer_touch_y[BOZ_POINTER_TOUCH_RIGHT_STICK_ID] = BOZ_POINTER_TOUCH_STICK_CENTER_Y;
  memset(&previous_touch, 0, sizeof(previous_touch));
  memset(&previous_ctrl, 0, sizeof(previous_ctrl));
  memset(sound_channels, 0, sizeof(sound_channels));
  for (int i = 0; i < BOZ_SOUND_CHANNELS; i++) {
    sound_channels[i].status = BOZ_SOUND_CHANNEL_STOPPED;
    sound_channels[i].volume = 0x100;
    sound_channels[i].rate = sound_default_freq;
    sound_channels[i].pitch = 0x10000;
  }
  memset(socket_list, 0, sizeof(socket_list));
  zeroconf_reset();
  config_count = 0;
  surface_gl_mode = 0;
  surface_setup_internal(S3E_SURFACE_PIXEL_TYPE_RGB565, 0, NULL, S3E_SURFACE_BLIT_DIR_NORMAL);
  if (s3e_vita_host && s3e_vita_host->load_control_config) {
    s3e_vita_host->load_control_config();
  }

  if (embedded_config) {
    parse_config_text(embedded_config);
  }
  const char *embedded_resource_path = config_find("S3E", "ResourcePath");
  if (!embedded_resource_path) {
    embedded_resource_path = config_find(NULL, "ResourcePath");
  }
  set_embedded_resource_path_prefix(embedded_resource_path);

  const char *resource_downloader = local_gles_archive_exists() ? "0" : "1";

  s3e_vita_apply_host_config_entries();
  config_set("S3E", "ResourceDownloader", resource_downloader);
  config_set("S3E", "RESDOWNLOADER", resource_downloader);
  config_set("", "ResourceDownloader", resource_downloader);
  config_set("", "RESDOWNLOADER", resource_downloader);
  config_set("SYSTEM", "ResourceDownloader", resource_downloader);
  config_set("SYSTEM", "RESDOWNLOADER", resource_downloader);
  config_set("GAME", "ResourceDownloader", resource_downloader);
  config_set("GAME", "RESDOWNLOADER", resource_downloader);
  config_set("RESMANAGER", "ResourceDownloader", resource_downloader);
  config_set("TRACE", "RESDOWNLOADER", resource_downloader);

  memory_init_heaps();

  sceCtrlSetSamplingModeExt(SCE_CTRL_MODE_ANALOG_WIDE);
  sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
  memset(&front_touch_panel, 0, sizeof(front_touch_panel));
  front_touch_panel_valid = sceTouchGetPanelInfo(SCE_TOUCH_PORT_FRONT, &front_touch_panel) >= 0;
  sound_record_init();
  audio_stream_init();
  sound_init();
}

void s3e_vita_shutdown(void) {
  s3e_vita_clear_file_read_overlay();
  zeroconf_shutdown();

  sound_record_shutdown();
  audio_stream_shutdown();
  sound_shutdown();
  sceDisplaySetFrameBuf(NULL, SCE_DISPLAY_SETBUF_NEXTFRAME);
  if (surface_display_memblock >= 0) {
    sceKernelFreeMemBlock(surface_display_memblock);
    surface_display_memblock = -1;
  } else {
    free(surface_display_buffer);
  }
  surface_display_buffer = NULL;
  surface_display_size = 0;
  surface_gl_mode = 0;
  free(surface_owned_buffer);
  surface_owned_buffer = NULL;
  surface_owned_size = 0;
  surface_ptr = NULL;
  sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_STOP);
}

void *s3eMallocBase(size_t size) {
  BozMemoryThreadState *state = memory_thread_state();
  int active_heap = state->active_heap;
  if (active_heap < 0 || active_heap >= S3E_MEMORY_MAX_HEAPS || !memory_heap_created[active_heap]) {
    memory_error = S3E_MEMORY_ERR_INVALID_STATE;
    return NULL;
  }
  void *ptr = malloc(size ?: 1);
  if (!ptr) {
    memory_error = S3E_MEMORY_ERR_NO_MEM;
  }
  return ptr;
}

void *s3eReallocBase(void *item, size_t newSize) {
  BozMemoryThreadState *state = memory_thread_state();
  int active_heap = state->active_heap;
  if (!item && newSize && (active_heap < 0 || active_heap >= S3E_MEMORY_MAX_HEAPS || !memory_heap_created[active_heap])) {
    memory_error = S3E_MEMORY_ERR_INVALID_STATE;
    return NULL;
  }
  void *ptr = realloc(item, newSize ?: 1);
  if (!ptr && newSize) {
    memory_error = S3E_MEMORY_ERR_NO_MEM;
  }
  return ptr;
}

void s3eFreeBase(void *item) { free(item); }

s3eResult s3eMemorySetUserMemMgr(s3eMemoryUsrMgr *callbacks) {
  BozMemoryThreadState *state = memory_thread_state();
  if (!callbacks) {
    state->user_mem_mgr_active = 0;
    memset(&state->user_mem_mgr, 0, sizeof(state->user_mem_mgr));
    return S3E_RESULT_SUCCESS;
  }

  if (!callbacks->m_Malloc || !callbacks->m_Realloc || !callbacks->m_Free) {
    memory_error = S3E_MEMORY_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }

  state->user_mem_mgr = *callbacks;
  state->user_mem_mgr_active = 1;
  return S3E_RESULT_SUCCESS;
}

int32 s3eMemoryGetInt(s3eMemoryProperty property) {
  BozMemoryThreadState *state = memory_thread_state();
  int heap = state->active_heap;
  if (heap < 0 || heap >= S3E_MEMORY_MAX_HEAPS) {
    heap = 0;
  }

  switch (property) {
  case S3E_MEMORY_HEAP:
    return state->active_heap;
  case S3E_MEMORY_SIZE:
    return memory_heap_size[heap] > 0 ? memory_heap_size[heap] : BOZ_VIRTUAL_RAM_SIZE;
  case S3E_MEMORY_FREE:
  case S3E_MEMORY_LFB:
    return get_free_memory_bytes();
  case S3E_MEMORY_USED:
    return 0;
  case S3E_MEMORY_FLAGS:
    return memory_heap_flags[heap] | (memory_heap_created[heap] ? 0 : S3E_MEMORY_INACTIVE);
  case S3E_MEMORY_PAGE_SIZE:
    return 4096;
  default:
    memory_error = S3E_MEMORY_ERR_PARAM;
    return -1;
  }
}

s3eResult s3eMemorySetInt(s3eMemoryProperty property, int32 value) {
  BozMemoryThreadState *state = memory_thread_state();
  if (property == S3E_MEMORY_HEAP) {
    if (value < 0 || value >= S3E_MEMORY_MAX_HEAPS) {
      memory_error = S3E_MEMORY_ERR_PARAM;
      return S3E_RESULT_ERROR;
    }
    state->active_heap = value;
    return S3E_RESULT_SUCCESS;
  }
  if (property == S3E_MEMORY_FLAGS) {
    memory_error = S3E_MEMORY_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  memory_error = S3E_MEMORY_ERR_PARAM;
  return S3E_RESULT_ERROR;
}

s3eResult s3eMemoryHeapCreate(int32 heapID) {
  if (heapID < 0 || heapID >= S3E_MEMORY_MAX_HEAPS) {
    memory_error = S3E_MEMORY_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  if (memory_heap_created[heapID]) {
    memory_error = S3E_MEMORY_ERR_INVALID_STATE;
    return S3E_RESULT_ERROR;
  }
  memory_heap_created[heapID] = 1;
  memory_heap_flags[heapID] &= ~S3E_MEMORY_INACTIVE;
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eConfigGetString(const char *group, const char *name, char *value) {
  if (!name || !value) {
    config_error = S3E_CONFIG_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }

  if (config_key_forces_zero(name)) {
    strcpy(value, "0");
    config_error = S3E_CONFIG_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  }

  const char *found = config_find(group, name);
  if (!found) {
    config_error = S3E_CONFIG_ERR_NOT_FOUND;
    return S3E_RESULT_ERROR;
  }

  strcpy(value, found);
  config_error = S3E_CONFIG_ERR_NONE;
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eConfigGetInt(const char *group, const char *name, int *value) {
  const char *found;
  int parsed = 0;

  if (!name || !value) {
    config_error = S3E_CONFIG_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }

  if (name && strcasecmp(name, "auEnabled") == 0) {
    *value = 0;
    config_error = S3E_CONFIG_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  }

  if (config_key_forces_zero(name)) {
    *value = 0;
    config_error = S3E_CONFIG_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  }

  found = config_find(group, name);
  if (!found) {
    config_error = S3E_CONFIG_ERR_NOT_FOUND;
    return S3E_RESULT_ERROR;
  }
  if (!config_eval_int_value(found, 0, &parsed)) {
    config_error = S3E_CONFIG_ERR_PARSE;
    return S3E_RESULT_ERROR;
  }

  *value = parsed;
  config_error = S3E_CONFIG_ERR_NONE;
  return S3E_RESULT_SUCCESS;
}

s3eConfigError s3eConfigGetError(void) {
  int error = config_error;
  config_error = S3E_CONFIG_ERR_NONE;
  return error;
}

const char *s3eConfigGetErrorString(void) {
  switch (config_error) {
  case S3E_CONFIG_ERR_NONE:
    return "No Error";
  case S3E_CONFIG_ERR_PARAM:
    return "Invalid parameter";
  case S3E_CONFIG_ERR_NOT_FOUND:
    return "Configuration value not found";
  case S3E_CONFIG_ERR_PARSE:
    return "Configuration value could not be parsed";
  default:
    return "Unknown configuration error";
  }
}

s3eResult s3eConfigGetStringHash(uint32 hash, char *value) {
  if (!value) {
    config_error = S3E_CONFIG_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }

  if (config_hash_forces_zero(hash)) {
    strcpy(value, "0");
    config_error = S3E_CONFIG_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  }

  const BozConfigEntry *entry = config_find_hash(hash);
  if (!entry) {
    config_error = S3E_CONFIG_ERR_NOT_FOUND;
    return S3E_RESULT_ERROR;
  }

  strcpy(value, entry->value);
  config_error = S3E_CONFIG_ERR_NONE;
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eConfigGetIntHash(uint32 hash, int *value) {
  if (!value) {
    config_error = S3E_CONFIG_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }

  if (config_hash_forces_zero(hash)) {
    *value = 0;
    config_error = S3E_CONFIG_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  }

  const BozConfigEntry *entry = config_find_hash(hash);
  if (!entry) {
    config_error = S3E_CONFIG_ERR_NOT_FOUND;
    return S3E_RESULT_ERROR;
  }

  if (strcasecmp(entry->key, "auEnabled") == 0) {
    *value = 0;
    config_error = S3E_CONFIG_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  }

  int parsed = 0;
  if (!config_eval_int_value(entry->value, 0, &parsed)) {
    config_error = S3E_CONFIG_ERR_PARSE;
    return S3E_RESULT_ERROR;
  }

  *value = parsed;
  config_error = S3E_CONFIG_ERR_NONE;
  return S3E_RESULT_SUCCESS;
}

int32 s3eDeviceGetInt(s3eDeviceProperty property) {

  switch (property) {
  case S3E_DEVICE_OS:

    return S3E_OS_ID_ANDROID;
  case S3E_DEVICE_CLASS:
    return S3E_DEVICE_CLASS_ANDROID_GENERIC;
  case S3E_DEVICE_LANGUAGE:
    return s3e_device_language;
  case S3E_DEVICE_STATE:
    return device_state;
  case S3E_DEVICE_FREE_RAM:
  case S3E_DEVICE_MEM_FREE:
    return get_free_memory_bytes();
  case S3E_DEVICE_TOTAL_RAM:
  case S3E_DEVICE_MEM_TOTAL:
    return BOZ_VIRTUAL_RAM_SIZE;
  case S3E_DEVICE_ARCHITECTURE:
    return S3E_DEVICE_ARCHITECTURE_ARM7A;
  case S3E_DEVICE_S3E_VERSION:
    return 0x08060000;
  case S3E_DEVICE_BATTERY_LEVEL:
    return scePowerGetBatteryLifePercent();
  case S3E_DEVICE_EXIT_CODE:
    return exit_code;
  case S3E_DEVICE_FPU:
    return S3E_DEVICE_FPU_NEON;
  case S3E_DEVICE_NUM_CPU_CORES:
    return 4;
  case S3E_DEVICE_RUNTIME:
    return S3E_DEVICE_RUNTIME_DALVIK;
  case S3E_DEVICE_PPI:
  case S3E_DEVICE_PPI_LOGICAL:
    return 220;
  case S3E_DEVICE_APP_HANDLES_BACK_KEY:
  case S3E_DEVICE_APP_EXIT_SUPPORT:
    return 1;
  default:
    return -1;
  }
}

const char *s3eDeviceGetString(s3eDeviceProperty property) {
  switch (property) {
  case S3E_DEVICE_OS:
    return s3e_vita_profile_os();
  case S3E_DEVICE_ID:
    return s3e_vita_profile_device_id();
  case S3E_DEVICE_NAME:
    return s3e_vita_profile_device_name();
  case S3E_DEVICE_UNIQUE_ID:
    return s3e_vita_unique_id();
  case S3E_DEVICE_OS_VERSION:
    return "4.1.2";
  case S3E_DEVICE_ARCHITECTURE:
    return s3e_vita_profile_arch();
  case S3E_DEVICE_SDK_VERSION:
    return "8.6";
  case S3E_DEVICE_LOCALE:
    return s3e_device_locale;
  case S3E_DEVICE_TIMEZONE:
  case S3E_DEVICE_TIMEZONE_STD:
  case S3E_DEVICE_TIMEZONE_DST:
    return "UTC";
  default:
    return "";
  }
}

s3eResult s3eDeviceSetInt(s3eDeviceProperty property, int32 value) {
  if (property == S3E_DEVICE_EXIT_CODE) {
    exit_code = value;
    return S3E_RESULT_SUCCESS;
  }
  if (property == S3E_DEVICE_APP_HANDLES_BACK_KEY) {
    keyboard_enable_app_exit = value ? 1 : 0;
    return S3E_RESULT_SUCCESS;
  }
  return S3E_RESULT_ERROR;
}

s3eResult s3eDeviceRegister(s3eDeviceCallback cbid, s3eCallback fn, void *userdata) {

  return callback_register(device_callbacks, BOZ_MAX_CALLBACKS, cbid, fn, userdata);
}

s3eResult s3eDeviceUnRegister(s3eDeviceCallback cbid, s3eCallback fn) {

  return callback_unregister(device_callbacks, BOZ_MAX_CALLBACKS, cbid, fn);
}

s3eBool s3eDeviceCheckQuitRequest(void) { return quit_requested ? S3E_TRUE : S3E_FALSE; }

void s3eDeviceRequestQuit(void) {
  quit_requested = 1;
  device_state = S3E_DEVICE_STATE_EXITING;
}

void s3eDeviceBacklightOn(void) {}

void s3eDeviceAbort(void *pStack) {
  (void)pStack;
  fatal_error("BOZ called s3eDeviceAbort.");
}

void s3eDeviceExit(int code) {
  exit_code = code;
  quit_requested = 1;
  device_state = S3E_DEVICE_STATE_EXITING;
  sceKernelExitProcess(code);
  while (1) {
    sceKernelDelayThread(1000000);
  }
}

static void clear_keyboard_transition_edges(uint32 *states) {
  for (int key = s3eKeyFirst + 1; key <= s3eKeyLast; key++) {
    states[key] &= S3E_KEY_STATE_DOWN;
  }
}

static void fire_keyboard_key_event(s3eKey key, uint32 pressed) {
  s3eKeyboardEvent event = {key, pressed};

  callback_fire(keyboard_callbacks, BOZ_MAX_CALLBACKS, S3E_KEYBOARD_KEY_EVENT, &event);
}

static int key_should_fire_keyboard_callback(s3eKey key) {
  switch ((int)key) {
  case s3eKeyUp:
  case s3eKeyDown:
  case s3eKeyLeft:
  case s3eKeyRight:
  case s3eKeyOk:
  case s3eKeyBack:
  case s3eKeyLSK:
  case s3eKeyRSK:
  case s3eKeyLS:
  case s3eKeyRS:
  case s3eKeyButton1:
  case s3eKeyButton2:
  case (s3eKey)BOZ_AKEYCODE_BUTTON_A:
  case (s3eKey)BOZ_AKEYCODE_BUTTON_B:
  case (s3eKey)BOZ_AKEYCODE_BUTTON_Y:
  case (s3eKey)BOZ_AKEYCODE_BUTTON_R1:
  case (s3eKey)BOZ_AKEYCODE_BUTTON_START:
  case (s3eKey)BOZ_AKEYCODE_BUTTON_SELECT:
  case s3eKeyEnter:
  case s3eKeyMenu:
    return 1;
  default:
    return 0;
  }
}

static int key_uses_android_repeat(s3eKey key) { return key == s3eKeyLS || key == s3eKeyRS; }

static void clear_all_keyboard_pending_edges(void) { memset(key_pending_edge_state, 0, sizeof(key_pending_edge_state)); }

static void clear_keyboard_repeat(s3eKey key) {
  if (key <= s3eKeyFirst || key > s3eKeyLast) {
    return;
  }
  key_repeat_next_snapshot[key] = 0;
}

static void set_keyboard_pending_edge(s3eKey key, uint32 edge) {
  if (key <= s3eKeyFirst || key > s3eKeyLast) {
    return;
  }

  key_pending_edge_state[key] |= edge;
}

static uint32 keyboard_pending_edge_for_key(s3eKey key) {
  if (key <= s3eKeyFirst || key > s3eKeyLast) {
    return 0;
  }
  return key_pending_edge_state[key] & (S3E_KEY_STATE_PRESSED | S3E_KEY_STATE_RELEASED);
}

static int dead_ops_is_running(void) {
  const uint32 *player_input = (const uint32 *)s3e_vita_runtime_addr(BOZ_DEAD_OPS_PLAYER_INPUT_GLOBAL_ADDR);
  return player_input && *player_input;
}

static void apply_keyboard_repeat_edges(void) {
  /* Dead Ops drops a bomb (R) or starts a boost (L) on every press it sees, so
   * a repeat would spend several of them while the button is held. */
  if (dead_ops_is_running()) {
    return;
  }
  for (int key = s3eKeyFirst + 1; key <= s3eKeyLast; key++) {
    if (!key_uses_android_repeat((s3eKey)key) || !(key_live_state[key] & S3E_KEY_STATE_DOWN) || !key_repeat_next_snapshot[key] ||
        keyboard_snapshot_count < key_repeat_next_snapshot[key]) {
      continue;
    }

    key_live_state[key] |= S3E_KEY_STATE_PRESSED;
    key_state[key] |= S3E_KEY_STATE_PRESSED;
    set_keyboard_pending_edge((s3eKey)key, S3E_KEY_STATE_PRESSED);
    key_repeat_next_snapshot[key] = keyboard_snapshot_count + BOZ_KEY_REPEAT_INTERVAL_SNAPSHOTS;

  }
}

static void snapshot_keyboard_state(void) {
  keyboard_snapshot_count++;
  memcpy(key_state, key_live_state, sizeof(key_state));
  apply_keyboard_repeat_edges();
  for (int key = s3eKeyFirst + 1; key <= s3eKeyLast; key++) {
    key_state[key] |= keyboard_pending_edge_for_key((s3eKey)key);
  }
  clear_all_keyboard_pending_edges();
  clear_keyboard_transition_edges(key_live_state);
}

static void set_key_transition_ex(s3eKey key, int down, int fire_events) {
  if (key <= s3eKeyFirst || key > s3eKeyLast) {
    return;
  }

  uint32 previous = key_live_state[key] & S3E_KEY_STATE_DOWN;
  uint32 transition = fire_events ? (key_live_state[key] & (S3E_KEY_STATE_PRESSED | S3E_KEY_STATE_RELEASED)) : 0;
  key_live_state[key] = transition | (down ? S3E_KEY_STATE_DOWN : 0);
  if (down && !previous) {
    if (!fire_events) {
      return;
    }
    key_live_state[key] |= S3E_KEY_STATE_PRESSED;
    set_keyboard_pending_edge(key, S3E_KEY_STATE_PRESSED);
    if (key_uses_android_repeat(key)) {
      key_repeat_next_snapshot[key] = keyboard_snapshot_count + BOZ_KEY_REPEAT_DELAY_SNAPSHOTS;
    }

  } else if (!down && previous) {
    clear_keyboard_repeat(key);
    if (!fire_events) {
      return;
    }
    key_live_state[key] |= S3E_KEY_STATE_RELEASED;
    set_keyboard_pending_edge(key, S3E_KEY_STATE_RELEASED);

  }
}

static void set_key_transition_state_only(s3eKey key, int down) { set_key_transition_ex(key, down, 0); }

static int read_controller_state(SceCtrlData *ctrl) {
  int result;
  if (!ctrl)
    return -1;
  memset(ctrl, 0, sizeof(*ctrl));
  result = sceCtrlPeekBufferPositiveExt(0, ctrl, 1);
  if (result <= 0)
    result = sceCtrlPeekBufferPositiveExt2(0, ctrl, 1);
  return result;
}

static void update_keyboard_state_ex(const SceCtrlData *ctrl, int fire_events) {
  uint32 buttons = ctrl ? ctrl->buttons : 0;
  int vita_cross = ctrl && ((buttons & SCE_CTRL_CROSS) != 0 || ctrl->cross != 0);
  int vita_circle = ctrl && ((buttons & SCE_CTRL_CIRCLE) != 0 || ctrl->circle != 0);
  int vita_triangle = ctrl && ((buttons & SCE_CTRL_TRIANGLE) != 0 || ctrl->triangle != 0);
  int vita_square = ctrl && ((buttons & SCE_CTRL_SQUARE) != 0 || ctrl->square != 0);
  int vita_l = ctrl && ((buttons & (SCE_CTRL_LTRIGGER | SCE_CTRL_L1)) != 0 || ctrl->lt != 0 || ctrl->l1 != 0);
  int vita_r = ctrl && ((buttons & (SCE_CTRL_RTRIGGER | SCE_CTRL_R1)) != 0 || ctrl->rt != 0 || ctrl->r1 != 0);
  int physical_up = ctrl && ((buttons & SCE_CTRL_UP) != 0 || ctrl->up != 0);
  int physical_down = ctrl && ((buttons & SCE_CTRL_DOWN) != 0 || ctrl->down != 0);
  int physical_left = ctrl && ((buttons & SCE_CTRL_LEFT) != 0 || ctrl->left != 0);
  int physical_right = ctrl && ((buttons & SCE_CTRL_RIGHT) != 0 || ctrl->right != 0);
  int up = physical_up || touch_key_up;
  int down = physical_down || touch_key_down;
  int left = physical_left || touch_key_left;
  int right = physical_right || touch_key_right;

  set_key_transition_ex(s3eKeyUp, up, fire_events);
  set_key_transition_ex(s3eKeyAbsUp, up, fire_events);
  set_key_transition_ex(s3eKeyDown, down, fire_events);
  set_key_transition_ex(s3eKeyAbsDown, down, fire_events);
  set_key_transition_ex(s3eKeyLeft, left, fire_events);
  set_key_transition_ex(s3eKeyAbsLeft, left, fire_events);
  set_key_transition_ex(s3eKeyRight, right, fire_events);
  set_key_transition_ex(s3eKeyAbsRight, right, fire_events);
  /*
   * BOZ selects Xperia Play UI paths from the Android device identity, but
   * still polls Marmalade game-button aliases in parts of the gameplay path.
   */
  set_key_transition_ex(s3eKeyOk, vita_cross, fire_events);
  set_key_transition_ex(s3eKeyAbsOk, vita_cross, fire_events);
  set_key_transition_ex(s3eKeyRSK, 0, fire_events);
  set_key_transition_ex(s3eKeyBack, vita_circle, fire_events);
  set_key_transition_ex(s3eKeyAbsBSK, vita_circle, fire_events);
  set_key_transition_ex(s3eKeyButton1, vita_square, fire_events);
  set_key_transition_ex(s3eKeyButton2, vita_triangle, fire_events);
  set_key_transition_ex(s3eKeyButton3, 0, fire_events);
  set_key_transition_ex(s3eKeyButton4, 0, fire_events);
  set_key_transition_ex(s3eKeyAbsGameA, vita_cross, fire_events);
  set_key_transition_ex(s3eKeyAbsGameB, vita_circle, fire_events);
  set_key_transition_ex(s3eKeyAbsGameC, vita_triangle, fire_events);
  set_key_transition_state_only(s3eKeyAbsGameD, vita_square);
  set_key_transition_ex(s3eKeyW, up, fire_events);
  set_key_transition_ex(s3eKeyA, left, fire_events);
  set_key_transition_ex(s3eKeyS, down, fire_events);
  set_key_transition_ex(s3eKeyD, right, fire_events);
  /*
   * BOZ's Xperia Play input path can compare the physical D-pad against
   * Android keycodes even when it enters through Marmalade's keyboard API.
   */
  set_key_transition_ex(s3eKeyZ, physical_down, fire_events);
  set_key_transition_ex(s3eKeyLS, vita_l, fire_events);
  set_key_transition_ex(s3eKeyRS, vita_r, fire_events);
  set_key_transition_ex(s3eKeyEnter, (buttons & SCE_CTRL_START) != 0, fire_events);
  set_key_transition_ex(s3eKeyMenu, (buttons & SCE_CTRL_SELECT) != 0, fire_events);
}

static void update_keyboard_state(const SceCtrlData *ctrl) { update_keyboard_state_ex(ctrl, 1); }

static void set_keyboard_callback_state(s3eKey key, int down) {
  if (key <= s3eKeyFirst || key > s3eKeyLast || !key_should_fire_keyboard_callback(key)) {
    return;
  }

  uint8 previous = keyboard_callback_down[key] ? 1u : 0u;
  uint8 current = down ? 1u : 0u;
  if (previous == current) {
    return;
  }

  keyboard_callback_down[key] = current;
  fire_keyboard_key_event(key, current);
}

static void dispatch_keyboard_callback_events(const SceCtrlData *ctrl) {
  uint32 buttons = ctrl ? ctrl->buttons : 0;
  int vita_cross = ctrl && ((buttons & SCE_CTRL_CROSS) != 0 || ctrl->cross != 0);
  int vita_circle = ctrl && ((buttons & SCE_CTRL_CIRCLE) != 0 || ctrl->circle != 0);
  int vita_triangle = ctrl && ((buttons & SCE_CTRL_TRIANGLE) != 0 || ctrl->triangle != 0);
  int vita_square = ctrl && ((buttons & SCE_CTRL_SQUARE) != 0 || ctrl->square != 0);
  int vita_l = ctrl && ((buttons & (SCE_CTRL_LTRIGGER | SCE_CTRL_L1)) != 0 || ctrl->lt != 0 || ctrl->l1 != 0);
  int vita_r = ctrl && ((buttons & (SCE_CTRL_RTRIGGER | SCE_CTRL_R1)) != 0 || ctrl->rt != 0 || ctrl->r1 != 0);

  int physical_up = ctrl && ((buttons & SCE_CTRL_UP) != 0 || ctrl->up != 0);
  int physical_down = ctrl && ((buttons & SCE_CTRL_DOWN) != 0 || ctrl->down != 0);
  int physical_left = ctrl && ((buttons & SCE_CTRL_LEFT) != 0 || ctrl->left != 0);
  int physical_right = ctrl && ((buttons & SCE_CTRL_RIGHT) != 0 || ctrl->right != 0);
  int up = physical_up || touch_key_up;
  int down = physical_down || touch_key_down;
  int left = physical_left || touch_key_left;
  int right = physical_right || touch_key_right;

  set_keyboard_callback_state(s3eKeyUp, up);
  set_keyboard_callback_state(s3eKeyDown, down);
  set_keyboard_callback_state(s3eKeyLeft, left);
  set_keyboard_callback_state(s3eKeyRight, right);
  set_keyboard_callback_state(s3eKeyOk, vita_cross);
  set_keyboard_callback_state(s3eKeyBack, vita_circle);
  set_keyboard_callback_state(s3eKeyLSK, 0);
  set_keyboard_callback_state(s3eKeyRSK, 0);
  set_keyboard_callback_state(s3eKeyButton1, vita_square);
  set_keyboard_callback_state(s3eKeyButton2, vita_triangle);
  set_keyboard_callback_state(s3eKeyButton3, 0);
  set_keyboard_callback_state(s3eKeyButton4, 0);
  set_keyboard_callback_state(s3eKeyLS, vita_l);
  set_keyboard_callback_state(s3eKeyRS, vita_r);
  set_keyboard_callback_state(s3eKeyEnter, (buttons & SCE_CTRL_START) != 0);
  set_keyboard_callback_state(s3eKeyMenu, (buttons & SCE_CTRL_SELECT) != 0);
  set_keyboard_callback_state((s3eKey)BOZ_AKEYCODE_BUTTON_A, vita_cross);
  set_keyboard_callback_state((s3eKey)BOZ_AKEYCODE_BUTTON_B, vita_circle);
  set_keyboard_callback_state((s3eKey)BOZ_AKEYCODE_BUTTON_Y, vita_triangle);
  set_keyboard_callback_state((s3eKey)BOZ_AKEYCODE_BUTTON_R1, vita_r);
  set_keyboard_callback_state((s3eKey)BOZ_AKEYCODE_BUTTON_START, (buttons & SCE_CTRL_START) != 0);
  set_keyboard_callback_state((s3eKey)BOZ_AKEYCODE_BUTTON_SELECT, (buttons & SCE_CTRL_SELECT) != 0);
}

static int scale_touch_axis(int value, int min_value, int max_value, int out_max) {
  if (max_value <= min_value) {
    return 0;
  }

  if (value < min_value) {
    value = min_value;
  } else if (value > max_value) {
    value = max_value;
  }

  int64_t numerator = (int64_t)(value - min_value) * out_max;
  int64_t denominator = max_value - min_value;
  return (int)((numerator + denominator / 2) / denominator);
}

static void touch_report_to_pointer_framebuffer(const SceTouchReport *report, int *out_x, int *out_y) {
  int min_x = front_touch_panel_valid ? front_touch_panel.minDispX : 0;
  int min_y = front_touch_panel_valid ? front_touch_panel.minDispY : 0;
  int max_x = front_touch_panel_valid ? front_touch_panel.maxDispX : 1919;
  int max_y = front_touch_panel_valid ? front_touch_panel.maxDispY : 1087;

  *out_x = scale_touch_axis(report->x, min_x, max_x, BOZ_SURFACE_WIDTH - 1);
  *out_y = scale_touch_axis(report->y, min_y, max_y, BOZ_SURFACE_HEIGHT - 1);
}

static int touch_left_stick_zone(int x, int y) { return x < BOZ_SURFACE_WIDTH / 2 && y > BOZ_SURFACE_HEIGHT / 2; }

static void update_touch_virtual_keys(int down, int x, int y) {
  int up = 0;
  int down_key = 0;
  int left = 0;
  int right = 0;
  int in_left_stick = down && touch_left_stick_zone(x, y);
  int center_x = BOZ_SURFACE_WIDTH / 8;
  int center_y = (BOZ_SURFACE_HEIGHT * 3) / 4;
  int deadzone = BOZ_SURFACE_WIDTH / 22;

  if (in_left_stick) {
    int dx = x - center_x;
    int dy = y - center_y;

    left = dx < -deadzone;
    right = dx > deadzone;
    up = dy < -deadzone;
    down_key = dy > deadzone;
  }

  touch_key_up = up;
  touch_key_down = down_key;
  touch_key_left = left;
  touch_key_right = right;
}

static void apply_pointer_virtual_transform(int *x, int *y) {
  if (!pointer_virtual_transform) {
    return;
  }

  int width = pointer_virtual_width > 0 ? pointer_virtual_width : BOZ_SURFACE_WIDTH;
  int height = pointer_virtual_height > 0 ? pointer_virtual_height : BOZ_SURFACE_HEIGHT;
  int64_t rel_x = *x - pointer_virtual_left;
  int64_t rel_y = *y - pointer_virtual_top;
  rel_x = (rel_x * pointer_virtual_scale_x) >> 12;
  rel_y = (rel_y * pointer_virtual_scale_y) >> 12;

  int64_t out_x = rel_x;
  int64_t out_y = rel_y;
  int max_x = width;
  int max_y = height;

  switch (pointer_virtual_rotation) {
  case S3E_SURFACE_BLIT_DIR_ROT90:
    out_x = (int64_t)height - 1 - rel_y;
    out_y = rel_x;
    max_x = height;
    max_y = width;
    break;
  case S3E_SURFACE_BLIT_DIR_ROT180:
    out_x = (int64_t)width - 1 - rel_x;
    out_y = (int64_t)height - 1 - rel_y;
    break;
  case S3E_SURFACE_BLIT_DIR_ROT270:
    out_x = rel_y;
    out_y = (int64_t)width - 1 - rel_x;
    max_x = height;
    max_y = width;
    break;
  case S3E_SURFACE_BLIT_DIR_NORMAL:
  default:
    break;
  }

  if (out_x < 0)
    out_x = 0;
  if (out_y < 0)
    out_y = 0;
  if (out_x >= max_x)
    out_x = max_x - 1;
  if (out_y >= max_y)
    out_y = max_y - 1;

  *x = (int)out_x;
  *y = (int)out_y;
}

static void clamp_pointer_coordinates(int *x, int *y) {
  if (*x < 0)
    *x = 0;
  if (*y < 0)
    *y = 0;
  int max_x = pointer_virtual_transform ? pointer_virtual_width : BOZ_SURFACE_WIDTH;
  int max_y = pointer_virtual_transform ? pointer_virtual_height : BOZ_SURFACE_HEIGHT;
  if (max_x <= 0)
    max_x = BOZ_SURFACE_WIDTH;
  if (max_y <= 0)
    max_y = BOZ_SURFACE_HEIGHT;
  if (*x >= max_x)
    *x = max_x - 1;
  if (*y >= max_y)
    *y = max_y - 1;
}

static void queue_input_event(BozInputEvent event) {
  if (input_event_count >= BOZ_INPUT_EVENT_QUEUE_CAPACITY) {
    return;
  }

  uint32 index = (input_event_head + input_event_count) % BOZ_INPUT_EVENT_QUEUE_CAPACITY;
  input_event_queue[index] = event;
  input_event_count++;
}

static void queue_pointer_motion_event(uint32 sequence, int x, int y, const char *source) {
  BozInputEvent event = {
      BOZ_INPUT_EVENT_POINTER_MOTION, sequence, 0, 0, x, y, -1, source,
  };
  queue_input_event(event);
}

static void queue_pointer_touch_motion_event(uint32 sequence, int touch_id, int x, int y, const char *source) {
  BozInputEvent event = {
      BOZ_INPUT_EVENT_POINTER_TOUCH_MOTION, sequence, touch_id, 0, x, y, -1, source,
  };
  queue_input_event(event);
}

static void queue_pointer_button_event(uint32 sequence, int pressed, int x, int y, const char *source) {
  BozInputEvent event = {
      BOZ_INPUT_EVENT_POINTER_BUTTON, sequence, S3E_POINTER_BUTTON_SELECT, pressed ? 1 : 0, x, y, -1, source,
  };
  queue_input_event(event);
}

static void queue_pointer_touch_event(uint32 sequence, int touch_id, int pressed, int x, int y, const char *source) {
  BozInputEvent event = {
      BOZ_INPUT_EVENT_POINTER_TOUCH, sequence, touch_id, pressed ? 1 : 0, x, y, -1, source,
  };
  queue_input_event(event);
}

static void queue_touchpad_motion_event(uint32 sequence, int touch_id, int x, int y, const char *source) {
  BozInputEvent event = {
      BOZ_INPUT_EVENT_TOUCHPAD_MOTION, sequence, touch_id, 0, x, y, -1, source,
  };
  queue_input_event(event);
}

static void queue_touchpad_event(uint32 sequence, int touch_id, int pressed, int x, int y, const char *source) {
  BozInputEvent event = {
      BOZ_INPUT_EVENT_TOUCHPAD, sequence, touch_id, pressed ? 1 : 0, x, y, -1, source,
  };
  queue_input_event(event);
}

static int dispatch_queued_input_events(void) {
  int event_count = 0;
  while (input_event_count > 0) {
    BozInputEvent event = input_event_queue[input_event_head];
    input_event_head = (input_event_head + 1) % BOZ_INPUT_EVENT_QUEUE_CAPACITY;
    input_event_count--;
    event_count++;

    switch (event.type) {
    case BOZ_INPUT_EVENT_POINTER_MOTION: {
      s3ePointerMotionEvent motion_event = {event.x, event.y, event.pressure};
      callback_fire(pointer_callbacks, BOZ_MAX_CALLBACKS, S3E_POINTER_MOTION_EVENT, &motion_event);
      break;
    }
    case BOZ_INPUT_EVENT_POINTER_TOUCH_MOTION: {
      s3ePointerTouchMotionEvent touch_motion_event = {
          (uint32)event.id,
          event.x,
          event.y,
          event.pressure,
      };
      callback_fire(pointer_callbacks, BOZ_MAX_CALLBACKS, S3E_POINTER_TOUCH_MOTION_EVENT, &touch_motion_event);
      break;
    }
    case BOZ_INPUT_EVENT_POINTER_BUTTON: {
      s3ePointerEvent select_event = {S3E_POINTER_BUTTON_SELECT, (uint32)event.pressed, event.x, event.y, event.pressure};
      callback_fire(pointer_callbacks, BOZ_MAX_CALLBACKS, S3E_POINTER_BUTTON_EVENT, &select_event);
      break;
    }
    case BOZ_INPUT_EVENT_POINTER_TOUCH: {
      s3ePointerTouchEvent touch_event = {
          (uint32)event.id, (uint32)event.pressed, event.x, event.y, event.pressure,
      };
      callback_fire(pointer_callbacks, BOZ_MAX_CALLBACKS, S3E_POINTER_TOUCH_EVENT, &touch_event);
      break;
    }
    case BOZ_INPUT_EVENT_TOUCHPAD_MOTION: {
      BozTouchpadMotionEvent motion_event = {event.id, event.x, event.y};
      callback_fire(touchpad_callbacks, BOZ_MAX_CALLBACKS, S3E_TOUCHPAD_MOTION_EVENT, &motion_event);
      break;
    }
    case BOZ_INPUT_EVENT_TOUCHPAD: {
      BozTouchpadEvent touchpad_event = {
          event.id,
          event.pressed,
          event.x,
          event.y,
      };
      callback_fire(touchpad_callbacks, BOZ_MAX_CALLBACKS, S3E_TOUCHPAD_EVENT, &touchpad_event);
      break;
    }
    default:
      break;
    }
  }
  return event_count;
}

static void dispatch_pointer_update(int down, int new_x, int new_y, const char *source) {
  clamp_pointer_coordinates(&new_x, &new_y);

  if (down && !pointer_event_down) {
    pointer_event_x = new_x;
    pointer_event_y = new_y;
    pointer_event_down = 1;
    pointer_x = new_x;
    pointer_y = new_y;
    pointer_down = 1;
    pointer_state = S3E_POINTER_STATE_PRESSED;
    pointer_press_latched = 1;
    pointer_min_hold_until_ms = now_ms() + BOZ_POINTER_MIN_HOLD_MS;
        queue_pointer_motion_event(input_sequence, new_x, new_y, source);
    queue_pointer_button_event(input_sequence, 1, new_x, new_y, source);
  } else if (!down && pointer_event_down) {
    int release_x = pointer_event_x;
    int release_y = pointer_event_y;
    if (now_ms() < pointer_min_hold_until_ms) {
      pointer_down = 1;
      pointer_state = S3E_POINTER_STATE_DOWN;
      pointer_x = release_x;
      pointer_y = release_y;
      return;
    }
    pointer_event_down = 0;
    pointer_down = 0;
    pointer_state = S3E_POINTER_STATE_RELEASED;
    pointer_release_latched = 1;
    pointer_min_hold_until_ms = 0;
        queue_pointer_button_event(input_sequence, 0, release_x, release_y, source);
    pointer_x = release_x;
    pointer_y = release_y;
  } else if (down && (new_x != pointer_event_x || new_y != pointer_event_y)) {
        pointer_event_x = new_x;
    pointer_event_y = new_y;
    pointer_x = new_x;
    pointer_y = new_y;
    pointer_down = 1;
    pointer_state = S3E_POINTER_STATE_DOWN;
    queue_pointer_motion_event(input_sequence, new_x, new_y, source);
  } else if (down) {
    pointer_x = new_x;
    pointer_y = new_y;
    pointer_down = 1;
    pointer_state = S3E_POINTER_STATE_DOWN;
  } else {
    pointer_down = 0;
    if (!pointer_press_latched && !pointer_release_latched) {
      pointer_state = S3E_POINTER_STATE_UP;
    }
  }
}

static void latch_pointer_poll_state(int down, int new_x, int new_y, const char *source) {
  (void)source;
  clamp_pointer_coordinates(&new_x, &new_y);

  if (down && !pointer_poll_down) {
    if (!pointer_poll_hover_pending && (new_x != pointer_poll_x || new_y != pointer_poll_y)) {
      pointer_poll_hover_pending = 1;
      pointer_poll_x = new_x;
      pointer_poll_y = new_y;
      pointer_x = new_x;
      pointer_y = new_y;
      pointer_down = 0;
      pointer_state = S3E_POINTER_STATE_UP;
      return;
    }
    pointer_poll_hover_pending = 0;
    pointer_poll_down = 1;
    pointer_poll_x = new_x;
    pointer_poll_y = new_y;
    pointer_down = 1;
    pointer_state = S3E_POINTER_STATE_PRESSED;
    pointer_press_latched = 1;
    pointer_min_hold_until_ms = now_ms() + BOZ_POINTER_MIN_HOLD_MS;
  } else if (!down && pointer_poll_hover_pending && !pointer_poll_down) {
    pointer_poll_hover_pending = 0;
    pointer_poll_down = 1;
    pointer_down = 1;
    pointer_state = S3E_POINTER_STATE_PRESSED;
    pointer_press_latched = 1;
    pointer_min_hold_until_ms = now_ms() + BOZ_POINTER_MIN_HOLD_MS;
    pointer_x = pointer_poll_x;
    pointer_y = pointer_poll_y;
    return;
  } else if (!down && pointer_poll_down) {
    if (now_ms() < pointer_min_hold_until_ms) {
      pointer_down = 1;
      pointer_state = S3E_POINTER_STATE_DOWN;
      pointer_x = pointer_poll_x;
      pointer_y = pointer_poll_y;
      return;
    }
    pointer_poll_down = 0;
    pointer_down = 0;
    pointer_state = S3E_POINTER_STATE_RELEASED;
    pointer_release_latched = 1;
    pointer_min_hold_until_ms = 0;
  } else if (down) {
    pointer_poll_hover_pending = 0;
    pointer_poll_down = 1;
    pointer_poll_x = new_x;
    pointer_poll_y = new_y;
    pointer_down = 1;
    pointer_state = S3E_POINTER_STATE_DOWN;
  } else if (!pointer_press_latched && !pointer_release_latched) {
    pointer_poll_hover_pending = 0;
    pointer_poll_down = 0;
    pointer_state = S3E_POINTER_STATE_UP;
  }
  pointer_x = pointer_poll_x;
  pointer_y = pointer_poll_y;
}

static void clamp_touchpad_coordinates(int *x, int *y) {
  if (*x < 0)
    *x = 0;
  if (*y < 0)
    *y = 0;
  if (*x >= BOZ_SURFACE_WIDTH)
    *x = BOZ_SURFACE_WIDTH - 1;
  if (*y >= BOZ_SURFACE_HEIGHT)
    *y = BOZ_SURFACE_HEIGHT - 1;
}

static int touch_within_pointer_stick_zone(int x, int y, int center_x, int center_y) {
  int dx = x - center_x;
  int dy = y - center_y;
  return dx * dx + dy * dy <= BOZ_POINTER_TOUCH_STICK_RADIUS * BOZ_POINTER_TOUCH_STICK_RADIUS;
}

static int front_pointer_touch_id_for_position(int x, int y, const int *pending_touch_down) {
  int touch_id = -1;
  if (touch_within_pointer_stick_zone(x, y, BOZ_POINTER_TOUCH_LEFT_STICK_CENTER_X, BOZ_POINTER_TOUCH_STICK_CENTER_Y)) {
    touch_id = BOZ_POINTER_TOUCH_LEFT_STICK_ID;
  } else if (touch_within_pointer_stick_zone(x, y, BOZ_POINTER_TOUCH_RIGHT_STICK_CENTER_X, BOZ_POINTER_TOUCH_STICK_CENTER_Y)) {
    touch_id = BOZ_POINTER_TOUCH_RIGHT_STICK_ID;
  }

  if (touch_id < 0 || (pending_touch_down && pending_touch_down[touch_id])) {
    return -1;
  }
  return touch_id;
}

static int front_pointer_touch_id_for_active_contact(int x, int y, const int *pending_touch_down) {
  int best_touch_id = -1;
  int best_distance_squared = BOZ_POINTER_TOUCH_CONTINUITY_RADIUS * BOZ_POINTER_TOUCH_CONTINUITY_RADIUS + 1;

  for (int i = 0; i < BOZ_POINTER_TOUCH_MAX_TOUCHES; i++) {
    if (!pointer_touch_down[i] || (pending_touch_down && pending_touch_down[i])) {
      continue;
    }

    int dx = x - pointer_touch_x[i];
    int dy = y - pointer_touch_y[i];
    int distance_squared = dx * dx + dy * dy;
    if (distance_squared < best_distance_squared) {
      best_distance_squared = distance_squared;
      best_touch_id = i;
    }
  }

  return best_touch_id;
}

static int front_pointer_touch_id_for_free_slot(const int *pending_touch_down) {
  for (int i = 0; i < BOZ_POINTER_TOUCH_MAX_TOUCHES; i++) {
    if (!pointer_touch_down[i] && (!pending_touch_down || !pending_touch_down[i])) {
      return i;
    }
  }
  return -1;
}

static int front_pointer_touch_id_for_report(const SceTouchReport *report, int fallback_touch_id) {
  int report_id = report ? (int)report->id : -1;
  for (int i = 0; i < BOZ_POINTER_TOUCH_MAX_TOUCHES; i++) {
    if (pointer_touch_down[i] && pointer_touch_report_id[i] == report_id) {
      return i;
    }
  }
  return fallback_touch_id;
}

static int analog_to_pointer_touch(int axis_x, int axis_y, int deadzone, int center_x, int center_y, int *out_x, int *out_y) {
  if (!out_x || !out_y) {
    return 0;
  }

  int dx = axis_x - 128;
  int dy = axis_y - 128;
  if (dx > -deadzone && dx < deadzone && dy > -deadzone && dy < deadzone) {
    return 0;
  }

  *out_x = center_x + (dx * BOZ_POINTER_TOUCH_STICK_RADIUS) / 128;
  *out_y = center_y + (dy * BOZ_POINTER_TOUCH_STICK_RADIUS) / 128;
  clamp_pointer_coordinates(out_x, out_y);
  return 1;
}

static int left_analog_to_pointer_touch(const SceCtrlData *ctrl, int *out_x, int *out_y) {
  if (!ctrl) {
    return 0;
  }
  return analog_to_pointer_touch((int)ctrl->lx, (int)ctrl->ly, BOZ_LEFT_STICK_DEADZONE, BOZ_POINTER_TOUCH_LEFT_STICK_CENTER_X, BOZ_POINTER_TOUCH_STICK_CENTER_Y,
                                 out_x, out_y);
}

static int right_analog_to_pointer_touch(const SceCtrlData *ctrl, int *out_x, int *out_y) {
  if (!ctrl) {
    return 0;
  }
  return analog_to_pointer_touch((int)ctrl->rx, (int)ctrl->ry, BOZ_RIGHT_STICK_DEADZONE, BOZ_POINTER_TOUCH_RIGHT_STICK_CENTER_X,
                                 BOZ_POINTER_TOUCH_STICK_CENTER_Y, out_x, out_y);
}

static void dispatch_pointer_touch_update(int touch_id, int down, int new_x, int new_y, int report_id, int suppress_generic, const char *source) {
  if (touch_id < 0 || touch_id >= BOZ_POINTER_TOUCH_MAX_TOUCHES) {
    return;
  }

  clamp_pointer_coordinates(&new_x, &new_y);

  if (down && !pointer_touch_down[touch_id]) {
        pointer_touch_x[touch_id] = new_x;
    pointer_touch_y[touch_id] = new_y;
    pointer_touch_down[touch_id] = 1;
    pointer_touch_report_id[touch_id] = report_id;
    pointer_touch_suppress_generic[touch_id] = suppress_generic ? 1 : 0;
    queue_pointer_touch_motion_event(input_sequence, touch_id, new_x, new_y, source);
    queue_pointer_touch_event(input_sequence, touch_id, 1, new_x, new_y, source);
  } else if (!down && pointer_touch_down[touch_id]) {
    int release_x = pointer_touch_x[touch_id];
    int release_y = pointer_touch_y[touch_id];
        pointer_touch_down[touch_id] = 0;
    pointer_touch_report_id[touch_id] = -1;
    pointer_touch_suppress_generic[touch_id] = 0;
    queue_pointer_touch_event(input_sequence, touch_id, 0, release_x, release_y, source);
  } else if (down && (new_x != pointer_touch_x[touch_id] || new_y != pointer_touch_y[touch_id])) {
        pointer_touch_x[touch_id] = new_x;
    pointer_touch_y[touch_id] = new_y;
    pointer_touch_report_id[touch_id] = report_id;
    pointer_touch_suppress_generic[touch_id] = suppress_generic ? 1 : 0;
    queue_pointer_touch_motion_event(input_sequence, touch_id, new_x, new_y, source);
  } else if (down) {
    pointer_touch_report_id[touch_id] = report_id;
    pointer_touch_suppress_generic[touch_id] = suppress_generic ? 1 : 0;
  }
}

static void dispatch_touchpad_update(int touch_id, int down, int new_x, int new_y, const char *source) {
  if (touch_id < 0 || touch_id >= BOZ_TOUCHPAD_MAX_TOUCHES) {
    return;
  }

  clamp_touchpad_coordinates(&new_x, &new_y);
  int source_is_front = source && strcmp(source, "front-touch") == 0;

  if (down && touchpad_down[touch_id] && touchpad_front_owned[touch_id] != source_is_front) {
        queue_touchpad_event(input_sequence, touch_id, 0, touchpad_x[touch_id], touchpad_y[touch_id], source);
    touchpad_down[touch_id] = 0;
    touchpad_front_owned[touch_id] = 0;
  }

  if (down && !touchpad_down[touch_id]) {
    touchpad_down[touch_id] = 1;
    touchpad_front_owned[touch_id] = source_is_front;
        queue_touchpad_motion_event(input_sequence, touch_id, new_x, new_y, source);
        queue_touchpad_event(input_sequence, touch_id, 1, new_x, new_y, source);
  } else if (!down && touchpad_down[touch_id]) {
    touchpad_down[touch_id] = 0;
    touchpad_front_owned[touch_id] = 0;
        queue_touchpad_event(input_sequence, touch_id, 0, touchpad_x[touch_id], touchpad_y[touch_id], source);
  } else if (down && (new_x != touchpad_x[touch_id] || new_y != touchpad_y[touch_id])) {
        queue_touchpad_motion_event(input_sequence, touch_id, new_x, new_y, source);
  }

  touchpad_x[touch_id] = new_x;
  touchpad_y[touch_id] = new_y;
}

static int left_analog_to_touchpad(const SceCtrlData *ctrl, int *out_x, int *out_y) {
  if (!ctrl) {
    return 0;
  }

  int dx = (int)ctrl->lx - 128;
  int dy = (int)ctrl->ly - 128;
  if (dx > -BOZ_LEFT_STICK_DEADZONE && dx < BOZ_LEFT_STICK_DEADZONE && dy > -BOZ_LEFT_STICK_DEADZONE && dy < BOZ_LEFT_STICK_DEADZONE) {
    return 0;
  }

  *out_x = BOZ_LEFT_STICK_CENTER_X + (dx * BOZ_LEFT_STICK_CENTER_X) / 128;
  *out_y = BOZ_LEFT_STICK_CENTER_Y + (dy * BOZ_LEFT_STICK_CENTER_Y) / 128;
  clamp_touchpad_coordinates(out_x, out_y);
  return 1;
}

static int right_analog_to_touchpad(const SceCtrlData *ctrl, int *out_x, int *out_y) {
  if (!ctrl) {
    return 0;
  }

  int dx = (int)ctrl->rx - 128;
  int dy = (int)ctrl->ry - 128;
  if (dx > -BOZ_RIGHT_STICK_DEADZONE && dx < BOZ_RIGHT_STICK_DEADZONE && dy > -BOZ_RIGHT_STICK_DEADZONE && dy < BOZ_RIGHT_STICK_DEADZONE) {
    return 0;
  }

  *out_x = BOZ_RIGHT_STICK_CENTER_X + (dx * BOZ_SURFACE_WIDTH) / 1024;
  *out_y = BOZ_RIGHT_STICK_CENTER_Y + (dy * BOZ_SURFACE_HEIGHT) / 1024;
  clamp_touchpad_coordinates(out_x, out_y);
  return 1;
}

static void sample_input_state(const SceCtrlData *ctrl, int update_pointer, int queue_events) {
  input_sequence++;
  if (update_pointer) {
    pointer_press_latched = 0;
    pointer_release_latched = 0;
  }

  SceTouchData touch;
  memset(&touch, 0, sizeof(touch));
  int touch_result = update_pointer ? sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) : 0;

  int touch_down = update_pointer && touch.reportNum > 0;
  int down = touch_down;
  int screen_x = pointer_x;
  int screen_y = pointer_y;
  int new_x = pointer_x;
  int new_y = pointer_y;
  int left_touchpad_event_down = 0;
  int left_touchpad_event_x = touchpad_x[BOZ_TOUCHPAD_LEFT_TOUCH_ID];
  int left_touchpad_event_y = touchpad_y[BOZ_TOUCHPAD_LEFT_TOUCH_ID];
  int right_touchpad_event_down = 0;
  int right_touchpad_event_x = touchpad_x[BOZ_TOUCHPAD_RIGHT_TOUCH_ID];
  int right_touchpad_event_y = touchpad_y[BOZ_TOUCHPAD_RIGHT_TOUCH_ID];
  const char *source = "front-touch";
  const char *pointer_touch_source = "front-touch";
  const char *left_touchpad_source = "left-analog";
  const char *right_touchpad_source = "right-analog";
  int previous_reports = previous_touch.reportNum;
  int pointer_touch_event_down[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {0};
  int pointer_touch_event_x[BOZ_POINTER_TOUCH_MAX_TOUCHES];
  int pointer_touch_event_y[BOZ_POINTER_TOUCH_MAX_TOUCHES];
  int pointer_touch_event_report_id[BOZ_POINTER_TOUCH_MAX_TOUCHES];
  int pointer_touch_event_suppress_generic[BOZ_POINTER_TOUCH_MAX_TOUCHES];

  for (int i = 0; i < BOZ_POINTER_TOUCH_MAX_TOUCHES; i++) {
    pointer_touch_event_x[i] = pointer_touch_x[i];
    pointer_touch_event_y[i] = pointer_touch_y[i];
    pointer_touch_event_report_id[i] = -1;
    pointer_touch_event_suppress_generic[i] = 0;
  }

  if (touch_down) {
    int report_count = (int)touch.reportNum;
    int max_reports = (int)(sizeof(touch.report) / sizeof(touch.report[0]));
    if (report_count > max_reports) {
      report_count = max_reports;
    }

    for (int i = 0; i < report_count; i++) {
      int report_x = pointer_x;
      int report_y = pointer_y;
      int touch_x;
      int touch_y;
      touch_report_to_pointer_framebuffer(&touch.report[i], &report_x, &report_y);
      touch_x = report_x;
      touch_y = report_y;
      apply_pointer_virtual_transform(&touch_x, &touch_y);
      clamp_pointer_coordinates(&touch_x, &touch_y);

      int pointer_touch_id = front_pointer_touch_id_for_report(&touch.report[i], -1);
      if (pointer_touch_id < 0) {
        pointer_touch_id = front_pointer_touch_id_for_active_contact(touch_x, touch_y, pointer_touch_event_down);
      }
      if (pointer_touch_id < 0) {
        pointer_touch_id = front_pointer_touch_id_for_position(touch_x, touch_y, pointer_touch_event_down);
      }
      if (pointer_touch_id < 0) {
        pointer_touch_id = front_pointer_touch_id_for_free_slot(pointer_touch_event_down);
      }
      int report_suppresses_generic = 0;
      if (i == 0) {
        screen_x = report_x;
        screen_y = report_y;
        new_x = touch_x;
        new_y = touch_y;
      }

      if (pointer_touch_id >= 0 && pointer_touch_id < BOZ_POINTER_TOUCH_MAX_TOUCHES) {
        pointer_touch_event_x[pointer_touch_id] = touch_x;
        pointer_touch_event_y[pointer_touch_id] = touch_y;
        pointer_touch_event_report_id[pointer_touch_id] = (int)touch.report[i].id;
        pointer_touch_event_suppress_generic[pointer_touch_id] = report_suppresses_generic;
        pointer_touch_event_down[pointer_touch_id] = 1;
      }

          }
    right_analog_pointer_active = 0;
  } else {
    if (previous_touch.reportNum > 0) {
      for (int i = 0; i < BOZ_POINTER_TOUCH_MAX_TOUCHES; i++) {
        analog_pointer_touch_slot[i] = -1;
      }
      right_analog_pointer_active = 0;
    } else {
      if (s3e_vita_touchpad_extension_enabled()) {
        left_touchpad_event_down = left_analog_to_touchpad(ctrl, &left_touchpad_event_x, &left_touchpad_event_y);
        right_touchpad_event_down = right_analog_to_touchpad(ctrl, &right_touchpad_event_x, &right_touchpad_event_y);
        right_analog_pointer_active = left_touchpad_event_down || right_touchpad_event_down;
      } else {
        pointer_touch_source = "physical-analog";
        int analog_pointer_down[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {0};
        int analog_pointer_x[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {
            pointer_touch_x[BOZ_POINTER_TOUCH_LEFT_STICK_ID],
            pointer_touch_x[BOZ_POINTER_TOUCH_RIGHT_STICK_ID],
        };
        int analog_pointer_y[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {
            pointer_touch_y[BOZ_POINTER_TOUCH_LEFT_STICK_ID],
            pointer_touch_y[BOZ_POINTER_TOUCH_RIGHT_STICK_ID],
        };
        int analog_pointer_claimed[BOZ_POINTER_TOUCH_MAX_TOUCHES] = {0};

        analog_pointer_down[BOZ_POINTER_TOUCH_LEFT_STICK_ID] =
            left_analog_to_pointer_touch(ctrl, &analog_pointer_x[BOZ_POINTER_TOUCH_LEFT_STICK_ID], &analog_pointer_y[BOZ_POINTER_TOUCH_LEFT_STICK_ID]);
        analog_pointer_down[BOZ_POINTER_TOUCH_RIGHT_STICK_ID] =
            right_analog_to_pointer_touch(ctrl, &analog_pointer_x[BOZ_POINTER_TOUCH_RIGHT_STICK_ID], &analog_pointer_y[BOZ_POINTER_TOUCH_RIGHT_STICK_ID]);

        for (int logical_id = 0; logical_id < BOZ_POINTER_TOUCH_MAX_TOUCHES; logical_id++) {
          int slot = analog_pointer_touch_slot[logical_id];
          if (!analog_pointer_down[logical_id]) {
            analog_pointer_touch_slot[logical_id] = -1;
            continue;
          }
          if (slot < 0 || slot >= BOZ_POINTER_TOUCH_MAX_TOUCHES || analog_pointer_claimed[slot]) {
            analog_pointer_touch_slot[logical_id] = -1;
            continue;
          }

          pointer_touch_event_x[slot] = analog_pointer_x[logical_id];
          pointer_touch_event_y[slot] = analog_pointer_y[logical_id];
          pointer_touch_event_report_id[slot] = -1;
          pointer_touch_event_suppress_generic[slot] = 0;
          pointer_touch_event_down[slot] = 1;
          analog_pointer_claimed[slot] = 1;
        }

        for (int logical_id = 0; logical_id < BOZ_POINTER_TOUCH_MAX_TOUCHES; logical_id++) {
          if (!analog_pointer_down[logical_id] || analog_pointer_touch_slot[logical_id] >= 0) {
            continue;
          }

          int preferred_slot = logical_id;
          int assigned_slot = -1;
          if (!analog_pointer_claimed[preferred_slot] && !pointer_touch_down[preferred_slot]) {
            assigned_slot = preferred_slot;
          } else {
            for (int slot = 0; slot < BOZ_POINTER_TOUCH_MAX_TOUCHES; slot++) {
              if (!analog_pointer_claimed[slot] && !pointer_touch_down[slot]) {
                assigned_slot = slot;
                break;
              }
            }
          }
          if (assigned_slot < 0) {
            continue;
          }

          analog_pointer_touch_slot[logical_id] = assigned_slot;
          pointer_touch_event_x[assigned_slot] = analog_pointer_x[logical_id];
          pointer_touch_event_y[assigned_slot] = analog_pointer_y[logical_id];
          pointer_touch_event_report_id[assigned_slot] = -1;
          pointer_touch_event_suppress_generic[assigned_slot] = 0;
          pointer_touch_event_down[assigned_slot] = 1;
          analog_pointer_claimed[assigned_slot] = 1;
        }

        right_analog_pointer_active = pointer_touch_event_down[BOZ_POINTER_TOUCH_LEFT_STICK_ID] || pointer_touch_event_down[BOZ_POINTER_TOUCH_RIGHT_STICK_ID];
      }
    }
  }

  update_touch_virtual_keys(0, screen_x, screen_y);

  int raw_x = touch_down ? touch.report[0].x : -1;
  int raw_y = touch_down ? touch.report[0].y : -1;
  int pointer_down_for_generic = down;

  if (update_pointer && queue_events) {
    dispatch_pointer_update(pointer_down_for_generic, new_x, new_y, source);
  } else if (update_pointer) {
    latch_pointer_poll_state(pointer_down_for_generic, new_x, new_y, source);
  }

  if (update_pointer && queue_events) {
    for (int pointer_touch_id = 0; pointer_touch_id < BOZ_POINTER_TOUCH_MAX_TOUCHES; pointer_touch_id++) {
      if (pointer_touch_event_down[pointer_touch_id] || pointer_touch_down[pointer_touch_id]) {
        dispatch_pointer_touch_update(pointer_touch_id, pointer_touch_event_down[pointer_touch_id], pointer_touch_event_x[pointer_touch_id],
                                      pointer_touch_event_y[pointer_touch_id], pointer_touch_event_report_id[pointer_touch_id],
                                      pointer_touch_event_suppress_generic[pointer_touch_id], pointer_touch_source);
      }
    }
  }

  input_snapshot.sequence = input_sequence;
  input_snapshot.touch_result = touch_result;
  input_snapshot.touch_down = touch_down;
  input_snapshot.previous_reports = previous_reports;
  input_snapshot.raw_x = raw_x;
  input_snapshot.raw_y = raw_y;
  input_snapshot.pointer_x = new_x;
  input_snapshot.pointer_y = new_y;
  input_snapshot.pointer_down = pointer_down;
  input_snapshot.pointer_state = pointer_state;
  input_snapshot.left_touchpad_down = left_touchpad_event_down;
  input_snapshot.left_touchpad_x = left_touchpad_event_x;
  input_snapshot.left_touchpad_y = left_touchpad_event_y;
  input_snapshot.right_touchpad_down = right_touchpad_event_down;
  input_snapshot.right_touchpad_x = right_touchpad_event_x;
  input_snapshot.right_touchpad_y = right_touchpad_event_y;

  if (queue_events && (left_touchpad_event_down || touchpad_down[BOZ_TOUCHPAD_LEFT_TOUCH_ID])) {
    dispatch_touchpad_update(BOZ_TOUCHPAD_LEFT_TOUCH_ID, left_touchpad_event_down, left_touchpad_event_x, left_touchpad_event_y, left_touchpad_source);
  }
  if (queue_events && (right_touchpad_event_down || touchpad_down[BOZ_TOUCHPAD_RIGHT_TOUCH_ID])) {
    dispatch_touchpad_update(BOZ_TOUCHPAD_RIGHT_TOUCH_ID, right_touchpad_event_down, right_touchpad_event_x, right_touchpad_event_y, right_touchpad_source);
  }
  if (update_pointer && queue_events) {
    previous_touch = touch;
  }
}

static void update_accelerometer_state(void) {
  if (!accelerometer_active) {
    return;
  }

  SceMotionSensorState sensor;
  memset(&sensor, 0, sizeof(sensor));
  if (sceMotionGetSensorState(&sensor, 1) >= 0) {
    accelerometer_x = (int)(sensor.accelerometer.x * 1000.0f);
    accelerometer_y = (int)(sensor.accelerometer.y * 1000.0f);
    accelerometer_z = (int)(sensor.accelerometer.z * 1000.0f);
  }
}

static int pump_timers(void) {
  uint64 now = now_ms();
  int event_count = 0;
  for (int i = 0; i < BOZ_MAX_TIMERS; i++) {
    if (timers[i].active && now >= timers[i].due_ms) {
      s3eCallback fn = timers[i].fn;
      void *user_data = timers[i].user_data;
      timers[i].active = 0;
      if (fn) {
        fn(NULL, user_data);
        event_count++;
      }
    }
  }
  return event_count;
}

static int socket_sce_ready(int fd, int want_read, int want_write, int *read_ready, int *write_ready) {
  *read_ready = 0;
  *write_ready = 0;
  if (!ensure_sce_net()) {
    return -1;
  }

  int eid = sceNetEpollCreate("boz_s3e_epoll", 0);
  if (eid < 0) {
    set_socket_error_from_sce_result(eid);

    return -1;
  }

  SceNetEpollEvent event;
  memset(&event, 0, sizeof(event));
  if (want_read) {
    event.events |= SCE_NET_EPOLLIN;
  }
  if (want_write) {
    event.events |= SCE_NET_EPOLLOUT;
  }
  event.events |= SCE_NET_EPOLLERR | SCE_NET_EPOLLHUP;
  event.data.fd = fd;

  int result = sceNetEpollControl(eid, SCE_NET_EPOLL_CTL_ADD, fd, &event);
  if (result < 0) {
    set_socket_error_from_sce_result(result);

    sceNetEpollDestroy(eid);
    return -1;
  }

  SceNetEpollEvent ready;
  memset(&ready, 0, sizeof(ready));
  result = sceNetEpollWait(eid, &ready, 1, 0);
  if (result < 0) {
    set_socket_error_from_sce_result(result);

    sceNetEpollDestroy(eid);
    return -1;
  }

  if (result > 0) {
    *read_ready = want_read && (ready.events & (SCE_NET_EPOLLIN | SCE_NET_EPOLLERR | SCE_NET_EPOLLHUP));
    *write_ready = want_write && (ready.events & (SCE_NET_EPOLLOUT | SCE_NET_EPOLLERR | SCE_NET_EPOLLHUP));
  } else if (want_read) {
    char probe;
    int probe_result = sceNetRecv(fd, &probe, sizeof(probe), SCE_NET_MSG_PEEK | SCE_NET_MSG_DONTWAIT);
    if (probe_result >= 0) {
      *read_ready = 1;

      result = 1;
    } else {
      int probe_error = sce_net_errno_value(probe_result);
      if (!sce_socket_error_is_async(probe_error)) {
        *read_ready = 1;

        result = 1;
      }
    }
  }

  sceNetEpollDestroy(eid);
  return result;
}

static int socket_connect_status(s3eSocket *sock, s3eResult *out_result) {
  int error = 0;
  unsigned int error_len = sizeof(error);
  int result = sceNetGetsockopt(sock->fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_ERROR, &error, &error_len);
  if (result < 0) {
    set_socket_error_from_sce_result(result);
    *out_result = S3E_RESULT_ERROR;

    return -1;
  }

  if (sce_socket_error_is_connected(error)) {
    socket_error = S3E_SOCKET_ERR_NONE;
    *out_result = S3E_RESULT_SUCCESS;
    return 1;
  }
  if (sce_socket_error_is_async(error)) {
    socket_error = S3E_SOCKET_ERR_INPROGRESS;
    return 0;
  }
  if (error) {
    set_socket_error_from_sce_code(error);
    *out_result = S3E_RESULT_ERROR;

    return -1;
  }
  *out_result = S3E_RESULT_SUCCESS;
  return 1;
}

static int pump_socket_callbacks(void) {
  int event_count = 0;
  for (unsigned i = 0; i < sizeof(socket_list) / sizeof(socket_list[0]); i++) {
    s3eSocket *sock = socket_list[i];
    if (!valid_socket(sock)) {
      continue;
    }

    int want_read = sock->readable != NULL;
    int want_write = sock->writable != NULL || sock->connect_cb != NULL;
    int read_ready = 0;
    int write_ready = 0;
    int ready_result = 0;
    if (want_read && sock->http_eof_pending) {
      read_ready = 1;
      ready_result = 1;
    }
    if (want_write || (want_read && !read_ready)) {
      int sce_read_ready = 0;
      int sce_write_ready = 0;
      int sce_result = socket_sce_ready(sock->fd, want_read && !read_ready, want_write, &sce_read_ready, &sce_write_ready);
      if (sce_result > 0) {
        ready_result = sce_result;
        read_ready = read_ready || sce_read_ready;
        write_ready = sce_write_ready;
      }
    }
    if ((!want_read && !want_write) || ready_result <= 0) {
      continue;
    }

    if (read_ready && sock->readable) {
      s3eSocketCallbackFn cb = sock->readable;
      void *system = sock->readable_system_data;
      void *user = sock->readable_user_data;
      sock->readable = NULL;
      sock->readable_system_data = NULL;
      sock->readable_user_data = NULL;
      cb(sock, system, user);
      event_count++;
      if (socket_list[i] != sock) {
        continue;
      }
    }

    if (write_ready && sock->connect_cb) {
      s3eResult result = S3E_RESULT_ERROR;
      int status = socket_connect_status(sock, &result);
      if (status == 0) {
        continue;
      }
      s3eSocketCallbackFn cb = sock->connect_cb;
      void *user = sock->connect_user_data;
      sock->connect_cb = NULL;
      sock->connect_user_data = NULL;

      cb(sock, &result, user);
      event_count++;
      if (socket_list[i] != sock) {
        continue;
      }
      if (status < 0) {
        sock->writable = NULL;
        sock->writable_system_data = NULL;
        sock->writable_user_data = NULL;
        continue;
      }
    }

    if (write_ready && sock->writable) {
      s3eSocketCallbackFn cb = sock->writable;
      void *system = sock->writable_system_data;
      void *user = sock->writable_user_data;
      sock->writable = NULL;
      sock->writable_system_data = NULL;
      sock->writable_user_data = NULL;

      cb(sock, system, user);
      event_count++;
    }
  }
  return event_count;
}

static int pump_inet_lookup(void) {
  if (!inet_lookup.pending) {
    return 0;
  }

  s3eCallback callback = inet_lookup.callback;
  void *user_data = inet_lookup.user_data;
  s3eInetAddress *address = inet_lookup.address;
  int succeeded = inet_lookup.succeeded;
  memset(&inet_lookup, 0, sizeof(inet_lookup));
  socket_error = succeeded ? S3E_SOCKET_ERR_NONE : S3E_SOCKET_ERR_UNKNOWN_HOST;

  callback(succeeded ? address : NULL, user_data);

  return 1;
}

static void boz_delay_thread_us(uint64 us) {
  if (us == 0) {
    us = 1;
  } else if (us > UINT_MAX) {
    us = UINT_MAX;
  }
  sceKernelDelayThread((SceUInt)us);
}

static void boz_delay_thread_ms(int32 ms) {
  if (ms == S3E_DEVICE_YIELD_FOREVER) {
    boz_delay_thread_us(1000);
  } else if (ms > 0) {
    boz_delay_thread_us((uint64)(uint32)ms * 1000);
  } else {
    boz_delay_thread_us(1);
  }
}

int s3e_vita_pump(int32 wait_ms) {
  if (wait_ms == S3E_DEVICE_YIELD_NO_CALLBACKS) {
    boz_delay_thread_us(1);
    return 0;
  }

  if (boz_manager_singleton_is_transient()) {
    int event_count = 0;
    boz_delay_thread_ms(wait_ms);
    event_count += pump_timers();
    event_count += pump_inet_lookup();
    event_count += pump_socket_callbacks();
    event_count += pump_zeroconf();
    return event_count;
  }

  int event_count = 0;
  SceCtrlData ctrl;
  int ctrl_result = read_controller_state(&ctrl);
  if (ctrl_result <= 0) {
    ctrl = previous_ctrl;
  }
  sample_input_state(&ctrl, 1, 1);
  dispatch_keyboard_callback_events(&ctrl);
  update_accelerometer_state();
  event_count += dispatch_queued_input_events();
  event_count += pump_timers();
  event_count += pump_inet_lookup();
  event_count += pump_socket_callbacks();
  event_count += pump_zeroconf();
  pump_sound_callbacks();
  if (audio_take_stop_pending()) {
    event_count += audio_fire_stop_callback();
  }
  previous_ctrl = ctrl;

  if (wait_ms == S3E_DEVICE_YIELD_FOREVER) {
    boz_delay_thread_us(1000);
  } else if (wait_ms > 0) {
    boz_delay_thread_ms(wait_ms);
  }
  return event_count;
}

int64 s3eDeviceYield(int32 ms) {

  s3e_vita_pump(ms);
  return (int64)now_ms();
}

void s3eDeviceYieldUntilEvent(int32 ms) {
  if (quit_requested) {
    s3e_vita_pump(0);
    return;
  }

  int wait_forever = ms == 0 || ms == S3E_DEVICE_YIELD_FOREVER;
  uint64 deadline_ms = wait_forever || ms < 0 ? 0 : now_ms() + (uint32)ms;
  while (!quit_requested) {
    if (s3e_vita_pump(0) > 0) {
      return;
    }
    if (!wait_forever) {
      if (ms < 0 || now_ms() >= deadline_ms) {
        return;
      }
    }
    boz_delay_thread_us(1000);
  }
  s3e_vita_pump(0);
}

s3eResult s3eKeyboardRegister(s3eKeyboardCallback cbid, s3eCallback fn, void *userdata) {
    return callback_register(keyboard_callbacks, BOZ_MAX_CALLBACKS, cbid, fn, userdata);
}

s3eResult s3eKeyboardUnRegister(s3eKeyboardCallback cbid, s3eCallback fn) { return callback_unregister(keyboard_callbacks, BOZ_MAX_CALLBACKS, cbid, fn); }

static int normalize_keyboard_query_key(uint32 raw_key, s3eKey *normalized_key) {
  uint32 low_key = raw_key & 0xffu;
  if ((raw_key & BOZ_XPERIA_KEY_MASK) == BOZ_XPERIA_KEY_PREFIX ||
      (raw_key >= BOZ_ENCODED_KEY_MIN && raw_key <= BOZ_ENCODED_KEY_MAX && low_key > (uint32)s3eKeyFirst && low_key <= (uint32)s3eKeyLast)) {
    raw_key = low_key;
  }

  if (!normalized_key || raw_key <= (uint32)s3eKeyFirst || raw_key > (uint32)s3eKeyLast) {
    return 0;
  }

  *normalized_key = (s3eKey)raw_key;
  return 1;
}

static uint32 keyboard_current_state_for_key(s3eKey key) {
  if (key <= s3eKeyFirst || key > s3eKeyLast) {
    return 0;
  }

  uint32 state = key_state[key] | key_live_state[key] | keyboard_pending_edge_for_key(key);
  if (key_live_state[key] & S3E_KEY_STATE_DOWN) {
    state |= S3E_KEY_STATE_DOWN;
  } else {
    state &= ~S3E_KEY_STATE_DOWN;
  }
  return state;
}

static uint32 keyboard_latched_state_for_key(s3eKey key) {
  if (key >= s3eKeyAbsGameA && key <= s3eKeyAbsBSK) {
    uint32 state = keyboard_current_state_for_key(key);
    for (size_t i = 0; i < sizeof(keyboard_abstract_aliases) / sizeof(keyboard_abstract_aliases[0]); i++) {
      if (keyboard_abstract_aliases[i].abstract_key == key) {
        s3eKey physical_key = keyboard_abstract_aliases[i].physical_key;
        state |= keyboard_current_state_for_key(physical_key);
      }
    }
    return state;
  }
  return keyboard_current_state_for_key(key);
}

static uint32 keyboard_raw_query_alias_state(uint32 raw_key) {
  uint32 state = 0;
  for (size_t i = 0; i < sizeof(keyboard_raw_query_aliases) / sizeof(keyboard_raw_query_aliases[0]); i++) {
    if (keyboard_raw_query_aliases[i].raw_key == raw_key) {
      state |= keyboard_latched_state_for_key(keyboard_raw_query_aliases[i].physical_key);
    }
  }
  return state;
}

int32 s3eKeyboardGetState(uint32 raw_key) {
  s3eKey key = s3eKeyFirst;
  uint32 state = keyboard_raw_query_alias_state(raw_key);
  int normalized = normalize_keyboard_query_key(raw_key, &key);
  if (!normalized && !state) {
    return 0;
  }

  if (normalized) {
    state |= keyboard_raw_query_alias_state((uint32)key);
    state |= keyboard_latched_state_for_key(key);
  }
  return (int32)state;
}

s3eKey s3eKeyboardAnyKey(void) {
  for (int key = 1; key <= s3eKeyLast; key++) {
    if ((key_state[key] | keyboard_pending_edge_for_key((s3eKey)key)) & S3E_KEY_STATE_PRESSED) {
      return (s3eKey)key;
    }
  }
  return s3eKeyFirst;
}

void s3eKeyboardClearState(void) {
  memset(key_state, 0, sizeof(key_state));
  memset(key_live_state, 0, sizeof(key_live_state));
  memset(key_pending_edge_state, 0, sizeof(key_pending_edge_state));
  memset(key_repeat_next_snapshot, 0, sizeof(key_repeat_next_snapshot));
}

s3eResult s3eKeyboardUpdate(void) {
  SceCtrlData ctrl;
  int ctrl_result = read_controller_state(&ctrl);
  if (ctrl_result <= 0) {
    ctrl = previous_ctrl;
  }
  sample_input_state(&ctrl, 1, 1);
  update_keyboard_state(&ctrl);
  update_accelerometer_state();
  dispatch_queued_input_events();
  pump_timers();
  pump_inet_lookup();
  pump_socket_callbacks();
  pump_zeroconf();
  pump_sound_callbacks();
  if (audio_take_stop_pending()) {
    audio_fire_stop_callback();
  }
  previous_ctrl = ctrl;
  snapshot_keyboard_state();
  return S3E_RESULT_SUCCESS;
}

int32 s3eKeyboardGetInt(s3eKeyboardProperty property) {
  switch (property) {
  case S3E_KEYBOARD_HAS_NUMPAD:
  case S3E_KEYBOARD_HAS_DIRECTION:
    return 1;
  case S3E_KEYBOARD_HAS_ALPHA:
    return 0;
  case S3E_KEYBOARD_GET_CHAR:
    return 0;
  case S3E_KEYBOARD_INPUT_TYPE:
    return 0;
  case S3E_KEYBOARD_ENABLE_APP_EXIT:
    return keyboard_enable_app_exit;
  default:
    return -1;
  }
}

s3eResult s3eKeyboardSetInt(s3eKeyboardProperty property, int32 value) {
  if (property == S3E_KEYBOARD_ENABLE_APP_EXIT) {
    keyboard_enable_app_exit = value ? 1 : 0;
    return S3E_RESULT_SUCCESS;
  }
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eKeyboardGetDisplayName(char *dst, uint32 raw_key, s3eBool terminateString) {
  static const char *names[s3eKeyLast + 1] = {
      [s3eKeyUp] = "Up",      [s3eKeyDown] = "Down",   [s3eKeyLeft] = "Left",      [s3eKeyRight] = "Right",      [s3eKeyOk] = "Cross", [s3eKeyRSK] = "Start",
      [s3eKeyLSK] = "Select", [s3eKeyBack] = "Circle", [s3eKeyButton1] = "Square", [s3eKeyButton2] = "Triangle", [s3eKeyLS] = "L",     [s3eKeyRS] = "R",
  };

  s3eKey key = s3eKeyFirst;
  if (!dst || !normalize_keyboard_query_key(raw_key, &key)) {
    return S3E_RESULT_ERROR;
  }

  const char *name = names[key] ?: "Key";
  strncpy(dst, name, S3E_KEYBOARD_DISP_LENGTH - 1);
  if (terminateString) {
    dst[S3E_KEYBOARD_DISP_LENGTH - 1] = '\0';
  }
  return S3E_RESULT_SUCCESS;
}

static void refresh_pointer_query_state(void) {
  if (pointer_press_latched) {
    pointer_state = S3E_POINTER_STATE_PRESSED;
  } else if (pointer_down) {
    pointer_state = S3E_POINTER_STATE_DOWN;
  } else if (pointer_release_latched) {
    pointer_state = S3E_POINTER_STATE_RELEASED;
  } else {
    pointer_state = S3E_POINTER_STATE_UP;
  }
}

s3eResult s3ePointerRegister(s3ePointerCallback cbid, s3eCallback fn, void *userData) {
  if (cbid >= S3E_POINTER_CALLBACK_MAX || !fn) {
    pointer_error = S3E_POINTER_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  for (int i = 0; i < BOZ_MAX_CALLBACKS; i++) {
    if (pointer_callbacks[i].used && pointer_callbacks[i].cbid == cbid && pointer_callbacks[i].fn == fn) {
      pointer_error = S3E_POINTER_ERR_ALREADY_REG;
      return S3E_RESULT_ERROR;
    }
  }
  for (int i = 0; i < BOZ_MAX_CALLBACKS; i++) {
    if (!pointer_callbacks[i].used) {
      pointer_callbacks[i].used = 1;
      pointer_callbacks[i].cbid = cbid;
      pointer_callbacks[i].fn = fn;
      pointer_callbacks[i].user_data = userData;
      pointer_error = S3E_POINTER_ERR_NONE;
      return S3E_RESULT_SUCCESS;
    }
  }
  pointer_error = S3E_POINTER_ERR_TOO_MANY;
  return S3E_RESULT_ERROR;
}

s3eResult s3ePointerUnRegister(s3ePointerCallback cbid, s3eCallback fn) {
  if (cbid >= S3E_POINTER_CALLBACK_MAX || !fn) {
    pointer_error = S3E_POINTER_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  s3eResult result = callback_unregister(pointer_callbacks, BOZ_MAX_CALLBACKS, cbid, fn);
  pointer_error = result == S3E_RESULT_SUCCESS ? S3E_POINTER_ERR_NONE : S3E_POINTER_ERR_NOT_FOUND;
  return result;
}

s3eResult s3ePointerUpdate(void) {
  SceCtrlData ctrl;
  read_controller_state(&ctrl);
  sample_input_state(&ctrl, 1, 0);
  refresh_pointer_query_state();
  return S3E_RESULT_SUCCESS;
}

s3ePointerState s3ePointerGetState(s3ePointerButton button) {
  refresh_pointer_query_state();
  if (button != S3E_POINTER_BUTTON_SELECT && button != S3E_POINTER_BUTTON_TOUCHPAD) {
    pointer_error = S3E_POINTER_ERR_PARAM;
    return S3E_POINTER_STATE_UNKNOWN;
  }
  s3ePointerState result = (s3ePointerState)pointer_state;
  pointer_error = S3E_POINTER_ERR_NONE;
  return result;
}

int32 s3ePointerGetX(void) {
  refresh_pointer_query_state();
  return pointer_x;
}

int32 s3ePointerGetY(void) {
  refresh_pointer_query_state();
  return pointer_y;
}

int32 s3ePointerGetInt(s3ePointerProperty property) {
  switch (property) {
  case S3E_POINTER_AVAILABLE:
  case S3E_POINTER_MULTI_TOUCH_AVAILABLE:
    pointer_error = S3E_POINTER_ERR_NONE;
    return 1;
  case S3E_POINTER_HIDE_CURSOR:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_hide_cursor;
  case S3E_POINTER_TYPE:
    pointer_error = S3E_POINTER_ERR_NONE;
    return 3;
  case S3E_POINTER_STYLUS_TYPE:
    pointer_error = S3E_POINTER_ERR_NONE;
    return 0;
  case S3E_POINTER_VIRTUAL_TRANSFORM:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_virtual_transform;
  case S3E_POINTER_VIRTUAL_ROTATION:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_virtual_rotation;
  case S3E_POINTER_VIRTUAL_LEFT:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_virtual_left;
  case S3E_POINTER_VIRTUAL_TOP:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_virtual_top;
  case S3E_POINTER_VIRTUAL_WIDTH:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_virtual_width;
  case S3E_POINTER_VIRTUAL_HEIGHT:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_virtual_height;
  case S3E_POINTER_VIRTUAL_SCALE_X:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_virtual_scale_x;
  case S3E_POINTER_VIRTUAL_SCALE_Y:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_virtual_scale_y;
  case S3E_POINTER_PRESSURE_AVAILABLE:
    pointer_error = S3E_POINTER_ERR_NONE;
    return 0;
  case S3E_POINTER_PRESSURE_SENSITIVITY:
    pointer_error = S3E_POINTER_ERR_NONE;
    return pointer_pressure_sensitivity;
  case S3E_POINTER_PRESSURE_NORMAL:
  case S3E_POINTER_PRESSURE_MAXIMUM:
    pointer_error = S3E_POINTER_ERR_NONE;
    return -1;
  default:
    pointer_error = S3E_POINTER_ERR_PARAM;
    return -1;
  }
}

s3eResult s3ePointerSetInt(s3ePointerProperty property, int32 value) {
    switch (property) {
  case S3E_POINTER_HIDE_CURSOR:
    pointer_hide_cursor = value ? 1 : 0;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  case S3E_POINTER_VIRTUAL_TRANSFORM:
    pointer_virtual_transform = value ? 1 : 0;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  case S3E_POINTER_VIRTUAL_ROTATION:
    if (value < S3E_SURFACE_BLIT_DIR_NORMAL || value > S3E_SURFACE_BLIT_DIR_NATIVE) {
      pointer_error = S3E_POINTER_ERR_PARAM;
      return S3E_RESULT_ERROR;
    }
    pointer_virtual_rotation = value;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  case S3E_POINTER_VIRTUAL_LEFT:
    pointer_virtual_left = value;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  case S3E_POINTER_VIRTUAL_TOP:
    pointer_virtual_top = value;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  case S3E_POINTER_VIRTUAL_WIDTH:
    if (value <= 0) {
      pointer_error = S3E_POINTER_ERR_PARAM;
      return S3E_RESULT_ERROR;
    }
    pointer_virtual_width = value;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  case S3E_POINTER_VIRTUAL_HEIGHT:
    if (value <= 0) {
      pointer_error = S3E_POINTER_ERR_PARAM;
      return S3E_RESULT_ERROR;
    }
    pointer_virtual_height = value;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  case S3E_POINTER_VIRTUAL_SCALE_X:
    if (value <= 0) {
      pointer_error = S3E_POINTER_ERR_PARAM;
      return S3E_RESULT_ERROR;
    }
    pointer_virtual_scale_x = value;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  case S3E_POINTER_VIRTUAL_SCALE_Y:
    if (value <= 0) {
      pointer_error = S3E_POINTER_ERR_PARAM;
      return S3E_RESULT_ERROR;
    }
    pointer_virtual_scale_y = value;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  case S3E_POINTER_PRESSURE_SENSITIVITY:
    if (value < 0) {
      pointer_error = S3E_POINTER_ERR_PARAM;
      return S3E_RESULT_ERROR;
    }
    pointer_pressure_sensitivity = value;
    pointer_error = S3E_POINTER_ERR_NONE;
    return S3E_RESULT_SUCCESS;
  default:
    pointer_error = S3E_POINTER_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
}

s3ePointerError s3ePointerGetError(void) {
  s3ePointerError error = (s3ePointerError)pointer_error;
  pointer_error = S3E_POINTER_ERR_NONE;
  return error;
}

const char *s3ePointerGetErrorString(void) {
  switch (pointer_error) {
  case S3E_POINTER_ERR_NONE:
    return "S3E_POINTER_ERR_NONE";
  case S3E_POINTER_ERR_PARAM:
    return "S3E_POINTER_ERR_PARAM";
  case S3E_POINTER_ERR_TOO_MANY:
    return "S3E_POINTER_ERR_TOO_MANY";
  case S3E_POINTER_ERR_ALREADY_REG:
    return "S3E_POINTER_ERR_ALREADY_REG";
  case S3E_POINTER_ERR_NOT_FOUND:
    return "S3E_POINTER_ERR_NOT_FOUND";
  case S3E_POINTER_ERR_UNAVAIL:
    return "S3E_POINTER_ERR_UNAVAIL";
  default:
    return "S3E_POINTER_ERR_UNKNOWN";
  }
}

int32 s3ePointerGetPressure(void) {
  pointer_error = S3E_POINTER_ERR_NONE;
  return -1;
}

s3ePointerState s3ePointerGetTouchState(uint32 touchID) {
  if (touchID == 0) {
    return s3ePointerGetState(S3E_POINTER_BUTTON_SELECT);
  }
  if (touchID >= BOZ_POINTER_TOUCH_MAX_TOUCHES) {
    pointer_error = S3E_POINTER_ERR_PARAM;
    return S3E_POINTER_STATE_UNKNOWN;
  }
  pointer_error = S3E_POINTER_ERR_NONE;
  return pointer_touch_down[touchID] ? S3E_POINTER_STATE_DOWN : S3E_POINTER_STATE_UP;
}

int32 s3ePointerGetTouchX(uint32 touchID) {
  if (touchID == 0) {
    return s3ePointerGetX();
  }
  if (touchID >= BOZ_POINTER_TOUCH_MAX_TOUCHES) {
    pointer_error = S3E_POINTER_ERR_PARAM;
    return 0;
  }
  pointer_error = S3E_POINTER_ERR_NONE;
  return pointer_touch_x[touchID];
}

int32 s3ePointerGetTouchY(uint32 touchID) {
  if (touchID == 0) {
    return s3ePointerGetY();
  }
  if (touchID >= BOZ_POINTER_TOUCH_MAX_TOUCHES) {
    pointer_error = S3E_POINTER_ERR_PARAM;
    return 0;
  }
  pointer_error = S3E_POINTER_ERR_NONE;
  return pointer_touch_y[touchID];
}

int32 s3ePointerGetTouchPressure(uint32 touchID) {
  if (touchID >= BOZ_POINTER_TOUCH_MAX_TOUCHES) {
    pointer_error = S3E_POINTER_ERR_PARAM;
    return -1;
  }
  pointer_error = S3E_POINTER_ERR_NONE;
  return -1;
}

uint64 s3eTimerGetMs(void) { return now_ms(); }

int64 s3eTimerGetUST(void) { return (int64)now_ms(); }

int64 s3eTimerGetUTC(void) {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return (int64)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static int64 tm_days_since_epoch(const struct tm *tm) {
  int y = tm->tm_year + 1900;
  unsigned m = (unsigned)tm->tm_mon + 1;
  unsigned d = (unsigned)tm->tm_mday;
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (int64)era * 146097 + (int64)doe - 719468;
}

static int64 tm_as_utc_seconds(const struct tm *tm) {
  return tm_days_since_epoch(tm) * 86400 + (int64)tm->tm_hour * 3600 + (int64)tm->tm_min * 60 + (int64)tm->tm_sec;
}

int64 s3eTimerGetLocaltimeOffset(int64 *when) {
  time_t t = when ? (time_t)(*when / 1000) : time(NULL);
  struct tm local_tm;
  struct tm gm_tm;
  if (!localtime_r(&t, &local_tm) || !gmtime_r(&t, &gm_tm)) {
    return 0;
  }
  return (tm_as_utc_seconds(&local_tm) - tm_as_utc_seconds(&gm_tm)) * 1000;
}

int32 s3eTimerGetInt(int32 property) {
  if (property == S3E_TIMER_RESOLUTION) {
    return 1;
  }
  return -1;
}

s3eResult s3eTimerSetTimer(uint32 ms, s3eCallback fn, void *userData) {
  if (!fn) {
    return S3E_RESULT_ERROR;
  }

  uint64 due_ms = now_ms() + ms;
  for (int i = 0; i < BOZ_MAX_TIMERS; i++) {
    if (timers[i].active && timers[i].fn == fn && timers[i].user_data == userData) {
      timers[i].due_ms = due_ms;
            return S3E_RESULT_SUCCESS;
    }
  }

  for (int i = 0; i < BOZ_MAX_TIMERS; i++) {
    if (!timers[i].active) {
      timers[i].active = 1;
      timers[i].due_ms = due_ms;
      timers[i].fn = fn;
      timers[i].user_data = userData;
            return S3E_RESULT_SUCCESS;
    }
  }

  return S3E_RESULT_ERROR;
}

s3eResult s3eTimerCancelTimer(s3eCallback fn, void *userData) {
  if (!fn) {
    return S3E_RESULT_ERROR;
  }

  for (int i = 0; i < BOZ_MAX_TIMERS; i++) {
    if (timers[i].active && timers[i].fn == fn && timers[i].user_data == userData) {
      timers[i].active = 0;
            return S3E_RESULT_SUCCESS;
    }
  }
  return S3E_RESULT_ERROR;
}

s3eFileError s3eFileGetError(void) {
  int error = file_error;
  file_error = S3E_FILE_ERR_NONE;

  return (s3eFileError)error;
}

const char *s3eFileGetErrorString(void) {
  switch (file_error) {
  case S3E_FILE_ERR_NONE:
    return "None";
  case S3E_FILE_ERR_PARAM:
    return "Invalid parameter";
  case S3E_FILE_ERR_NOT_FOUND:
    return "Not found";
  case S3E_FILE_ERR_DEVICE:
    return "Device error";
  case S3E_FILE_ERR_INVALID_PATH:
    return "Invalid path";
  case S3E_FILE_ERR_EOF:
    return "EOF";
  default:
    return "File error";
  }
}

s3eResult s3eFileAddUserFileSys(s3eFileUserCallbacks *callbacks) {
  if (!callbacks || !callbacks->m_Open || !callbacks->m_Read || !callbacks->m_EOF || !callbacks->m_Seek || !callbacks->m_Tell || !callbacks->m_Close ||
      !callbacks->m_ListDir || !callbacks->m_ListNext || !callbacks->m_ListClose) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return S3E_RESULT_ERROR;
  }

  for (int i = 0; i < BOZ_MAX_USER_FILE_SYSTEMS; i++) {
    if (user_file_system_originals[i] == callbacks) {
      set_file_error(S3E_FILE_ERR_ALREADY_REG);
      return S3E_RESULT_ERROR;
    }
  }

  for (int i = 0; i < BOZ_MAX_USER_FILE_SYSTEMS; i++) {
    if (!user_file_systems[i]) {
      user_file_system_storage[i] = *callbacks;
      user_file_systems[i] = &user_file_system_storage[i];
      user_file_system_originals[i] = callbacks;
      return S3E_RESULT_SUCCESS;
    }
  }

  set_file_error(S3E_FILE_ERR_TOO_MANY);
  return S3E_RESULT_ERROR;
}

void s3e_vita_set_file_read_overlay(const char *basename, const void *data, size_t size) {
  file_read_overlay_data = NULL;
  file_read_overlay_size = 0;
  file_read_overlay_basename[0] = '\0';
  if (!basename || !basename[0] || !data) {
    return;
  }
  snprintf(file_read_overlay_basename, sizeof(file_read_overlay_basename), "%s", basename);
  file_read_overlay_size = size;
  file_read_overlay_data = data;
}

void s3e_vita_clear_file_read_overlay(void) {
  file_read_overlay_data = NULL;
  file_read_overlay_size = 0;
  file_read_overlay_basename[0] = '\0';
}

s3eFile *s3eFileOpen(const char *filename, const char *mode) {
  if (!filename || !mode) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return NULL;
  }

  char path[512];
  int writing = mode_is_writing(mode);
  const char *basename = strrchr(filename, '/');
  const char *backslash = strrchr(filename, '\\');
  if (!basename || (backslash && backslash > basename)) {
    basename = backslash;
  }
  basename = basename ? basename + 1 : filename;
  if (!writing && file_read_overlay_data && path_equals_ignore_case(basename, file_read_overlay_basename)) {
    s3eFile *file = alloc_file();
    if (!file) {
      set_file_error(S3E_FILE_ERR_MEM);
      return NULL;
    }
    file->kind = BOZ_FILE_MEMORY;
    file->memory = (uint8 *)file_read_overlay_data;
    file->memory_size = file_read_overlay_size;
    copy_string_truncated(file->source_name, sizeof(file->source_name), filename);
    set_file_error(S3E_FILE_ERR_NONE);
    return file;
  }
  if (mode_uses_user_file_system(mode) && should_try_user_file_system(filename)) {
    s3eFileUserCallbacks *callbacks = NULL;
    s3eUsrFile *user_file = user_file_try_open(filename, mode, &callbacks);
    if (user_file) {
      s3eFile *file = alloc_file();
      if (!file) {
        callbacks->m_Close(user_file);
        set_file_error(S3E_FILE_ERR_MEM);
        return NULL;
      }
      file->kind = BOZ_FILE_USER;
      file->user_file = user_file;
      file->user_callbacks = callbacks;
      file->writable = writing;
      if (!writing) {
        long current = callbacks->m_Tell(user_file);
        if (current >= 0 && callbacks->m_Seek(user_file, 0, S3E_FILESEEK_END) == S3E_RESULT_SUCCESS) {
          long end = callbacks->m_Tell(user_file);
          if (end >= 0) {
            file->known_size = end;
          }
          callbacks->m_Seek(user_file, current, S3E_FILESEEK_SET);
        }
      }
      copy_string_truncated(file->source_name, sizeof(file->source_name), filename);
      return file;
    }
  }

  if (writing) {
    if (!resolve_writable_path(filename, path, sizeof(path))) {
      return NULL;
    }
  } else if (!resolve_existing_read_path(filename, path, sizeof(path))) {
    return NULL;
  }

  if (writing) {
    file_mkpath(path, 0777);
  }

  char fopen_mode[16];
  native_file_mode(mode, fopen_mode, sizeof(fopen_mode));
  FILE *fp = fopen(path, fopen_mode);
  if (!fp) {
    set_file_error(errno == ENOENT ? S3E_FILE_ERR_NOT_FOUND : S3E_FILE_ERR_DEVICE);
    return NULL;
  }

  s3eFile *file = alloc_file();
  if (!file) {
    fclose(fp);
    set_file_error(S3E_FILE_ERR_MEM);
    return NULL;
  }
  file->kind = BOZ_FILE_SYSTEM;
  file->fp = fp;
  file->writable = writing;
  if (!writing) {
    struct stat st;
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
      file->known_size = st.st_size;
    }
  }
  copy_string_truncated(file->source_name, sizeof(file->source_name), filename);
  return file;
}

s3eFile *s3eFileOpenFromMemory(void *buffer, size_t bufferLen) {
  if (!buffer) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return NULL;
  }

  s3eFile *file = alloc_file();
  if (!file) {
    set_file_error(S3E_FILE_ERR_MEM);
    return NULL;
  }
  file->kind = BOZ_FILE_MEMORY;
  file->memory = buffer;
  file->memory_size = bufferLen;
  file->known_size = (int64)bufferLen;
  snprintf(file->source_name, sizeof(file->source_name), "<memory:%u>", (unsigned)bufferLen);
  return file;
}

s3eResult s3eFileClose(s3eFile *file) {
  if (!valid_file(file)) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return S3E_RESULT_ERROR;
  }

  s3eResult result = S3E_RESULT_SUCCESS;
  if (file->kind == BOZ_FILE_SYSTEM && file->fp) {
    result = fclose(file->fp) == 0 ? S3E_RESULT_SUCCESS : S3E_RESULT_ERROR;
  } else if (file->kind == BOZ_FILE_USER && file->user_callbacks) {
    result = file->user_callbacks->m_Close(file->user_file);
  }
  set_file_error(result == S3E_RESULT_SUCCESS ? S3E_FILE_ERR_NONE : S3E_FILE_ERR_DEVICE);
  memset(file, 0, sizeof(*file));
  free(file);
  return result;
}

s3eResult s3eFileFlush(s3eFile *file) {
  if (!valid_file(file)) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return S3E_RESULT_ERROR;
  }
  if (file->kind == BOZ_FILE_SYSTEM) {
    if (fflush(file->fp) == 0) {
      set_file_error(S3E_FILE_ERR_NONE);
      return S3E_RESULT_SUCCESS;
    }
    set_file_error(S3E_FILE_ERR_DEVICE);
    return S3E_RESULT_ERROR;
  }
  set_file_error(S3E_FILE_ERR_NONE);
  return S3E_RESULT_SUCCESS;
}

size_t s3eFileRead(void *buffer, size_t elemSize, size_t noElems, s3eFile *file) {
  if (!buffer || !valid_file(file)) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return 0;
  }

  if (file->kind == BOZ_FILE_USER) {
    long start_pos = file->user_callbacks->m_Tell ? file->user_callbacks->m_Tell(file->user_file) : -1;
    size_t read = file->user_callbacks->m_Read(buffer, elemSize, noElems, file->user_file);
    if (read < noElems && file->user_callbacks->m_EOF(file->user_file)) {
      set_file_error(S3E_FILE_ERR_EOF);
    }
    if (elemSize && read <= SIZE_MAX / elemSize) {
      size_t bytes_read = read * elemSize;
      s3e_vita_after_file_read(file, buffer, bytes_read, start_pos);
    }
    return read;
  }

  if (file->kind == BOZ_FILE_MEMORY) {
    long start_pos = (long)file->memory_pos;
    size_t bytes = elemSize * noElems;
    size_t remaining = file->memory_size - file->memory_pos;
    if (bytes > remaining) {
      bytes = remaining;
      file->eof = 1;
      set_file_error(S3E_FILE_ERR_EOF);
    }
    memcpy(buffer, file->memory + file->memory_pos, bytes);
    file->memory_pos += bytes;
    s3e_vita_after_file_read(file, buffer, bytes, start_pos);
    return elemSize ? bytes / elemSize : 0;
  }

  long start_pos = ftell(file->fp);
  size_t read = fread(buffer, elemSize, noElems, file->fp);
  if (read < noElems) {
    if (feof(file->fp)) {
      file->eof = 1;
      set_file_error(S3E_FILE_ERR_EOF);
    } else if (ferror(file->fp)) {
      set_file_error(S3E_FILE_ERR_DATA);
    }
  }
  if (elemSize && read <= SIZE_MAX / elemSize) {
    size_t bytes_read = read * elemSize;
    s3e_vita_after_file_read(file, buffer, bytes_read, start_pos);
  }
  return read;
}

size_t s3eFileWrite(const void *buffer, size_t elemSize, size_t noElems, s3eFile *file) {
  if (!buffer || !valid_file(file)) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return 0;
  }
  if (file->kind == BOZ_FILE_USER) {
    if (!file->user_callbacks->m_Write) {
      set_file_error(S3E_FILE_ERR_UNSUPPORTED);
      return 0;
    }
    size_t written = file->user_callbacks->m_Write(buffer, elemSize, noElems, file->user_file);
    set_file_error(written == noElems ? S3E_FILE_ERR_NONE : S3E_FILE_ERR_DATA);
    return written;
  }
  if (file->kind == BOZ_FILE_MEMORY) {
    size_t bytes = elemSize * noElems;
    if (file->memory_pos + bytes > file->memory_size) {
      bytes = file->memory_size - file->memory_pos;
      set_file_error(S3E_FILE_ERR_DATA);
    } else {
      set_file_error(S3E_FILE_ERR_NONE);
    }
    memcpy(file->memory + file->memory_pos, buffer, bytes);
    file->memory_pos += bytes;
    return elemSize ? bytes / elemSize : 0;
  }
  size_t written = fwrite(buffer, elemSize, noElems, file->fp);
  if (written == noElems) {
    set_file_error(S3E_FILE_ERR_NONE);
  } else {
    set_file_error(ferror(file->fp) ? S3E_FILE_ERR_DEVICE : S3E_FILE_ERR_DATA);
  }
  return written;
}

int32 s3eFileGetChar(s3eFile *file) {
  uint8 c = 0;
  return s3eFileRead(&c, 1, 1, file) == 1 ? c : S3E_FILE_EOF;
}

int32 s3eFilePutChar(char c, s3eFile *file) { return s3eFileWrite(&c, 1, 1, file) == 1 ? (uint8)c : S3E_FILE_EOF; }

s3eResult s3eFileSeek(s3eFile *file, long int offset, s3eFileSeekOrigin origin) {
  if (!valid_file(file)) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return S3E_RESULT_ERROR;
  }
  if (file->kind == BOZ_FILE_USER) {
    return file->user_callbacks->m_Seek(file->user_file, offset, origin);
  }
  if (file->kind == BOZ_FILE_MEMORY) {
    long base = origin == S3E_FILESEEK_SET ? 0 : origin == S3E_FILESEEK_CUR ? (long)file->memory_pos : (long)file->memory_size;
    long pos = base + offset;
    if (pos < 0 || (size_t)pos > file->memory_size) {
      set_file_error(S3E_FILE_ERR_PARAM);
      return S3E_RESULT_ERROR;
    }
    file->memory_pos = (size_t)pos;
    file->eof = 0;

    return S3E_RESULT_SUCCESS;
  }

  int whence = origin == S3E_FILESEEK_SET ? SEEK_SET : origin == S3E_FILESEEK_CUR ? SEEK_CUR : SEEK_END;
  if (fseek(file->fp, offset, whence) != 0) {
    set_file_error(S3E_FILE_ERR_DEVICE);
    return S3E_RESULT_ERROR;
  }
  file->eof = 0;

  return S3E_RESULT_SUCCESS;
}

long int s3eFileTell(s3eFile *file) {
  if (!valid_file(file)) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return -1;
  }
  if (file->kind == BOZ_FILE_USER) {
    return file->user_callbacks->m_Tell(file->user_file);
  }
  if (file->kind == BOZ_FILE_MEMORY) {
    return (long)file->memory_pos;
  }
  return ftell(file->fp);
}

int32 s3eFileGetSize(s3eFile *file) {
  if (!valid_file(file)) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return -1;
  }
  long pos = s3eFileTell(file);
  if (pos < 0 || s3eFileSeek(file, 0, S3E_FILESEEK_END) != S3E_RESULT_SUCCESS) {
    return -1;
  }
  long size = s3eFileTell(file);
  s3eFileSeek(file, pos, S3E_FILESEEK_SET);
  return (int32)size;
}

int64 s3eFileGetFileInt(const char *filename, s3eFileStats stat_id) {
  if (!filename) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return -1;
  }

  char path[512];
  struct stat st;
  if (!resolve_existing_read_path(filename, path, sizeof(path))) {
    return -1;
  }

  int physical_exists = stat(path, &st) == 0;
  if (physical_exists) {
    set_file_error(S3E_FILE_ERR_NONE);
    switch (stat_id) {
    case S3E_FILE_ISFILE:
      return S_ISREG(st.st_mode) ? 1 : 0;
    case S3E_FILE_ISDIR:
      return S_ISDIR(st.st_mode) ? 1 : 0;
    case S3E_FILE_ISUSER:
      return 0;
    case S3E_FILE_ISWRITABLE:
      return access(path, W_OK) == 0 ? 1 : 0;
    case S3E_FILE_SIZE:
      return (int64)st.st_size;
    case S3E_FILE_MODIFIED_DATE:
      return (int64)st.st_mtime;
    case S3E_FILE_DRIVE_BYTES_FREE:
      return get_drive_bytes_for_path(path, 1);
    case S3E_FILE_DRIVE_BYTES_TOTAL:
      return get_drive_bytes_for_path(path, 0);
    case S3E_FILE_REAL_PATH:
      return 0;
    default:
      set_file_error(S3E_FILE_ERR_PARAM);
      return -1;
    }
  }

  s3eBool exists_in_user_fs = should_try_user_file_system(filename) ? user_file_check_exists(filename) : S3E_FALSE;
  if (stat_id == S3E_FILE_ISFILE) {
    set_file_error(S3E_FILE_ERR_NONE);
    return exists_in_user_fs ? 1 : 0;
  }
  if (stat_id == S3E_FILE_ISUSER) {
    set_file_error(S3E_FILE_ERR_NONE);
    return exists_in_user_fs ? 1 : 0;
  }
  if (stat_id == S3E_FILE_SIZE && exists_in_user_fs) {
    int64 size = user_file_get_size(filename);
    if (size >= 0) {
      set_file_error(S3E_FILE_ERR_NONE);
      return size;
    }
  }
  if (stat_id == S3E_FILE_MODIFIED_DATE && exists_in_user_fs) {
    set_file_error(S3E_FILE_ERR_NOT_FOUND);
    return -1;
  }

  switch (stat_id) {
  case S3E_FILE_ISDIR:
  case S3E_FILE_ISWRITABLE:
    set_file_error(S3E_FILE_ERR_NONE);
    return 0;
  case S3E_FILE_SIZE:
  case S3E_FILE_MODIFIED_DATE:
    set_file_error(S3E_FILE_ERR_NOT_FOUND);
    return -1;
  case S3E_FILE_DRIVE_BYTES_FREE:
    set_file_error(S3E_FILE_ERR_NONE);
    return get_drive_bytes_for_path(path, 1);
  case S3E_FILE_DRIVE_BYTES_TOTAL:
    set_file_error(S3E_FILE_ERR_NONE);
    return get_drive_bytes_for_path(path, 0);
  case S3E_FILE_REAL_PATH:
    set_file_error(S3E_FILE_ERR_NONE);
    return 0;
  default:
    set_file_error(S3E_FILE_ERR_PARAM);
    return -1;
  }
}

s3eBool s3eFileCheckExists(const char *filename) {
  if (!filename) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return S3E_FALSE;
  }
  char path[512];
  int exists = resolve_existing_read_path(filename, path, sizeof(path)) && access(path, F_OK) == 0;
  if (exists) {
    return S3E_TRUE;
  }
  return should_try_user_file_system(filename) ? user_file_check_exists(filename) : S3E_FALSE;
}

s3eResult s3eFileMakeDirectory(const char *dirName) {
  char path[512];
  if (!resolve_writable_path(dirName, path, sizeof(path))) {
    return S3E_RESULT_ERROR;
  }

  if (mkdir(path, 0777) == 0 || errno == EEXIST) {
    return S3E_RESULT_SUCCESS;
  }
  set_file_error(S3E_FILE_ERR_DEVICE);
  return S3E_RESULT_ERROR;
}

s3eResult s3eFileDelete(const char *filename) {
  if (!filename) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return S3E_RESULT_ERROR;
  }

  for (int i = 0; i < BOZ_MAX_USER_FILE_SYSTEMS; i++) {
    s3eFileUserCallbacks *callbacks = user_file_systems[i];
    if (callbacks && callbacks->m_Delete && callbacks->m_Delete(filename) == S3E_RESULT_SUCCESS) {
      return S3E_RESULT_SUCCESS;
    }
  }

  char path[512];
  if (!resolve_writable_path(filename, path, sizeof(path))) {
    return S3E_RESULT_ERROR;
  }
  if (remove(path) == 0) {
    return S3E_RESULT_SUCCESS;
  }
  set_file_error(S3E_FILE_ERR_DEVICE);
  return S3E_RESULT_ERROR;
}

s3eResult s3eFileRename(const char *src, const char *dest) {
  char src_path[512];
  char dest_path[512];
  if (!resolve_writable_path(src, src_path, sizeof(src_path)) || !resolve_writable_path(dest, dest_path, sizeof(dest_path))) {
    return S3E_RESULT_ERROR;
  }
  if (rename(src_path, dest_path) == 0) {
    return S3E_RESULT_SUCCESS;
  }
  set_file_error(S3E_FILE_ERR_DEVICE);
  return S3E_RESULT_ERROR;
}

s3eFileList *s3eFileListDirectory(const char *dirName) {
  for (int i = 0; i < BOZ_MAX_USER_FILE_SYSTEMS; i++) {
    s3eFileUserCallbacks *callbacks = user_file_systems[i];
    if (!callbacks || !callbacks->m_ListDir) {
      continue;
    }
    s3eUsrFileList *user_list = callbacks->m_ListDir(dirName ?: "");
    if (!user_list) {
      continue;
    }
    s3eFileList *list = calloc(1, sizeof(*list));
    if (!list) {
      callbacks->m_ListClose(user_list);
      set_file_error(S3E_FILE_ERR_MEM);
      return NULL;
    }
    list->magic = 0x424f5a4c;
    list->user_list = user_list;
    list->user_callbacks = callbacks;
    return list;
  }

  char path[512];
  if (!resolve_existing_read_path(dirName ?: "", path, sizeof(path))) {
    return NULL;
  }
  DIR *dir = opendir(path);
  if (!dir) {
    set_file_error(S3E_FILE_ERR_NOT_FOUND);
    return NULL;
  }
  s3eFileList *list = calloc(1, sizeof(*list));
  if (!list) {
    closedir(dir);
    set_file_error(S3E_FILE_ERR_MEM);
    return NULL;
  }
  list->magic = 0x424f5a4c;
  list->dir = dir;
  snprintf(list->dir_path, sizeof(list->dir_path), "%s", path);
  return list;
}

s3eResult s3eFileListClose(s3eFileList *handle) {
  if (!handle || handle->magic != 0x424f5a4c) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return S3E_RESULT_ERROR;
  }
  if (handle->dir) {
    closedir(handle->dir);
  }
  if (handle->user_list && handle->user_callbacks) {
    handle->user_callbacks->m_ListClose(handle->user_list);
  }
  memset(handle, 0, sizeof(*handle));
  free(handle);
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eFileListNext(s3eFileList *handle, char *filename, int filenameLen) {
  if (!handle || handle->magic != 0x424f5a4c || !filename || filenameLen <= 0) {
    set_file_error(S3E_FILE_ERR_PARAM);
    return S3E_RESULT_ERROR;
  }

  if (handle->user_list && handle->user_callbacks) {
    return handle->user_callbacks->m_ListNext(handle->user_list, filename, filenameLen);
  }

  struct dirent *entry = readdir(handle->dir);
  if (!entry) {
    set_file_error(S3E_FILE_ERR_NO_MORE);
    return S3E_RESULT_ERROR;
  }
  snprintf(filename, (size_t)filenameLen, "%s", entry->d_name);
  return S3E_RESULT_SUCCESS;
}

int32 s3eSurfaceGetInt(s3eSurfaceProperty property) {
  switch (property) {
  case S3E_SURFACE_WIDTH:
  case S3E_SURFACE_DEVICE_WIDTH:
  case S3E_SURFACE_WIDTH_UNSCALED:
  case S3E_SURFACE_DEVICE_WIDTH_QUANTISED:
    return (int32)surface_width;
  case S3E_SURFACE_HEIGHT:
  case S3E_SURFACE_DEVICE_HEIGHT:
  case S3E_SURFACE_HEIGHT_UNSCALED:
  case S3E_SURFACE_DEVICE_HEIGHT_QUANTISED:
    return (int32)surface_height;
  case S3E_SURFACE_PIXEL_TYPE:
  case S3E_SURFACE_DEVICE_PIXEL_TYPE:
    return surface_pixel_type;
  case S3E_SURFACE_PITCH:
  case S3E_SURFACE_DEVICE_PITCH:
    return (int32)surface_pitch;
  case S3E_SURFACE_BLIT_DIRECTION:
    return surface_blit_direction;
  case S3E_SURFACE_DEVICE_BLIT_DIRECTION:
    return S3E_SURFACE_BLIT_DIR_NORMAL;
  case S3E_SURFACE_DISPLAY:
    return 0;
  case S3E_SURFACE_NUM_DISPLAYS:
    return 1;
  case S3E_SURFACE_GL_MODE:
    return surface_gl_mode ? 1 : 0;
  case S3E_SURFACE_UI_SCALE:
    return 1000;
  case S3E_SURFACE_DEVICE_ORIENTATION_LOCK:
    return S3E_SURFACE_BLIT_DIR_NORMAL;
  default:
    return 0;
  }
}

s3eResult s3eSurfaceSetup(s3eSurfacePixelType pixelType, uint32 pitch, void *ptr, s3eSurfaceBlitDirection blitDirection) {
  return surface_setup_internal(pixelType, pitch, ptr, blitDirection);
}

s3eResult s3eSurfaceShow(void) {
  surface_present_display();
  return S3E_RESULT_SUCCESS;
}

void *s3eSurfacePtr(void) {
  if (!surface_ptr) {
    surface_setup_internal(S3E_SURFACE_PIXEL_TYPE_RGB565, 0, NULL, S3E_SURFACE_BLIT_DIR_NORMAL);
  }
  return surface_ptr;
}

s3eResult s3eSurfaceRegister(s3eSurfaceCallback cbid, s3eCallback fn, void *userData) {
  return callback_register(surface_callbacks, BOZ_MAX_CALLBACKS, cbid, fn, userData);
}

s3eResult s3eSurfaceUnRegister(s3eSurfaceCallback cbid, s3eCallback fn) { return callback_unregister(surface_callbacks, BOZ_MAX_CALLBACKS, cbid, fn); }

int32 s3eGLGetInt(s3eGLProperty property) {
  switch (property) {
  case S3E_GL_VERSION:
    return 0x0200;
  case S3E_EGL_VERSION:
    return 0x0104;
  case S3E_GL_MUST_SUSPEND:
    return 0;
  default:
    return -1;
  }
}

void *s3eGLGetNativeWindow(void) { return &gl_native_window_handle; }

void s3e_vita_set_gl_mode(int active) { surface_gl_mode = active ? 1 : 0; }

s3eResult s3eGLRegister(s3eGLCallback cbid, s3eCallback fn, void *userdata) { return callback_register(gl_callbacks, BOZ_MAX_CALLBACKS, cbid, fn, userdata); }

s3eResult s3eGLUnRegister(s3eGLCallback cbid, s3eCallback fn) { return callback_unregister(gl_callbacks, BOZ_MAX_CALLBACKS, cbid, fn); }

s3eResult s3eAccelerometerStart(void) {
  accelerometer_active = 1;
  sceMotionStartSampling();
  return S3E_RESULT_SUCCESS;
}

void s3eAccelerometerStop(void) {
  accelerometer_active = 0;
  sceMotionStopSampling();
}

int32 s3eAccelerometerGetX(void) { return accelerometer_x; }

int32 s3eAccelerometerGetY(void) { return accelerometer_y; }

int32 s3eAccelerometerGetZ(void) { return accelerometer_z; }

int32 s3eAccelerometerGetInt(s3eAccelerometerProperty property) {
  switch (property) {
  case S3E_ACCELEROMETER_AVAILABLE:
    return 1;
  case S3E_ACCELEROMETER_ACTIVE:
    return accelerometer_active;
  case S3E_ACCELEROMETER_ACCURACY:
    return 3;
  case S3E_ACCELEROMETER_SAMPLERATE:
    return 60;
  default:
    return -1;
  }
}

s3eResult s3eCompressionDecomp(void *bufferIn, uint32 lenIn, void **bufferOut, uint32 *lenOut, s3eCompressionAlgorithms algorithm) {
  if (!bufferIn || !bufferOut || lenIn == 0 || algorithm >= S3E_COMPRESSION_ALG_MAX) {
    return S3E_RESULT_ERROR;
  }

  if (algorithm == S3E_COMPRESSION_ALG_AUTO) {
    const uint8 *bytes = bufferIn;
    if (lenIn >= 2 && bytes[0] == 0x1f && bytes[1] == 0x8b) {
      algorithm = S3E_COMPRESSION_ALG_GZIP;
    } else if (lenIn >= 13 && bytes[0] <= 0xe0) {
      algorithm = S3E_COMPRESSION_ALG_LZMA;
    } else if (lenIn >= 2 && (bytes[0] & 0x0f) == 8 && (((uint32)bytes[0] << 8) + bytes[1]) % 31 == 0) {
      algorithm = S3E_COMPRESSION_ALG_ZLIB;
    } else {
      algorithm = S3E_COMPRESSION_ALG_NONE;
    }
  }

  if (algorithm == S3E_COMPRESSION_ALG_NONE) {
    if (*bufferOut) {
      if (!lenOut || *lenOut < lenIn) {
        return S3E_RESULT_ERROR;
      }
      memcpy(*bufferOut, bufferIn, lenIn);
    } else {
      *bufferOut = s3eMallocBase(lenIn);
      if (!*bufferOut) {
        return S3E_RESULT_ERROR;
      }
      memcpy(*bufferOut, bufferIn, lenIn);
    }
    if (lenOut) {
      *lenOut = lenIn;
    }
    return S3E_RESULT_SUCCESS;
  }

  if (algorithm == S3E_COMPRESSION_ALG_LZMA) {
    return decomp_lzma_alone(bufferIn, lenIn, bufferOut, lenOut);
  }

  int window_bits = algorithm == S3E_COMPRESSION_ALG_GZIP ? 16 + MAX_WBITS : MAX_WBITS;
  if (*bufferOut) {
    if (!lenOut || *lenOut == 0) {
      return S3E_RESULT_ERROR;
    }
    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    stream.next_in = bufferIn;
    stream.avail_in = lenIn;
    stream.next_out = *bufferOut;
    stream.avail_out = *lenOut;
    if (inflateInit2(&stream, window_bits) != Z_OK) {
      return S3E_RESULT_ERROR;
    }
    int zr = inflate(&stream, Z_FINISH);
    *lenOut = (uint32)stream.total_out;
    inflateEnd(&stream);
    return (zr == Z_STREAM_END || (zr == Z_BUF_ERROR && *lenOut > 0) || (zr == Z_OK && stream.avail_out == 0)) ? S3E_RESULT_SUCCESS : S3E_RESULT_ERROR;
  }

  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  if (inflateInit2(&stream, window_bits) != Z_OK) {
    return S3E_RESULT_ERROR;
  }

  size_t capacity = lenIn * 4;
  if (capacity < 65536) {
    capacity = 65536;
  }
  uint8 *out = s3eMallocBase(capacity);
  if (!out) {
    inflateEnd(&stream);
    return S3E_RESULT_ERROR;
  }

  stream.next_in = bufferIn;
  stream.avail_in = lenIn;
  size_t used = 0;
  int zr;
  do {
    if (used == capacity) {
      capacity *= 2;
      uint8 *grown = s3eReallocBase(out, capacity);
      if (!grown) {
        s3eFreeBase(out);
        inflateEnd(&stream);
        return S3E_RESULT_ERROR;
      }
      out = grown;
    }
    stream.next_out = out + used;
    stream.avail_out = (uInt)(capacity - used);
    zr = inflate(&stream, Z_NO_FLUSH);
    used = stream.total_out;
  } while (zr == Z_OK);

  inflateEnd(&stream);
  if (zr != Z_STREAM_END) {
    s3eFreeBase(out);
    return S3E_RESULT_ERROR;
  }

  *bufferOut = out;
  if (lenOut) {
    *lenOut = (uint32)used;
  }
  return S3E_RESULT_SUCCESS;
}

s3eDecompressionHandle *s3eCompressionDecompInit(s3eCompressionAlgorithms alg, s3eCallback inputFn, void *userData) {
  if (!inputFn || alg <= S3E_COMPRESSION_ALG_AUTO || alg >= S3E_COMPRESSION_ALG_MAX || alg == S3E_COMPRESSION_ALG_LZMA) {
    return NULL;
  }

  s3eDecompressionHandle *handle = calloc(1, sizeof(*handle));
  if (!handle) {
    return NULL;
  }
  handle->magic = 0x424f5a44;
  handle->algorithm = alg;
  handle->input_fn = inputFn;
  handle->user_data = userData;

  int window_bits = alg == S3E_COMPRESSION_ALG_GZIP ? 16 + MAX_WBITS : MAX_WBITS;
  if (alg == S3E_COMPRESSION_ALG_NONE) {
    return handle;
  }
  if (inflateInit2(&handle->stream, window_bits) != Z_OK) {
    free(handle);
    return NULL;
  }
  return handle;
}

s3eResult s3eCompressionDecompRead(s3eDecompressionHandle *handle, void *bufferOut, uint32 *lenOut) {
  if (!handle || handle->magic != 0x424f5a44 || !bufferOut || !lenOut || *lenOut == 0) {
    return S3E_RESULT_ERROR;
  }

  if (handle->algorithm == S3E_COMPRESSION_ALG_NONE) {
    s3eDecompressionInput input = {bufferOut, (int)*lenOut};
    int32 got = handle->input_fn(&input, handle->user_data);
    *lenOut = got > 0 ? (uint32)got : 0;
    return S3E_RESULT_SUCCESS;
  }

  handle->stream.next_out = bufferOut;
  handle->stream.avail_out = *lenOut;

  while (handle->stream.avail_out > 0) {
    if (handle->stream.avail_in == 0 && !handle->eof) {
      s3eDecompressionInput input = {handle->input, sizeof(handle->input)};
      int32 got = handle->input_fn(&input, handle->user_data);
      if (got < (int32)sizeof(handle->input)) {
        handle->eof = 1;
      }
      if (got <= 0) {
        break;
      }
      handle->stream.next_in = handle->input;
      handle->stream.avail_in = (uInt)got;
    }

    int zr = inflate(&handle->stream, Z_NO_FLUSH);
    if (zr == Z_STREAM_END) {
      handle->eof = 1;
      break;
    }
    if (zr != Z_OK) {
      return S3E_RESULT_ERROR;
    }
    if (handle->stream.avail_in == 0 && handle->eof) {
      break;
    }
  }

  *lenOut -= handle->stream.avail_out;
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eCompressionDecompFinal(s3eDecompressionHandle *handle) {
  if (!handle || handle->magic != 0x424f5a44) {
    return S3E_RESULT_ERROR;
  }
  if (handle->algorithm != S3E_COMPRESSION_ALG_NONE) {
    inflateEnd(&handle->stream);
  }
  memset(handle, 0, sizeof(*handle));
  free(handle);
  return S3E_RESULT_SUCCESS;
}

uint32 s3eInetHtonl(uint32 addr) { return htonl(addr); }
uint16 s3eInetHtons(uint16 addr) { return htons(addr); }
uint32 s3eInetNtohl(uint32 addr) { return ntohl(addr); }
uint16 s3eInetNtohs(uint16 addr) { return ntohs(addr); }

s3eResult s3eInetAton(s3eInetIPAddress *result, const char *addr) {
  boz_multiplayer_trace("address text in %s", addr ? addr : "(null)");
  if (!result || !addr || inet_pton(AF_INET, addr, result) != 1) {
    socket_error = S3E_SOCKET_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  return S3E_RESULT_SUCCESS;
}

char *s3eInetNtoa(s3eInetIPAddress addr, char *buf, int len) {
  struct in_addr in;
  in.s_addr = addr;
  if (buf) {
    return inet_ntop(AF_INET, &in, buf, (socklen_t)len) ? buf : NULL;
  }
  char *allocated = s3eMallocBase(16);
  if (!allocated) {
    return NULL;
  }
  return inet_ntop(AF_INET, &in, allocated, 16) ? allocated : NULL;
}

const char *s3eInetToString(const s3eInetAddress *s, s3eBool port) {
  if (!s) {
    return "";
  }
#ifdef BOZ_ANDROID_PEER_TEST
  /* The Android library formats only addresses whose type is set. The game
   * leaves it unset in its join announcements. */
  if ((s->m_Type & S3E_SOCKET_ADDR_ANYIP) == 0) {
    return "";
  }
#endif
  s3eInetAddress *mut = (s3eInetAddress *)s;
  char addr[64] = "";
  struct in_addr in = {.s_addr = s->m_IPAddress};
  inet_ntop(AF_INET, &in, addr, sizeof(addr));
  if (port) {
    snprintf(mut->m_String, sizeof(mut->m_String), "%s:%u", addr, ntohs(s->m_Port));
  } else {
    snprintf(mut->m_String, sizeof(mut->m_String), "%s", addr);
  }
  boz_multiplayer_trace("address text out %s", mut->m_String);
  return mut->m_String;
}

s3eResult s3eInetLookup(const char *hostname, s3eInetAddress *addr, s3eCallback func, void *userData, s3eSocketDomain famHint, int maxIPs) {
  (void)famHint;
  (void)maxIPs;

  if (!hostname || !addr) {
    socket_error = S3E_SOCKET_ERR_PARAM;

    return S3E_RESULT_ERROR;
  }
  if (inet_lookup.pending) {
    socket_error = S3E_SOCKET_ERR_ALREADY;

    return S3E_RESULT_ERROR;
  }
  struct addrinfo hints;
  struct addrinfo *res = NULL;
  const char *lookup_hostname = hostname;
  if (s3e_vita_host && s3e_vita_host->hostname_override) {
    const char *override = s3e_vita_host->hostname_override(hostname);
    if (override && override[0]) {
      lookup_hostname = override;
    }
  }
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  int gai_result = getaddrinfo(lookup_hostname, NULL, &hints, &res);
  if ((gai_result != 0 || !res) && !sce_net_ready && ensure_sce_net()) {

    gai_result = getaddrinfo(lookup_hostname, NULL, &hints, &res);
  }
  if (gai_result != 0 || !res) {
    socket_error = S3E_SOCKET_ERR_UNKNOWN_HOST;

    if (func) {
      inet_lookup.pending = 1;
      inet_lookup.succeeded = 0;
      inet_lookup.callback = func;
      inet_lookup.user_data = userData;
      inet_lookup.address = addr;
      return S3E_RESULT_SUCCESS;
    }
    return S3E_RESULT_ERROR;
  }
  uint16 port = addr->m_Port;
  fill_s3e_address(addr, (struct sockaddr_in *)res->ai_addr);
  addr->m_Port = port ?: htons(80);

  freeaddrinfo(res);
  if (func) {
    inet_lookup.pending = 1;
    inet_lookup.succeeded = 1;
    inet_lookup.callback = func;
    inet_lookup.user_data = userData;
    inet_lookup.address = addr;
  }
  return S3E_RESULT_SUCCESS;
}

void s3eInetLookupCancel(void) {

  memset(&inet_lookup, 0, sizeof(inet_lookup));
}

s3eSocket *s3eSocketCreate(s3eSocketType type, int domain) {

  if (domain == S3E_SOCKET_UNSPEC || domain == 0x100) {
    domain = S3E_SOCKET_INET;
  }
  if (domain != S3E_SOCKET_INET || (type != S3E_SOCKET_TCP && type != S3E_SOCKET_UDP)) {
    socket_error = S3E_SOCKET_ERR_UNSUPPORTED;

    return NULL;
  }
  int fd = sceNetSocket("boz_s3e", SCE_NET_AF_INET, type == S3E_SOCKET_TCP ? SCE_NET_SOCK_STREAM : SCE_NET_SOCK_DGRAM,
                        type == S3E_SOCKET_TCP ? SCE_NET_IPPROTO_TCP : SCE_NET_IPPROTO_UDP);
  if (fd < 0) {
    int create_error = sce_net_errno_value(fd);

    if (sce_net_error_is_not_init(create_error) && ensure_sce_net()) {
      fd = sceNetSocket("boz_s3e", SCE_NET_AF_INET, type == S3E_SOCKET_TCP ? SCE_NET_SOCK_STREAM : SCE_NET_SOCK_DGRAM,
                        type == S3E_SOCKET_TCP ? SCE_NET_IPPROTO_TCP : SCE_NET_IPPROTO_UDP);

    }
  }
  if (fd < 0) {
    set_socket_error_from_sce_result(fd);

    return NULL;
  }
  sce_net_ready = 1;
  if (!set_sce_nonblocking(fd)) {
    sceNetSocketClose(fd);

    return NULL;
  }
  s3eSocket *sock = calloc(1, sizeof(*sock));
  if (!sock) {
    sceNetSocketClose(fd);
    socket_error = S3E_SOCKET_ERR_TOO_MANY;
    return NULL;
  }
  sock->magic = 0x424f5a53;
  sock->fd = fd;
  sock->type = type;
  if (!track_socket(sock)) {
    sceNetSocketClose(fd);
    free(sock);
    socket_error = S3E_SOCKET_ERR_TOO_MANY;
    return NULL;
  }
  return sock;
}

s3eResult s3eSocketClose(s3eSocket *socket_obj) {
  if (!valid_socket(socket_obj)) {
    socket_error = S3E_SOCKET_ERR_PARAM;

    return S3E_RESULT_ERROR;
  }

  for (unsigned i = 0; i < sizeof(socket_list) / sizeof(socket_list[0]); i++) {
    if (socket_list[i] == socket_obj) {
      socket_list[i] = NULL;
    }
  }
  sceNetSocketClose(socket_obj->fd);
  memset(socket_obj, 0, sizeof(*socket_obj));
  free(socket_obj);
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSocketBind(s3eSocket *sock, const s3eInetAddress *addr, uint8 reuseAddress) {
  if (!valid_socket(sock)) {
    socket_error = S3E_SOCKET_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  if (reuseAddress) {
    int yes = 1;
    sceNetSetsockopt(sock->fd, SCE_NET_SOL_SOCKET, SCE_NET_SO_REUSEADDR, &yes, sizeof(yes));
  }
  s3eInetAddress remapped_addr;
  const s3eInetAddress *bind_addr = addr;
  if (addr && addr->m_Port && s3e_vita_host && s3e_vita_host->socket_bind_port) {
    uint16 original_port = ntohs(addr->m_Port);
    uint16 remapped_port = s3e_vita_host->socket_bind_port(original_port);
    if (remapped_port != original_port) {
      remapped_addr = *addr;
      remapped_addr.m_Port = htons(remapped_port);
      bind_addr = &remapped_addr;

    }
  }
  SceNetSockaddrIn sin;
  unsigned int len = fill_sce_sockaddr(bind_addr, &sin);
  int result = sceNetBind(sock->fd, (const SceNetSockaddr *)&sin, len);
  if (result < 0) {
    set_socket_error_from_sce_result(result);

    return S3E_RESULT_ERROR;
  }

  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSocketListen(s3eSocket *s, uint16 backlog) {
  if (!valid_socket(s)) {
    socket_error = S3E_SOCKET_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  int result = sceNetListen(s->fd, backlog);
  if (result < 0) {
    set_socket_error_from_sce_result(result);
    return S3E_RESULT_ERROR;
  }
  return S3E_RESULT_SUCCESS;
}

s3eSocket *s3eSocketAccept(s3eSocket *s, s3eInetAddress *addr, s3eSocketCallbackFn callback, void *userdata) {
  if (!valid_socket(s)) {
    socket_error = S3E_SOCKET_ERR_PARAM;
    return NULL;
  }
  SceNetSockaddrIn sin;
  unsigned int len = sizeof(sin);
  int fd = sceNetAccept(s->fd, (SceNetSockaddr *)&sin, &len);
  if (fd < 0) {
    set_socket_error_from_sce_result(fd);
    if (callback && socket_error == S3E_SOCKET_ERR_WOULDBLOCK) {
      s->readable = callback;
      s->readable_system_data = NULL;
      s->readable_user_data = userdata;
    }
    return NULL;
  }
  if (!set_sce_nonblocking(fd)) {
    sceNetSocketClose(fd);
    return NULL;
  }
  fill_s3e_address_from_sce(addr, &sin);
  s3eSocket *accepted = calloc(1, sizeof(*accepted));
  if (!accepted) {
    sceNetSocketClose(fd);
    socket_error = S3E_SOCKET_ERR_TOO_MANY;
    return NULL;
  }
  accepted->magic = 0x424f5a53;
  accepted->fd = fd;
  accepted->type = s->type;
  if (!track_socket(accepted)) {
    sceNetSocketClose(fd);
    free(accepted);
    socket_error = S3E_SOCKET_ERR_TOO_MANY;
    return NULL;
  }
  return accepted;
}

s3eResult s3eSocketConnect(s3eSocket *sock, const s3eInetAddress *addr, s3eSocketCallbackFn func, void *userdata) {
  if (!valid_socket(sock) || !addr) {
    socket_error = S3E_SOCKET_ERR_PARAM;

    return S3E_RESULT_ERROR;
  }

  if (func) {
    sock->connect_cb = func;
    sock->connect_user_data = userdata;
  }
  SceNetSockaddrIn sin;
  unsigned int len = fill_sce_sockaddr(addr, &sin);
  int rc = sceNetConnect(sock->fd, (const SceNetSockaddr *)&sin, len);
  int connect_errno = rc == 0 ? 0 : sce_net_errno_value(rc);

  if (rc == 0 || sce_socket_error_is_connected(connect_errno)) {
    if (sock->type == S3E_SOCKET_TCP && func) {
      socket_error = S3E_SOCKET_ERR_INPROGRESS;

      return S3E_RESULT_ERROR;
    }
    socket_error = S3E_SOCKET_ERR_NONE;

    return S3E_RESULT_SUCCESS;
  }
  if (sce_socket_error_is_async(connect_errno)) {
    socket_error = connect_errno == SCE_NET_EALREADY || (uint32)connect_errno == SCE_NET_ERROR_EALREADY ? S3E_SOCKET_ERR_ALREADY : S3E_SOCKET_ERR_INPROGRESS;

    return S3E_RESULT_ERROR;
  }
  set_socket_error_from_sce_code(connect_errno);

  return S3E_RESULT_ERROR;
}

static int socket_send_http10_copy(s3eSocket *sock, const char *buf, s3e_size_t len) {
  const char http11[] = "HTTP/1.1";
  if (len < sizeof(http11) - 1 || len > 4096 || (strncmp(buf, "GET ", 4) != 0 && strncmp(buf, "POST ", 5) != 0 && strncmp(buf, "HEAD ", 5) != 0)) {
    return sceNetSend(sock->fd, buf, len, SCE_NET_MSG_DONTWAIT);
  }

  const char *header_end = NULL;
  for (s3e_size_t i = 0; i + 3 < len; i++) {
    if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
      header_end = buf + i + 4;
      break;
    }
  }
  if (!header_end) {
    return sceNetSend(sock->fd, buf, len, SCE_NET_MSG_DONTWAIT);
  }

  char request[4096];
  memcpy(request, buf, len);
  char *version = NULL;
  for (s3e_size_t i = 0; i + sizeof(http11) - 1 <= len; i++) {
    if (memcmp(request + i, http11, sizeof(http11) - 1) == 0) {
      version = request + i;
      break;
    }
  }
  if (!version || version >= header_end) {
    return sceNetSend(sock->fd, buf, len, SCE_NET_MSG_DONTWAIT);
  }

  version[7] = '0';
  return sceNetSend(sock->fd, request, len, SCE_NET_MSG_DONTWAIT);
}

static int parse_http_content_length(const char *header, uint32 len, uint64 *out) {
  static const char name[] = "Content-Length:";
  uint32 name_len = (uint32)(sizeof(name) - 1);
  for (uint32 i = 0; i + name_len <= len; i++) {
    if (i != 0 && header[i - 1] != '\n') {
      continue;
    }
    if (strncasecmp(header + i, name, name_len) != 0) {
      continue;
    }
    i += name_len;
    while (i < len && (header[i] == ' ' || header[i] == '\t')) {
      i++;
    }
    uint64 value = 0;
    int have_digit = 0;
    while (i < len && header[i] >= '0' && header[i] <= '9') {
      value = value * 10u + (uint64)(header[i] - '0');
      have_digit = 1;
      i++;
    }
    if (have_digit) {
      *out = value;
      return 1;
    }
  }
  return 0;
}

static void socket_track_http_response(s3eSocket *sock, const char *buf, int len) {
  if (len <= 0 || sock->http_eof_pending) {
    return;
  }

  if (!sock->http_header_done) {
    uint32 old_size = sock->http_header_size;
    uint32 copy = (uint32)len;
    if (copy > BOZ_HTTP_HEADER_CAPTURE_MAX - sock->http_header_size) {
      copy = BOZ_HTTP_HEADER_CAPTURE_MAX - sock->http_header_size;
    }
    if (copy > 0) {
      memcpy(sock->http_header + sock->http_header_size, buf, copy);
      sock->http_header_size += copy;
    }

    int header_end = -1;
    for (uint32 i = 0; i + 3 < sock->http_header_size; i++) {
      if (sock->http_header[i] == '\r' && sock->http_header[i + 1] == '\n' && sock->http_header[i + 2] == '\r' && sock->http_header[i + 3] == '\n') {
        header_end = (int)i + 4;
        break;
      }
    }

    if (header_end >= 0) {
      sock->http_header_done = 1;
      if (sock->http_header_size >= 5 && memcmp(sock->http_header, "HTTP/", 5) == 0 &&
          parse_http_content_length(sock->http_header, (uint32)header_end, &sock->http_content_length)) {
        uint32 header_bytes_from_this_recv = 0;
        if ((uint32)header_end > old_size) {
          header_bytes_from_this_recv = (uint32)header_end - old_size;
          if (header_bytes_from_this_recv > (uint32)len) {
            header_bytes_from_this_recv = (uint32)len;
          }
        }
        sock->http_body_received += (uint32)len - header_bytes_from_this_recv;

      }
    } else if (sock->http_header_size == BOZ_HTTP_HEADER_CAPTURE_MAX) {
      sock->http_header_done = 1;
    }
  } else if (sock->http_content_length) {
    sock->http_body_received += (uint32)len;
  }

  if (sock->http_content_length && sock->http_body_received >= sock->http_content_length) {
    sock->http_eof_pending = 1;

  }
}

s3e_ssize_t s3eSocketSend(s3eSocket *sock, const char *buf, s3e_size_t len, int flags) {
  (void)flags;
  if (!valid_socket(sock) || !buf) {
    socket_error = S3E_SOCKET_ERR_PARAM;

    return -1;
  }
  int sent = socket_send_http10_copy(sock, buf, len);
  boz_multiplayer_trace("tcp> size=%u result=%d", (unsigned)len, sent);
  if (sent < 0) {
    set_socket_error_from_sce_result(sent);
    return -1;
  }
  return sent;
}

s3e_ssize_t s3eSocketRecv(s3eSocket *sock, char *buf, s3e_size_t len, int flags) {
  (void)flags;
  if (!valid_socket(sock) || !buf) {
    socket_error = S3E_SOCKET_ERR_PARAM;

    return -1;
  }
  if (sock->http_eof_pending) {
    socket_error = S3E_SOCKET_ERR_NONE;
    return 0;
  }
  int got = sceNetRecv(sock->fd, buf, len, SCE_NET_MSG_DONTWAIT);
  if (got < 0) {
    set_socket_error_from_sce_result(got);
    return -1;
  } else if (got > 0) {
    boz_multiplayer_trace("tcp< size=%d", got);
    socket_track_http_response(sock, buf, got);
  }
  return got;
}

s3e_ssize_t s3eSocketSendTo(s3eSocket *s, const char *buf, s3e_size_t len, int flags, const s3eInetAddress *to) {
  (void)flags;
  if (!valid_socket(s) || !buf || !to) {
    socket_error = S3E_SOCKET_ERR_PARAM;
    return -1;
  }
  if (boz_multiplayer_crossplay_redirect_probe(s->fd, buf, (uint32_t)len, to->m_IPAddress, to->m_Port)) {
    return (s3e_ssize_t)len;
  }
  SceNetSockaddrIn sin;
  unsigned int slen = fill_sce_sockaddr(to, &sin);
  int sent = sceNetSendto(s->fd, buf, len, SCE_NET_MSG_DONTWAIT, (const SceNetSockaddr *)&sin, slen);
  boz_multiplayer_trace_datagram("udp>", to->m_IPAddress, to->m_Port, buf, (int)len, sent);
  if (sent < 0) {
    set_socket_error_from_sce_result(sent);
    return -1;
  }
  return sent;
}

s3e_ssize_t s3eSocketRecvFrom(s3eSocket *s, char *buf, s3e_size_t len, int flags, s3eInetAddress *from) {
  (void)flags;
  if (!valid_socket(s) || !buf) {
    socket_error = S3E_SOCKET_ERR_PARAM;
    return -1;
  }
  boz_multiplayer_crossplay_poll_host_search(s->fd);
  SceNetSockaddrIn sin;
  unsigned int slen = sizeof(sin);
  int got = sceNetRecvfrom(s->fd, buf, len, SCE_NET_MSG_DONTWAIT, (SceNetSockaddr *)&sin, &slen);
  boz_multiplayer_trace_flush();
  if (got < 0) {
    set_socket_error_from_sce_result(got);
    if (socket_error != S3E_SOCKET_ERR_WOULDBLOCK) {
      boz_multiplayer_trace("udp< error=0x%08x", (unsigned)got);
    }
    return -1;
  } else {
    fill_s3e_address_from_sce(from, &sin);
    boz_multiplayer_trace_datagram("udp<", sin.sin_addr.s_addr, sin.sin_port, buf, got, got);
  }
  return got;
}

s3eResult s3eSocketGetLocalName(s3eSocket *sock, s3eInetAddress *addr) {
  if (!valid_socket(sock) || !addr) {
    socket_error = S3E_SOCKET_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  SceNetSockaddrIn sin;
  unsigned int len = sizeof(sin);
  int result = sceNetGetsockname(sock->fd, (SceNetSockaddr *)&sin, &len);
  if (result < 0) {
    set_socket_error_from_sce_result(result);
    return S3E_RESULT_ERROR;
  }
  fill_s3e_address_from_sce(addr, &sin);

  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSocketGetPeerName(s3eSocket *sock, s3eInetAddress *addr) {
  if (!valid_socket(sock) || !addr) {
    socket_error = S3E_SOCKET_ERR_PARAM;
    return S3E_RESULT_ERROR;
  }
  SceNetSockaddrIn sin;
  unsigned int len = sizeof(sin);
  int result = sceNetGetpeername(sock->fd, (SceNetSockaddr *)&sin, &len);
  if (result < 0) {
    set_socket_error_from_sce_result(result);
    return S3E_RESULT_ERROR;
  }
  fill_s3e_address_from_sce(addr, &sin);

  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSocketReadable(s3eSocket *s, s3eSocketCallbackFn readable, void *userData) {
  if (!valid_socket(s)) {
    socket_error = S3E_SOCKET_ERR_PARAM;

    return S3E_RESULT_ERROR;
  }
  s->readable = readable;
  s->readable_system_data = readable ? s : NULL;
  s->readable_user_data = readable ? userData : NULL;
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSocketWritable(s3eSocket *s, s3eSocketCallbackFn writable, void *data) {
  if (!valid_socket(s)) {
    socket_error = S3E_SOCKET_ERR_PARAM;

    return S3E_RESULT_ERROR;
  }
  s->writable = writable;
  s->writable_system_data = writable ? s : NULL;
  s->writable_user_data = writable ? data : NULL;

  return S3E_RESULT_SUCCESS;
}

s3eSocketErrors s3eSocketGetError(void) {
  int error = socket_error;
  socket_error = S3E_SOCKET_ERR_NONE;
  return (s3eSocketErrors)error;
}

int32 s3eSocketGetInt(s3eSocketProperty socketProperty) {

  switch (socketProperty) {
  case S3E_SOCKET_MAX_SOCKETS:
    return 64;
  case S3E_SOCKET_NETWORK_AVAILABLE:

    return 1;
  case S3E_SOCKET_NETWORK_TYPE:

    return 3;
  case S3E_SOCKET_UDP_AVAILABLE:
    return 1;
  default:

    socket_error = S3E_SOCKET_ERR_PARAM;
    return -1;
  }
}

const char *s3eSocketGetString(s3eSocketProperty socketProperty) {
  if (socketProperty == S3E_SOCKET_HOSTNAME) {
    gethostname(socket_hostname, sizeof(socket_hostname));
    socket_hostname[sizeof(socket_hostname) - 1] = '\0';
    return socket_hostname;
  }
  return socket_empty_string;
}

int32 s3eAudioGetInt(s3eAudioProperty property) {
  pthread_mutex_lock(&audio_mutex);
  int status = audio_status;
  int volume = audio_volume;
  int channel = audio_channel;
  int rate = audio_rate;
  uint64 position_fp = audio_position_fp;
  uint64 duration_frames = audio_duration_frames;
  pthread_mutex_unlock(&audio_mutex);

  switch (property) {
  case S3E_AUDIO_VOLUME:
    return volume;
  case S3E_AUDIO_STATUS:
    return status;
  case S3E_AUDIO_POSITION:
    return rate ? (int32)(((position_fp >> 16) * 1000) / (uint32)rate) : 0;
  case S3E_AUDIO_VOLUME_DEFAULT:
    return 0x100;
  case S3E_AUDIO_CHANNEL:
    return channel;
  case S3E_AUDIO_NUM_CHANNELS:
    return 1;
  case S3E_AUDIO_AVAILABLE:
    return sound_port >= 0;
  case S3E_AUDIO_MUTES_S3ESOUND:
    return 0;
  case S3E_AUDIO_DURATION:
    return rate ? (int32)((duration_frames * 1000) / (uint32)rate) : 0;
  case S3E_AUDIO_PLAYBACK_FROM_HTTP_AVAILABLE:
    return 0;
  default:
    return 0;
  }
}

s3eResult s3eAudioSetInt(s3eAudioProperty property, int32 value) {
  pthread_mutex_lock(&audio_mutex);
  if (property == S3E_AUDIO_VOLUME) {
    audio_volume = sound_clip_volume(value);
  } else if (property == S3E_AUDIO_CHANNEL) {
    audio_channel = value;
    if (audio_channel < 0 || audio_channel >= BOZ_SOUND_CHANNELS) {
      audio_channel = 0;
    }
  }
  pthread_mutex_unlock(&audio_mutex);
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eAudioRegister(s3eAudioCallback cbid, s3eCallback fn, void *userData) {
  if (cbid != S3E_AUDIO_STOP || !fn) {
    return S3E_RESULT_ERROR;
  }
  return callback_register(audio_callbacks, BOZ_MAX_CALLBACKS, cbid, fn, userData);
}

s3eResult s3eAudioPlay(const char *filename, uint32 repeatCount) {
  if (!filename) {
    return S3E_RESULT_ERROR;
  }

  char path[512];
  struct stat st;
  if (!resolve_existing_read_path(filename, path, sizeof(path)) || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
    set_file_error(S3E_FILE_ERR_NOT_FOUND);
    return S3E_RESULT_ERROR;
  }

  BozAudioRequest request;
  memset(&request, 0, sizeof(request));
  request.kind = BOZ_AUDIO_SOURCE_PATH;
  request.repeat = repeatCount;
  snprintf(request.path, sizeof(request.path), "%s", path);

  s3eAudioStop();

  s3eResult result = audio_stream_enqueue(&request);
  if (result != S3E_RESULT_SUCCESS) {
    pthread_mutex_lock(&audio_mutex);
    audio_status = S3E_AUDIO_STOPPED;
    pthread_mutex_unlock(&audio_mutex);
  }
  return result;
}

s3eResult s3eAudioPlayFromBuffer(void *buffer, uint32 bufferLen, uint32 repeatCount) {
  if (!buffer || !bufferLen) {
    return S3E_RESULT_ERROR;
  }

  uint8 *owned_buffer = malloc(bufferLen);
  if (!owned_buffer) {
    memory_error = S3E_MEMORY_ERR_NO_MEM;
    return S3E_RESULT_ERROR;
  }
  memcpy(owned_buffer, buffer, bufferLen);

  BozAudioRequest request;
  memset(&request, 0, sizeof(request));
  request.kind = BOZ_AUDIO_SOURCE_MEMORY;
  request.buffer = owned_buffer;
  request.buffer_len = bufferLen;
  request.repeat = repeatCount;

  s3eAudioStop();
  s3eResult result = audio_stream_enqueue(&request);
  free(request.buffer);

  if (result != S3E_RESULT_SUCCESS) {
    pthread_mutex_lock(&audio_mutex);
    audio_status = S3E_AUDIO_STOPPED;
    pthread_mutex_unlock(&audio_mutex);
  }
  return result;
}

void s3eAudioStop(void) {
  pthread_mutex_lock(&audio_mutex);
  int was_active = audio_status != S3E_AUDIO_STOPPED;
  audio_stream_next_generation_locked();
  audio_stream_discard_pending_locked();
  audio_stream_reset_locked();
  audio_status = S3E_AUDIO_STOPPED;
  audio_stop_pending = 0;
  pthread_cond_broadcast(&audio_cond);
  pthread_mutex_unlock(&audio_mutex);
  if (was_active) {
    audio_fire_stop_callback();
  }
}

s3eResult s3eAudioPause(void) {
  pthread_mutex_lock(&audio_mutex);
  if (audio_status == S3E_AUDIO_PLAYING) {
    audio_status = S3E_AUDIO_PAUSED;
  }
  pthread_mutex_unlock(&audio_mutex);
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eAudioResume(void) {
  pthread_mutex_lock(&audio_mutex);
  if (audio_status == S3E_AUDIO_PAUSED) {
    audio_status = S3E_AUDIO_PLAYING;
  }
  pthread_cond_broadcast(&audio_cond);
  pthread_mutex_unlock(&audio_mutex);
  return S3E_RESULT_SUCCESS;
}

s3eBool s3eAudioIsPlaying(void) {
  pthread_mutex_lock(&audio_mutex);
  s3eBool playing = audio_status == S3E_AUDIO_PLAYING;
  pthread_mutex_unlock(&audio_mutex);
  return playing;
}

int32 s3eSoundGetInt(s3eSoundProperty property) {
  switch (property) {
  case S3E_SOUND_VOLUME:
    return sound_volume;
  case S3E_SOUND_OUTPUT_FREQ:
    return BOZ_AUDIO_OUTPUT_FREQ;
  case S3E_SOUND_DEFAULT_FREQ:
    return sound_default_freq;
  case S3E_SOUND_NUM_CHANNELS:
    return BOZ_SOUND_CHANNELS;
  case S3E_SOUND_USED_CHANNELS: {
    uint32 mask = 0;
    pthread_mutex_lock(&sound_mutex);
    sound_init_channels_locked();
    for (int i = 0; i < BOZ_SOUND_CHANNELS && i < 32; i++) {
      if (sound_channels[i].status != BOZ_SOUND_CHANNEL_STOPPED) {
        mask |= (uint32)1u << i;
      }
    }
    int channel_count = BOZ_SOUND_CHANNELS;
    if (channel_count <= 0) {
      mask = UINT32_MAX;
    } else if (channel_count < 32) {
      uint32 valid_mask = (((uint32)1u << channel_count) - 1u);
      mask |= ~valid_mask;
    }
    pthread_mutex_unlock(&sound_mutex);
    return (int32)mask;
  }
  case S3E_SOUND_AVAILABLE:
    return sound_port >= 0;
  case S3E_SOUND_VOLUME_DEFAULT:
    return BOZ_SOUND_DEFAULT_VOLUME;
  case S3E_SOUND_STEREO_ENABLED:
    return 1;
  default:
    return -1;
  }
}

s3eResult s3eSoundSetInt(s3eSoundProperty property, int32 value) {
  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  switch (property) {
  case S3E_SOUND_VOLUME:
    sound_volume = sound_clip_volume(value);
    pthread_mutex_unlock(&sound_mutex);
    return S3E_RESULT_SUCCESS;
  case S3E_SOUND_DEFAULT_FREQ:
    if (value <= 0 || value > 0x40000) {
      pthread_mutex_unlock(&sound_mutex);
      return S3E_RESULT_ERROR;
    }
    sound_default_freq = value;
    for (int i = 0; i < BOZ_SOUND_CHANNELS; i++) {
      if (sound_channels[i].rate_uses_default) {
        sound_channels[i].rate = sound_default_freq;
        sound_channels[i].pitch = 0x10000;
      }
    }
    pthread_mutex_unlock(&sound_mutex);
    return S3E_RESULT_SUCCESS;
  default:
    pthread_mutex_unlock(&sound_mutex);
    return S3E_RESULT_ERROR;
  }
}

int s3eSoundGetFreeChannel(void) {
  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  for (int i = 0; i < BOZ_SOUND_CHANNELS; i++) {
    if (sound_channels[i].status == BOZ_SOUND_CHANNEL_STOPPED) {
      pthread_mutex_unlock(&sound_mutex);
      return i;
    }
  }
  pthread_mutex_unlock(&sound_mutex);
  return -1;
}

s3eResult s3eSoundChannelPlay(int channel, int16 *start, uint32 numSamples, int32 repeat, int32 loopfrom) {
    if (channel < 0 || channel >= BOZ_SOUND_CHANNELS) {
    return S3E_RESULT_ERROR;
  }
  if (!start || !numSamples) {
    return S3E_RESULT_ERROR;
  }

  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  sound_channels[channel].generation = ++sound_generation_counter;
  sound_channels[channel].status = BOZ_SOUND_CHANNEL_STOPPED;
  sound_callbacks_wait_idle_locked(&sound_channels[channel]);
  sound_channels[channel].generation = ++sound_generation_counter;
  sound_channels[channel].status = BOZ_SOUND_CHANNEL_PLAYING;
  sound_channels[channel].samples = start;
  sound_channels[channel].num_samples = numSamples;
  sound_channels[channel].loop_from = loopfrom >= 0 ? (uint32)loopfrom : 0;
  sound_channels[channel].position = 0;
  sound_channels[channel].position_fp = 0;
  sound_channels[channel].repeat = repeat < 0 ? 1 : repeat;
  sound_channels[channel].orig_start = start;
  sound_channels[channel].orig_num_samples = numSamples;
  sound_channels[channel].orig_repeat = repeat < 0 ? 1u : (uint32)repeat;
  sound_channels[channel].end_pending = 0;
  sound_channels[channel].stop_pending = 0;
  memset(&sound_channels[channel].end_info, 0, sizeof(sound_channels[channel].end_info));
  if (!sound_channels[channel].rate) {
    sound_channels[channel].rate = sound_default_freq;
    sound_channels[channel].rate_uses_default = 1;
  }
  if (!sound_channels[channel].pitch) {
    sound_channels[channel].pitch = sound_pitch_from_rate(sound_channels[channel].rate);
  }
  pthread_mutex_unlock(&sound_mutex);
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSoundChannelStop(int channel) {
  if (channel < 0 || channel >= BOZ_SOUND_CHANNELS) {
    return S3E_RESULT_ERROR;
  }
  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  sound_channel_stop_locked(&sound_channels[channel], 0);
  sound_channels[channel].end_pending = 0;
  sound_channels[channel].stop_pending = 0;
  sound_callbacks_wait_idle_locked(&sound_channels[channel]);
  pthread_mutex_unlock(&sound_mutex);
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSoundChannelPause(int channel) {
  if (channel < 0 || channel >= BOZ_SOUND_CHANNELS) {
    return S3E_RESULT_ERROR;
  }
  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  if (sound_channels[channel].status == BOZ_SOUND_CHANNEL_PLAYING) {
    sound_channels[channel].generation = ++sound_generation_counter;
    sound_channels[channel].status = BOZ_SOUND_CHANNEL_PAUSED;
  }
  pthread_mutex_unlock(&sound_mutex);
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSoundChannelResume(int channel) {
  if (channel < 0 || channel >= BOZ_SOUND_CHANNELS) {
    return S3E_RESULT_ERROR;
  }
  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  if (sound_channels[channel].status == BOZ_SOUND_CHANNEL_PAUSED) {
    sound_channels[channel].generation = ++sound_generation_counter;
    sound_channels[channel].status = BOZ_SOUND_CHANNEL_PLAYING;
  }
  pthread_mutex_unlock(&sound_mutex);
  return S3E_RESULT_SUCCESS;
}

int32 s3eSoundChannelGetInt(int channel, s3eSoundChannelProperty property) {
  if (channel < 0 || channel >= BOZ_SOUND_CHANNELS) {
    return -1;
  }
  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  int32 result;
  switch (property) {
  case S3E_CHANNEL_PITCH:
    result = sound_channels[channel].pitch;
    break;
  case S3E_CHANNEL_RATE:
    result = sound_channels[channel].rate;
    break;
  case S3E_CHANNEL_USERVAR:
    result = sound_channels[channel].uservar;
    break;
  case S3E_CHANNEL_VOLUME:
    result = sound_channels[channel].volume;
    break;
  case S3E_CHANNEL_STATUS:
    result = sound_channels[channel].status == BOZ_SOUND_CHANNEL_PLAYING;
    break;
  case S3E_CHANNEL_PAUSED:
    result = sound_channels[channel].status == BOZ_SOUND_CHANNEL_PAUSED;
    break;
  default:
    pthread_mutex_unlock(&sound_mutex);
    return -1;
  }
  pthread_mutex_unlock(&sound_mutex);
  return result;
}

s3eResult s3eSoundChannelSetInt(int channel, s3eSoundChannelProperty property, int32 value) {
  if (channel < 0 || channel >= BOZ_SOUND_CHANNELS) {
    return S3E_RESULT_ERROR;
  }
  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  switch (property) {
  case S3E_CHANNEL_PITCH: {
    if (value <= 0) {
      pthread_mutex_unlock(&sound_mutex);
      return S3E_RESULT_ERROR;
    }
    sound_channels[channel].pitch = value;
    sound_channels[channel].rate = sound_rate_from_pitch(value);
    sound_channels[channel].rate_uses_default = 0;
    if (sound_channels[channel].rate <= 0) {
      sound_channels[channel].rate = 1;
    }
    break;
  }
  case S3E_CHANNEL_RATE: {
    int rate = sound_clip_rate(value);
    if (rate <= 0) {
      pthread_mutex_unlock(&sound_mutex);
      return S3E_RESULT_ERROR;
    }
    sound_channels[channel].rate = rate;
    sound_channels[channel].pitch = sound_pitch_from_rate(rate);
    sound_channels[channel].rate_uses_default = 0;
    break;
  }
  case S3E_CHANNEL_USERVAR:
    sound_channels[channel].uservar = value;
    break;
  case S3E_CHANNEL_VOLUME:
    sound_channels[channel].volume = sound_clip_volume(value);
    break;
  default:
    pthread_mutex_unlock(&sound_mutex);
    return S3E_RESULT_ERROR;
  }
  pthread_mutex_unlock(&sound_mutex);
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSoundChannelRegister(int channel, s3eSoundChannelCallback cbid, s3eCallback func, void *userData) {
  if (channel < 0 || channel >= BOZ_SOUND_CHANNELS || cbid >= S3E_CHANNEL_CALLBACK_MAX || !func) {
    return S3E_RESULT_ERROR;
  }
  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  sound_channels[channel].callbacks[cbid] = NULL;
  sound_channels[channel].callback_user_data[cbid] = NULL;
  sound_channels[channel].generation = ++sound_generation_counter;
  sound_callback_wait_idle_locked(&sound_channels[channel], cbid);
  sound_channels[channel].callbacks[cbid] = func;
  sound_channels[channel].callback_user_data[cbid] = userData;
  sound_channels[channel].generation = ++sound_generation_counter;
  pthread_mutex_unlock(&sound_mutex);
  return S3E_RESULT_SUCCESS;
}

s3eResult s3eSoundChannelUnRegister(int channel, s3eSoundChannelCallback cbid) {
  if (channel < 0 || channel >= BOZ_SOUND_CHANNELS || cbid >= S3E_CHANNEL_CALLBACK_MAX) {
    return S3E_RESULT_ERROR;
  }
  pthread_mutex_lock(&sound_mutex);
  sound_init_channels_locked();
  sound_channels[channel].generation = ++sound_generation_counter;
  sound_channels[channel].callbacks[cbid] = NULL;
  sound_channels[channel].callback_user_data[cbid] = NULL;
  sound_callback_wait_idle_locked(&sound_channels[channel], cbid);
  pthread_mutex_unlock(&sound_mutex);
  return S3E_RESULT_SUCCESS;
}

int32 s3eVideoGetInt(s3eVideoProperty property) {
  (void)property;
  return 0;
}

s3eResult s3eVideoPlay(const char *filename, uint32 repeatCount, int32 x, int32 y, int32 width, int32 height) {
  (void)filename;
  (void)repeatCount;
  (void)x;
  (void)y;
  (void)width;
  (void)height;
  return S3E_RESULT_ERROR;
}

void s3eVideoStop(void) {}

s3eResult s3eVideoResume(void) { return S3E_RESULT_ERROR; }

int32 s3eDebugGetInt(s3eDebugProperty property) {
  switch (property) {
  case S3E_DEBUG_TRACE_ENABLED:
  case S3E_DEBUG_ASSERT_ENABLED:
  case S3E_DEBUG_AVAILABLE:
    return 0;
  case S3E_DEBUG_FONT_SCALE:
    return 1;
  case S3E_DEBUG_FONT_WIDTH:
    return 8;
  case S3E_DEBUG_FONT_HEIGHT:
    return 12;
  default:
    return 0;
  }
}

s3eBool s3eDebugIsDebuggerPresent(void) { return S3E_FALSE; }

void s3eDebugOutputString(const char *pStr) { (void)pStr; }

void s3eDebugTraceLine(const char *string) { (void)string; }

void s3eDebugPrint(int x, int y, const char *string, s3eBool wrap) {
  (void)x;
  (void)y;
  (void)string;
  (void)wrap;
}

s3eErrorShowResult s3eDebugErrorShow(s3eMessageType type, const char *string) {
  (void)type;
  (void)string;
  return S3E_ERROR_SHOW_CONTINUE;
}

s3eErrorShowResult s3eDebugAssertShow(s3eMessageType type, const char *string) {
  (void)type;
  (void)string;
  return S3E_ERROR_SHOW_CONTINUE;
}

s3eResult s3eExtGetHash(uint32 hash, void *functions, uint32 functionsLen) {
  if (hash == BOZ_S3E_SOUND_RECORD_HASH) {
    if (functionsLen != BOZ_S3E_SOUND_RECORD_FUNCS_SIZE || !functions) {
      return S3E_RESULT_ERROR;
    }

    void **table = (void **)functions;
    table[0] = (void *)sound_record_get_error_string;
    table[1] = (void *)sound_record_get_error;
    table[2] = (void *)sound_record_get_int;
    table[3] = (void *)sound_record_set_int;
    table[4] = (void *)sound_record_register;
    table[5] = (void *)sound_record_unregister;
    return S3E_RESULT_SUCCESS;
  }

  if (hash == BOZ_S3E_ZEROCONF_HASH) {
    if (functionsLen != BOZ_S3E_ZEROCONF_FUNCS_SIZE || !functions) {
      return S3E_RESULT_ERROR;
    }

    void **table = (void **)functions;
    table[0] = (void *)zeroconf_start_search;
    table[1] = (void *)zeroconf_stop_search;
    table[2] = (void *)zeroconf_publish;
    table[3] = (void *)zeroconf_update_txt_record;
    table[4] = (void *)zeroconf_unpublish;

    return S3E_RESULT_SUCCESS;
  }

  if (hash == BOZ_S3E_ISDEVICE_HASH) {
    if (functionsLen != BOZ_S3E_ISDEVICE_FUNCS_SIZE || !functions) {
      return S3E_RESULT_ERROR;
    }

    void **table = (void **)functions;
    table[0] = (void *)isdevice_set_option3;
    table[1] = (void *)isdevice_set_option2;
    table[2] = (void *)isdevice_set_mode;
    table[3] = (void *)isdevice_get_screen_bucket;
    table[4] = (void *)isdevice_get_resource_info;

    return S3E_RESULT_SUCCESS;
  }

  if (hash == BOZ_S3E_TOUCHPAD_HASH) {
    if (!s3e_vita_touchpad_extension_enabled()) {
      if (functions && functionsLen) {
        memset(functions, 0, functionsLen);
      }
            return S3E_RESULT_ERROR;
    }

    if (functionsLen != BOZ_S3E_TOUCHPAD_FUNCS_SIZE || !functions) {
      return S3E_RESULT_ERROR;
    }

    void **table = (void **)functions;
    table[0] = (void *)touchpad_register;
    table[1] = (void *)touchpad_unregister;
    table[2] = (void *)touchpad_get_error_string;
    table[3] = (void *)touchpad_get_error;
    table[4] = (void *)touchpad_get_int;
        return S3E_RESULT_SUCCESS;
  }

  if (functions && functionsLen) {
    memset(functions, 0, functionsLen);
  }
  if (hash == BOZ_S3E_AUDIOUNIT_HASH) {
        return S3E_RESULT_ERROR;
  }
    return S3E_RESULT_ERROR;
}

uintptr_t s3e_vita_resolve(const char *symbol) {
#define RESOLVE(name)                                                                                                                                          \
  if (strcmp(symbol, #name) == 0)                                                                                                                              \
  return (uintptr_t)&name
  RESOLVE(s3eMallocBase);
  RESOLVE(s3eReallocBase);
  RESOLVE(s3eFreeBase);
  RESOLVE(s3eFileGetError);
  RESOLVE(s3eFileGetErrorString);
  RESOLVE(s3eFileAddUserFileSys);
  RESOLVE(s3eFileOpen);
  RESOLVE(s3eFileOpenFromMemory);
  RESOLVE(s3eFileClose);
  RESOLVE(s3eFileFlush);
  RESOLVE(s3eFileRead);
  RESOLVE(s3eFileWrite);
  RESOLVE(s3eFileGetChar);
  RESOLVE(s3eFilePutChar);
  RESOLVE(s3eFileSeek);
  RESOLVE(s3eFileTell);
  RESOLVE(s3eFileGetSize);
  RESOLVE(s3eFileGetFileInt);
  RESOLVE(s3eFileCheckExists);
  RESOLVE(s3eFileMakeDirectory);
  RESOLVE(s3eFileDelete);
  RESOLVE(s3eFileRename);
  RESOLVE(s3eFileListDirectory);
  RESOLVE(s3eFileListClose);
  RESOLVE(s3eKeyboardRegister);
  RESOLVE(s3eKeyboardUnRegister);
  RESOLVE(s3eKeyboardAnyKey);
  RESOLVE(s3eKeyboardGetState);
  RESOLVE(s3eKeyboardGetDisplayName);
  RESOLVE(s3eKeyboardSetInt);
  RESOLVE(s3eKeyboardGetInt);
  RESOLVE(s3eKeyboardClearState);
  RESOLVE(s3eKeyboardUpdate);
  RESOLVE(s3ePointerRegister);
  RESOLVE(s3ePointerUnRegister);
  RESOLVE(s3ePointerUpdate);
  RESOLVE(s3ePointerGetState);
  RESOLVE(s3ePointerGetX);
  RESOLVE(s3ePointerGetY);
  RESOLVE(s3ePointerGetError);
  RESOLVE(s3ePointerGetErrorString);
  RESOLVE(s3ePointerGetPressure);
  RESOLVE(s3ePointerGetTouchState);
  RESOLVE(s3ePointerGetTouchX);
  RESOLVE(s3ePointerGetTouchY);
  RESOLVE(s3ePointerGetTouchPressure);
  RESOLVE(s3ePointerGetInt);
  RESOLVE(s3ePointerSetInt);
  RESOLVE(s3eMemorySetUserMemMgr);
  RESOLVE(s3eMemoryGetInt);
  RESOLVE(s3eMemorySetInt);
  RESOLVE(s3eMemoryHeapCreate);
  RESOLVE(s3eConfigGetInt);
  RESOLVE(s3eConfigGetString);
  RESOLVE(s3eDeviceGetInt);
  RESOLVE(s3eDeviceGetString);
  RESOLVE(s3eDeviceSetInt);
  RESOLVE(s3eDeviceRegister);
  RESOLVE(s3eDeviceUnRegister);
  RESOLVE(s3eDeviceYield);
  RESOLVE(s3eDeviceYieldUntilEvent);
  RESOLVE(s3eDeviceCheckQuitRequest);
  RESOLVE(s3eDeviceRequestQuit);
  RESOLVE(s3eDeviceBacklightOn);
  RESOLVE(s3eDeviceAbort);
  RESOLVE(s3eDeviceExit);
  RESOLVE(s3eTimerGetMs);
  RESOLVE(s3eTimerGetUST);
  RESOLVE(s3eTimerGetUTC);
  RESOLVE(s3eTimerGetLocaltimeOffset);
  RESOLVE(s3eTimerGetInt);
  RESOLVE(s3eTimerSetTimer);
  RESOLVE(s3eTimerCancelTimer);
  RESOLVE(s3eSurfaceGetInt);
  RESOLVE(s3eSurfaceSetup);
  RESOLVE(s3eSurfaceShow);
  RESOLVE(s3eSurfacePtr);
  RESOLVE(s3eSurfaceRegister);
  RESOLVE(s3eSurfaceUnRegister);
  RESOLVE(s3eGLGetInt);
  RESOLVE(s3eGLGetNativeWindow);
  RESOLVE(s3eGLRegister);
  RESOLVE(s3eGLUnRegister);
  RESOLVE(s3eAccelerometerStart);
  RESOLVE(s3eAccelerometerStop);
  RESOLVE(s3eAccelerometerGetX);
  RESOLVE(s3eAccelerometerGetY);
  RESOLVE(s3eAccelerometerGetZ);
  RESOLVE(s3eAccelerometerGetInt);
  RESOLVE(s3eCompressionDecomp);
  RESOLVE(s3eCompressionDecompInit);
  RESOLVE(s3eCompressionDecompRead);
  RESOLVE(s3eCompressionDecompFinal);
  RESOLVE(s3eInetHtonl);
  RESOLVE(s3eInetHtons);
  RESOLVE(s3eInetNtohl);
  RESOLVE(s3eInetNtohs);
  RESOLVE(s3eInetAton);
  RESOLVE(s3eInetNtoa);
  RESOLVE(s3eInetToString);
  RESOLVE(s3eInetLookup);
  RESOLVE(s3eInetLookupCancel);
  RESOLVE(s3eSocketCreate);
  RESOLVE(s3eSocketClose);
  RESOLVE(s3eSocketBind);
  RESOLVE(s3eSocketListen);
  RESOLVE(s3eSocketAccept);
  RESOLVE(s3eSocketConnect);
  RESOLVE(s3eSocketSend);
  RESOLVE(s3eSocketRecv);
  RESOLVE(s3eSocketSendTo);
  RESOLVE(s3eSocketRecvFrom);
  RESOLVE(s3eSocketGetLocalName);
  RESOLVE(s3eSocketGetPeerName);
  RESOLVE(s3eSocketReadable);
  RESOLVE(s3eSocketWritable);
  RESOLVE(s3eSocketGetError);
  RESOLVE(s3eSocketGetInt);
  RESOLVE(s3eSocketGetString);
  RESOLVE(s3eAudioGetInt);
  RESOLVE(s3eAudioSetInt);
  RESOLVE(s3eAudioRegister);
  RESOLVE(s3eAudioPlay);
  RESOLVE(s3eAudioPlayFromBuffer);
  RESOLVE(s3eAudioStop);
  RESOLVE(s3eAudioPause);
  RESOLVE(s3eAudioResume);
  RESOLVE(s3eAudioIsPlaying);
  RESOLVE(s3eSoundGetInt);
  RESOLVE(s3eSoundSetInt);
  RESOLVE(s3eSoundGetFreeChannel);
  RESOLVE(s3eSoundChannelPlay);
  RESOLVE(s3eSoundChannelStop);
  RESOLVE(s3eSoundChannelPause);
  RESOLVE(s3eSoundChannelResume);
  RESOLVE(s3eSoundChannelGetInt);
  RESOLVE(s3eSoundChannelSetInt);
  RESOLVE(s3eSoundChannelRegister);
  RESOLVE(s3eSoundChannelUnRegister);
  RESOLVE(s3eVideoGetInt);
  RESOLVE(s3eVideoPlay);
  RESOLVE(s3eVideoStop);
  RESOLVE(s3eVideoResume);
  RESOLVE(s3eDebugGetInt);
  RESOLVE(s3eDebugIsDebuggerPresent);
  RESOLVE(s3eDebugOutputString);
  RESOLVE(s3eDebugTraceLine);
  RESOLVE(s3eDebugPrint);
  RESOLVE(s3eDebugErrorShow);
  RESOLVE(s3eDebugAssertShow);
  RESOLVE(s3eExtGetHash);
#undef RESOLVE
  return 0;
}
