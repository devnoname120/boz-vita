#ifndef BOZ_SOUND_RECORD_COMPAT_H
#define BOZ_SOUND_RECORD_COMPAT_H

#include <stddef.h>
#include <stdint.h>

#define BOZ_SOUND_RECORD_VOLUME_MAX 0x100
#define BOZ_SOUND_RECORD_MAX_SAMPLES 16384
#define BOZ_SOUND_RECORD_DEFAULT_HINT_MS 64
#define BOZ_SOUND_RECORD_MIN_HINT_MS 50
#define BOZ_SOUND_RECORD_MAX_HINT_MS 200
#define BOZ_SOUND_RECORD_MIN_FREQUENCY 8000
#define BOZ_SOUND_RECORD_MAX_FREQUENCY 48000

typedef enum {
  BOZ_SOUND_RECORD_STOPPED = 0,
  BOZ_SOUND_RECORD_RECORDING = 1,
  BOZ_SOUND_RECORD_FAILED = 2,
} BozSoundRecordStatus;

typedef enum {
  BOZ_SOUND_RECORD_ERR_NONE = 0,
  BOZ_SOUND_RECORD_ERR_PARAM = 1,
  BOZ_SOUND_RECORD_ERR_ALREADY_REG = 3,
  BOZ_SOUND_RECORD_ERR_UNAVAIL = 5,
  BOZ_SOUND_RECORD_ERR_DEVICE = 6,
  BOZ_SOUND_RECORD_ERR_ACCESS = 7,
  BOZ_SOUND_RECORD_ERR_STATE = 14,
} BozSoundRecordError;

typedef enum {
  BOZ_SOUND_RECORD_STATUS = 0,
  BOZ_SOUND_RECORD_VOLUME = 1,
  BOZ_SOUND_RECORD_STEREO = 2,
  BOZ_SOUND_RECORD_FREQUENCY = 3,
  BOZ_SOUND_RECORD_INPUT_AVAILABLE = 4,
  BOZ_SOUND_RECORD_HINT_MILLISECONDS = 5,
} BozSoundRecordProperty;

typedef struct {
  int16_t *m_Data;
  int32_t m_NumSamples;
  BozSoundRecordError m_Error;
} BozSoundRecordData;

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(sizeof(BozSoundRecordData) == 12, "s3eSoundRecordData must use the 12-byte ARM ABI");
_Static_assert(offsetof(BozSoundRecordData, m_Data) == 0, "s3eSoundRecordData::m_Data ABI changed");
_Static_assert(offsetof(BozSoundRecordData, m_NumSamples) == 4, "s3eSoundRecordData::m_NumSamples ABI changed");
_Static_assert(offsetof(BozSoundRecordData, m_Error) == 8, "s3eSoundRecordData::m_Error ABI changed");
#endif

typedef struct {
  int32_t volume;
  int32_t stereo;
  int32_t frequency;
  int32_t hint_milliseconds;
} BozSoundRecordSettings;

static inline void boz_sound_record_settings_init(BozSoundRecordSettings *settings) {
  settings->volume = BOZ_SOUND_RECORD_VOLUME_MAX;
  settings->stereo = 0;
  settings->frequency = 44100;
  settings->hint_milliseconds = BOZ_SOUND_RECORD_DEFAULT_HINT_MS;
}

static inline int32_t boz_sound_record_clip_volume(int32_t volume) {
  if (volume < 0) {
    return 0;
  }
  if (volume > BOZ_SOUND_RECORD_VOLUME_MAX) {
    return BOZ_SOUND_RECORD_VOLUME_MAX;
  }
  return volume;
}

static inline int32_t boz_sound_record_clip_hint_milliseconds(int32_t milliseconds) {
  if (milliseconds < BOZ_SOUND_RECORD_MIN_HINT_MS) {
    return BOZ_SOUND_RECORD_MIN_HINT_MS;
  }
  if (milliseconds > BOZ_SOUND_RECORD_MAX_HINT_MS) {
    return BOZ_SOUND_RECORD_MAX_HINT_MS;
  }
  return milliseconds;
}

static inline int32_t boz_sound_record_callback_samples(const BozSoundRecordSettings *settings) {
  int64_t samples = ((int64_t)settings->frequency * settings->hint_milliseconds + 999) / 1000;
  if (samples < 1) {
    return 1;
  }
  if (samples > BOZ_SOUND_RECORD_MAX_SAMPLES) {
    return BOZ_SOUND_RECORD_MAX_SAMPLES;
  }
  return (int32_t)samples;
}

static inline BozSoundRecordError boz_sound_record_settings_set(BozSoundRecordSettings *settings,
                                                                BozSoundRecordProperty property, int32_t value,
                                                                int format_locked) {
  switch (property) {
  case BOZ_SOUND_RECORD_VOLUME:
    settings->volume = boz_sound_record_clip_volume(value);
    return BOZ_SOUND_RECORD_ERR_NONE;

  case BOZ_SOUND_RECORD_STEREO:
    if (format_locked) {
      return BOZ_SOUND_RECORD_ERR_STATE;
    }
    if (value != 0 && value != 1) {
      return BOZ_SOUND_RECORD_ERR_PARAM;
    }
    settings->stereo = value;
    return BOZ_SOUND_RECORD_ERR_NONE;

  case BOZ_SOUND_RECORD_FREQUENCY:
    if (format_locked) {
      return BOZ_SOUND_RECORD_ERR_STATE;
    }
    if (value < BOZ_SOUND_RECORD_MIN_FREQUENCY || value > BOZ_SOUND_RECORD_MAX_FREQUENCY) {
      return BOZ_SOUND_RECORD_ERR_PARAM;
    }
    settings->frequency = value;
    return BOZ_SOUND_RECORD_ERR_NONE;

  case BOZ_SOUND_RECORD_HINT_MILLISECONDS:
    if (value <= 0) {
      return BOZ_SOUND_RECORD_ERR_PARAM;
    }
    settings->hint_milliseconds = boz_sound_record_clip_hint_milliseconds(value);
    return BOZ_SOUND_RECORD_ERR_NONE;

  default:
    return BOZ_SOUND_RECORD_ERR_PARAM;
  }
}

#endif
