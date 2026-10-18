#ifndef S3E_COMPAT_H
#define S3E_COMPAT_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int8_t int8;
typedef uint8_t uint8;
typedef int16_t int16;
typedef uint16_t uint16;
typedef int32_t int32;
typedef uint32_t uint32;
typedef int64_t int64;
typedef uint64_t uint64;
typedef uint16_t s3eWChar;
typedef int32 s3eBool;
typedef int32 s3eResult;
typedef ssize_t s3e_ssize_t;
typedef size_t s3e_size_t;
typedef int32 (*s3eCallback)(void *systemData, void *userData);

#if defined(__cplusplus)
#define S3E_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define S3E_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

typedef enum {
  S3E_CONFIG_ERR_NONE = 0,
  S3E_CONFIG_ERR_PARAM = 1,
  S3E_CONFIG_ERR_NOT_FOUND = 4,
  S3E_CONFIG_ERR_PARSE = 6,
} s3eConfigError;

#define S3E_TRUE 1
#define S3E_FALSE 0
#define S3E_RESULT_SUCCESS 0
#define S3E_RESULT_ERROR 1

typedef struct s3eFile s3eFile;
typedef struct s3eFileList s3eFileList;
typedef struct s3eSocket s3eSocket;
typedef struct s3eDecompressionHandle s3eDecompressionHandle;

typedef enum {
  S3E_FILESEEK_SET = 0,
  S3E_FILESEEK_CUR = 1,
  S3E_FILESEEK_END = 2,
} s3eFileSeekOrigin;

typedef enum {
  S3E_FILE_ISFILE = 0,
  S3E_FILE_ISDIR = 1,
  S3E_FILE_ISUSER = 2,
  S3E_FILE_ISWRITABLE = 3,
  S3E_FILE_SIZE = 4,
  S3E_FILE_MODIFIED_DATE = 5,
  S3E_FILE_DRIVE_BYTES_FREE = 6,
  S3E_FILE_DRIVE = 7,
  S3E_FILE_DRIVE_BYTES_TOTAL = 8,
  S3E_FILE_REAL_PATH = 9,
} s3eFileStats;

typedef enum {
  S3E_FILE_ERR_NONE = 0,
  S3E_FILE_ERR_PARAM = 1,
  S3E_FILE_ERR_TOO_MANY = 2,
  S3E_FILE_ERR_ALREADY_REG = 3,
  S3E_FILE_ERR_NOT_FOUND = 4,
  S3E_FILE_ERR_UNAVAIL = 5,
  S3E_FILE_ERR_DEVICE = 6,
  S3E_FILE_ERR_UNSUPPORTED = 7,
  S3E_FILE_ERR_MEM = 8,
  S3E_FILE_ERR_GENERIC = 9,
  S3E_FILE_ERR_INVALID_DRIVE = 10,
  S3E_FILE_ERR_INVALID_PATH = 11,
  S3E_FILE_ERR_DATA = 12,
  S3E_FILE_ERR_INVALID_MODE = 1000,
  S3E_FILE_ERR_EXISTS = 1001,
  S3E_FILE_ERR_NOT_EMPTY = 1002,
  S3E_FILE_ERR_ACCESS = 1003,
  S3E_FILE_ERR_NO_MORE = 1004,
  S3E_FILE_ERR_EOF = 1005,
} s3eFileError;

#define S3E_FILE_EOF (-1)

s3eFile *s3eFileOpen(const char *filename, const char *mode);
s3eResult s3eFileClose(s3eFile *file);
size_t s3eFileRead(void *buffer, size_t elemSize, size_t noElems, s3eFile *file);
int32 s3eFileGetSize(s3eFile *file);

typedef void s3eUsrFile;
typedef void s3eUsrFileList;
typedef s3eUsrFile *(*s3eUserOpenFn)(const char *filename, const char *mode);
typedef size_t (*s3eUserReadFn)(void *buffer, size_t elemLen, size_t noElems, s3eUsrFile *file);
typedef size_t (*s3eUserWriteFn)(const void *buffer, size_t elemLen, size_t noElems, s3eUsrFile *file);
typedef s3eBool (*s3eUserEOFFn)(s3eUsrFile *file);
typedef s3eResult (*s3eUserSeekFn)(s3eUsrFile *file, long int offset, s3eFileSeekOrigin origin);
typedef long int (*s3eUserTellFn)(s3eUsrFile *file);
typedef s3eResult (*s3eUserCloseFn)(s3eUsrFile *file);
typedef s3eUsrFileList *(*s3eUserListDirFn)(const char *path);
typedef s3eResult (*s3eUserListNextFn)(s3eUsrFileList *handle, char *filename, int filenameLen);
typedef s3eResult (*s3eUserListCloseFn)(s3eUsrFileList *handle);
typedef s3eResult (*s3eUserDeleteFn)(const char *filename);

typedef struct {
  s3eUserOpenFn m_Open;
  s3eUserReadFn m_Read;
  s3eUserEOFFn m_EOF;
  s3eUserSeekFn m_Seek;
  s3eUserTellFn m_Tell;
  s3eUserCloseFn m_Close;
  s3eUserListDirFn m_ListDir;
  s3eUserListNextFn m_ListNext;
  s3eUserListCloseFn m_ListClose;
  s3eUserWriteFn m_Write;
  s3eUserDeleteFn m_Delete;
  void *m_Reserved[5];
} s3eFileUserCallbacks;

typedef enum {
  S3E_MEMORY_HEAP = 0,
  S3E_MEMORY_SIZE = 1,
  S3E_MEMORY_FREE = 2,
  S3E_MEMORY_USED = 3,
  S3E_MEMORY_LFB = 4,
  S3E_MEMORY_FLAGS = 5,
  S3E_MEMORY_PAGE_SIZE = 6,
} s3eMemoryProperty;

typedef enum {
  S3E_MEMORY_ERR_NONE = 0,
  S3E_MEMORY_ERR_PARAM = 1,
  S3E_MEMORY_ERR_UNAVAIL = 5,
  S3E_MEMORY_ERR_INVALID_PTR = 1000,
  S3E_MEMORY_ERR_NO_MEM = 1001,
  S3E_MEMORY_ERR_INVALID_STATE = 1002,
} s3eMemoryError;

#define S3E_MEMORY_MAX_HEAPS 8
#define S3E_MEMORY_NO_MSG_ON_FAIL (1 << 0)
#define S3E_MEMORY_USE_STACK_ALLOCATOR (1 << 1)
#define S3E_MEMORY_INACTIVE (1 << 2)

typedef void *(*s3eMallocFn)(size_t size);
typedef void *(*s3eReallocFn)(void *item, size_t newSize);
typedef void (*s3eFreeFn)(void *item);
typedef struct {
  s3eMallocFn m_Malloc;
  s3eReallocFn m_Realloc;
  s3eFreeFn m_Free;
} s3eMemoryUsrMgr;

typedef enum {
  S3E_TIMER_RESOLUTION = 0,
} s3eTimerProperty;

typedef enum {
  S3E_DEVICE_OS = 0,
  S3E_DEVICE_CLASS = 1,
  S3E_DEVICE_ID = 2,
  S3E_DEVICE_PHONE_NUMBER = 3,
  S3E_DEVICE_LANGUAGE = 4,
  S3E_DEVICE_STATE = 5,
  S3E_DEVICE_FREE_RAM = 6,
  S3E_DEVICE_TOTAL_RAM = 7,
  S3E_DEVICE_ARCHITECTURE = 8,
  S3E_DEVICE_S3E_VERSION = 9,
  S3E_DEVICE_BATTERY_LEVEL = 10,
  S3E_DEVICE_OS_VERSION = 13,
  S3E_DEVICE_EXIT_CODE = 15,
  S3E_DEVICE_FPU = 16,
  S3E_DEVICE_SDK_VERSION = 19,
  S3E_DEVICE_LOCALE = 20,
  S3E_DEVICE_NAME = 21,
  S3E_DEVICE_UNIQUE_ID = 25,
  S3E_DEVICE_MEM_TOTAL = 29,
  S3E_DEVICE_MEM_FREE = 30,
  S3E_DEVICE_TIMEZONE = 31,
  S3E_DEVICE_TIMEZONE_STD = 36,
  S3E_DEVICE_TIMEZONE_DST = 37,
  S3E_DEVICE_NUM_CPU_CORES = 28,
  S3E_DEVICE_RUNTIME = 38,
  S3E_DEVICE_PPI = 39,
  S3E_DEVICE_PPI_LOGICAL = 40,
  S3E_DEVICE_APP_HANDLES_BACK_KEY = 41,
  S3E_DEVICE_APP_EXIT_SUPPORT = 42,
} s3eDeviceProperty;

typedef enum {
  S3E_DEVICE_PAUSE = 0,
  S3E_DEVICE_UNPAUSE = 1,
  S3E_DEVICE_EXIT = 2,
  S3E_DEVICE_VOL_UP = 17,
  S3E_DEVICE_VOL_DOWN = 18,
  S3E_DEVICE_MAINS_POWER_CHANGED = 20,
  S3E_DEVICE_BACKGROUND = 22,
  S3E_DEVICE_FOREGROUND = 23,
  S3E_DEVICE_NETWORK_ONLINE = 24,
  S3E_DEVICE_NETWORK_OFFLINE = 25,
  S3E_DEVICE_CALLBACK_MAX = 34,
} s3eDeviceCallback;

#define S3E_DEVICE_CLASS_ANDROID_GENERIC 16000
#define S3E_OS_ID_ANDROID 18
#define S3E_DEVICE_ARCHITECTURE_ARM7A 12
#define S3E_DEVICE_FPU_NEON 3
#define S3E_DEVICE_LANGUAGE_ENGLISH 1
#define S3E_DEVICE_LANGUAGE_FRENCH 2
#define S3E_DEVICE_LANGUAGE_GERMAN 3
#define S3E_DEVICE_LANGUAGE_SPANISH 4
#define S3E_DEVICE_LANGUAGE_ITALIAN 5
#define S3E_DEVICE_RUNTIME_DALVIK 1
#define S3E_DEVICE_STATE_PAUSED 3
#define S3E_DEVICE_STATE_EXITING 4
#define S3E_DEVICE_STATE_RUNNING 5
#define S3E_DEVICE_YIELD_FOREVER INT32_MAX
#define S3E_DEVICE_YIELD_NO_CALLBACKS INT32_MIN

typedef enum {
  S3E_KEYBOARD_HAS_NUMPAD = 0,
  S3E_KEYBOARD_HAS_ALPHA = 1,
  S3E_KEYBOARD_HAS_DIRECTION = 2,
  S3E_KEYBOARD_NUMPAD_ORIENTATION = 3,
  S3E_KEYBOARD_GET_CHAR = 4,
  S3E_KEYBOARD_INPUT_TYPE = 5,
  S3E_KEYBOARD_ENABLE_APP_EXIT = 6,
} s3eKeyboardProperty;

typedef enum {
  S3E_KEYBOARD_KEY_EVENT = 0,
  S3E_KEYBOARD_CHAR_EVENT = 1,
  S3E_KEYBOARD_CALLBACK_MAX = 2,
} s3eKeyboardCallback;

typedef enum {
  s3eKeyFirst = 0,
  s3eKeyEsc = 1,
  s3eKeyTab = 2,
  s3eKeyBackspace = 3,
  s3eKeyEnter = 4,
  s3eKeyLeftShift = 5,
  s3eKeyLeftControl = 6,
  s3eKeySpace = 8,
  s3eKeyLeft = 9,
  s3eKeyUp = 10,
  s3eKeyRight = 11,
  s3eKeyDown = 12,
  s3eKey0 = 13,
  s3eKey1 = 14,
  s3eKey2 = 15,
  s3eKey3 = 16,
  s3eKey4 = 17,
  s3eKey5 = 18,
  s3eKey6 = 19,
  s3eKey7 = 20,
  s3eKey8 = 21,
  s3eKey9 = 22,
  s3eKeyA = 23,
  s3eKeyB = 24,
  s3eKeyC = 25,
  s3eKeyD = 26,
  s3eKeyE = 27,
  s3eKeyF = 28,
  s3eKeyG = 29,
  s3eKeyH = 30,
  s3eKeyI = 31,
  s3eKeyJ = 32,
  s3eKeyK = 33,
  s3eKeyL = 34,
  s3eKeyM = 35,
  s3eKeyN = 36,
  s3eKeyO = 37,
  s3eKeyP = 38,
  s3eKeyQ = 39,
  s3eKeyR = 40,
  s3eKeyS = 41,
  s3eKeyT = 42,
  s3eKeyU = 43,
  s3eKeyV = 44,
  s3eKeyW = 45,
  s3eKeyX = 46,
  s3eKeyY = 47,
  s3eKeyZ = 48,
  s3eKeyRSK = 72,
  s3eKeyLSK = 73,
  s3eKeyLS = 74,
  s3eKeyRS = 75,
  s3eKeyOk = 78,
  s3eKeyButton1 = 89,
  s3eKeyButton2 = 90,
  s3eKeyButton3 = 91,
  s3eKeyButton4 = 92,
  s3eKeyBack = 126,
  s3eKeyMenu = 127,
  s3eKeyAbsGameA = 200,
  s3eKeyAbsGameB = 201,
  s3eKeyAbsGameC = 202,
  s3eKeyAbsGameD = 203,
  s3eKeyAbsUp = 204,
  s3eKeyAbsDown = 205,
  s3eKeyAbsLeft = 206,
  s3eKeyAbsRight = 207,
  s3eKeyAbsOk = 208,
  s3eKeyAbsASK = 209,
  s3eKeyAbsBSK = 210,
  s3eKeyLast = 218,
} s3eKey;

#define S3E_KEY_STATE_DOWN (1 << 0)
#define S3E_KEY_STATE_PRESSED (1 << 1)
#define S3E_KEY_STATE_RELEASED (1 << 2)
#define S3E_KEYBOARD_DISP_LENGTH 16

typedef struct {
  uint32 m_Key;
  uint32 m_Pressed;
} s3eKeyboardEvent;

S3E_STATIC_ASSERT(sizeof(s3eKeyboardEvent) == 8, "s3eKeyboardEvent ABI size");
S3E_STATIC_ASSERT(offsetof(s3eKeyboardEvent, m_Pressed) == 4, "s3eKeyboardEvent ABI m_Pressed offset");

typedef enum {
  S3E_POINTER_AVAILABLE = 0,
  S3E_POINTER_HIDE_CURSOR = 1,
  S3E_POINTER_TYPE = 2,
  S3E_POINTER_STYLUS_TYPE = 3,
  S3E_POINTER_MULTI_TOUCH_AVAILABLE = 4,
  S3E_POINTER_VIRTUAL_TRANSFORM = 5,
  S3E_POINTER_VIRTUAL_ROTATION = 6,
  S3E_POINTER_VIRTUAL_LEFT = 7,
  S3E_POINTER_VIRTUAL_TOP = 8,
  S3E_POINTER_VIRTUAL_WIDTH = 9,
  S3E_POINTER_VIRTUAL_HEIGHT = 10,
  S3E_POINTER_VIRTUAL_SCALE_X = 11,
  S3E_POINTER_VIRTUAL_SCALE_Y = 12,
  S3E_POINTER_PRESSURE_AVAILABLE = 13,
  S3E_POINTER_PRESSURE_SENSITIVITY = 14,
  S3E_POINTER_PRESSURE_NORMAL = 15,
  S3E_POINTER_PRESSURE_MAXIMUM = 16,
} s3ePointerProperty;

typedef enum {
  S3E_POINTER_BUTTON_EVENT = 0,
  S3E_POINTER_MOTION_EVENT = 1,
  S3E_POINTER_TOUCH_EVENT = 2,
  S3E_POINTER_TOUCH_MOTION_EVENT = 3,
  S3E_POINTER_WHEEL_CHANGED_EVENT = 4,
  S3E_POINTER_CALLBACK_MAX = 5,
} s3ePointerCallback;

typedef enum {
  S3E_POINTER_ERR_NONE = 0,
  S3E_POINTER_ERR_PARAM = 1,
  S3E_POINTER_ERR_TOO_MANY = 2,
  S3E_POINTER_ERR_ALREADY_REG = 3,
  S3E_POINTER_ERR_NOT_FOUND = 4,
  S3E_POINTER_ERR_UNAVAIL = 5,
} s3ePointerError;

typedef enum {
  S3E_POINTER_STATE_UP = 0,
  S3E_POINTER_STATE_DOWN = 1,
  S3E_POINTER_STATE_PRESSED = 2,
  S3E_POINTER_STATE_RELEASED = 4,
  S3E_POINTER_STATE_UNKNOWN = 5,
} s3ePointerState;

typedef enum {
  S3E_POINTER_BUTTON_SELECT = 0,
  S3E_POINTER_BUTTON_LEFTMOUSE = 0,
  S3E_POINTER_BUTTON_RIGHTMOUSE = 1,
  S3E_POINTER_BUTTON_MIDDLEMOUSE = 2,
  S3E_POINTER_BUTTON_MOUSEWHEELUP = 3,
  S3E_POINTER_BUTTON_MOUSEWHEELDOWN = 4,
  S3E_POINTER_BUTTON_TOUCHPAD = 5,
  S3E_POINTER_BUTTON_MAX = 6,
} s3ePointerButton;

typedef struct {
  uint32 m_Button;
  uint32 m_Pressed;
  int32 m_x;
  int32 m_y;
  int32 m_Pressure;
} s3ePointerEvent;

S3E_STATIC_ASSERT(sizeof(s3ePointerEvent) == 20, "s3ePointerEvent ABI size");
S3E_STATIC_ASSERT(offsetof(s3ePointerEvent, m_Pressed) == 4, "s3ePointerEvent ABI m_Pressed offset");
S3E_STATIC_ASSERT(offsetof(s3ePointerEvent, m_x) == 8, "s3ePointerEvent ABI m_x offset");

typedef struct {
  int32 m_x;
  int32 m_y;
  int32 m_Pressure;
} s3ePointerMotionEvent;

typedef struct {
  uint32 m_TouchID;
  uint32 m_Pressed;
  int32 m_x;
  int32 m_y;
  int32 m_Pressure;
} s3ePointerTouchEvent;

typedef struct {
  uint32 m_TouchID;
  int32 m_x;
  int32 m_y;
  int32 m_Pressure;
} s3ePointerTouchMotionEvent;

typedef enum {
  S3E_ACCELEROMETER_AVAILABLE = 0,
  S3E_ACCELEROMETER_ACCURACY = 1,
  S3E_ACCELEROMETER_ACTIVE = 2,
  S3E_ACCELEROMETER_SAMPLERATE = 3,
} s3eAccelerometerProperty;

typedef enum {
  S3E_SURFACE_WIDTH = 0,
  S3E_SURFACE_HEIGHT = 1,
  S3E_SURFACE_PITCH = 2,
  S3E_SURFACE_PIXEL_TYPE = 3,
  S3E_SURFACE_DEVICE_WIDTH = 4,
  S3E_SURFACE_DEVICE_HEIGHT = 5,
  S3E_SURFACE_DEVICE_PIXEL_TYPE = 6,
  S3E_SURFACE_DEVICE_PITCH = 7,
  S3E_SURFACE_BLIT_DIRECTION = 8,
  S3E_SURFACE_DISPLAY = 9,
  S3E_SURFACE_NUM_DISPLAYS = 10,
  S3E_SURFACE_DEVICE_BLIT_DIRECTION = 11,
  S3E_SURFACE_DEVICE_WIDTH_QUANTISED = 12,
  S3E_SURFACE_DEVICE_HEIGHT_QUANTISED = 13,
  S3E_SURFACE_DEVICE_ORIENTATION_LOCK = 14,
  S3E_SURFACE_GL_MODE = 15,
  S3E_SURFACE_WIDTH_UNSCALED = 16,
  S3E_SURFACE_HEIGHT_UNSCALED = 17,
  S3E_SURFACE_UI_SCALE = 18,
  S3E_SURFACE_SCREEN_WIDTH = S3E_SURFACE_DEVICE_WIDTH,
  S3E_SURFACE_SCREEN_HEIGHT = S3E_SURFACE_DEVICE_HEIGHT,
} s3eSurfaceProperty;

typedef enum {
  S3E_SURFACE_PIXEL_TYPE_RGB565 = 0x422,
  S3E_SURFACE_PIXEL_TYPE_RGB888 = 0x445,
  S3E_SURFACE_PIXEL_TYPE_RGB888_3B = 0x435,
  S3E_SURFACE_PIXEL_TYPE_XRGB888 = 0x447,
  S3E_SURFACE_PIXEL_TYPE_XBGR888 = 0x847,
  S3E_SURFACE_PIXEL_TYPE_ARGB8888 = S3E_SURFACE_PIXEL_TYPE_XRGB888,
} s3eSurfacePixelType;

typedef enum {
  S3E_SURFACE_BLIT_DIR_NORMAL = 0,
  S3E_SURFACE_BLIT_DIR_ROT90 = 1,
  S3E_SURFACE_BLIT_DIR_ROT180 = 2,
  S3E_SURFACE_BLIT_DIR_ROT270 = 3,
  S3E_SURFACE_BLIT_DIR_NATIVE = 4,
} s3eSurfaceBlitDirection;

typedef struct {
  uint32 m_Width;
  uint32 m_Height;
  uint32 m_Pitch;
  uint32 m_PixelType;
  void *m_Data;
} s3eSurfaceInfo;

S3E_STATIC_ASSERT(sizeof(s3eSurfaceInfo) == 20, "s3eSurfaceInfo ABI size");
S3E_STATIC_ASSERT(offsetof(s3eSurfaceInfo, m_Data) == 16, "s3eSurfaceInfo ABI m_Data offset");

typedef struct {
  s3eSurfaceInfo m_SrcSurface;
  s3eSurfaceInfo m_DestSurface;
  uint32 m_X;
  uint32 m_Y;
  uint32 m_Width;
  uint32 m_Height;
  uint32 m_BlitDirection;
} s3eSurfaceCopyupInfo;

S3E_STATIC_ASSERT(sizeof(s3eSurfaceCopyupInfo) == 60, "s3eSurfaceCopyupInfo ABI size");
S3E_STATIC_ASSERT(offsetof(s3eSurfaceCopyupInfo, m_BlitDirection) == 56, "s3eSurfaceCopyupInfo ABI m_BlitDirection offset");

typedef enum {
  S3E_SURFACE_COPYUP = 0,
  S3E_SURFACE_SCREENSIZE = 1,
  S3E_SURFACE_SCREEN_ROTATE = 2,
  S3E_SURFACE_CALLBACK_MAX = 3,
} s3eSurfaceCallback;

typedef enum {
  S3E_GL_VERSION = 0,
  S3E_EGL_VERSION = 1,
  S3E_GL_MUST_SUSPEND = 2,
} s3eGLProperty;

typedef enum {
  S3E_GL_SUSPEND = 0,
  S3E_GL_RESUME = 1,
  S3E_GL_CALLBACK_MAX = 2,
} s3eGLCallback;

typedef enum {
  S3E_AUDIO_VOLUME = 0,
  S3E_AUDIO_STATUS = 1,
  S3E_AUDIO_POSITION = 2,
  S3E_AUDIO_VOLUME_DEFAULT = 3,
  S3E_AUDIO_CHANNEL = 4,
  S3E_AUDIO_NUM_CHANNELS = 5,
  S3E_AUDIO_AVAILABLE = 6,
  S3E_AUDIO_MUTES_S3ESOUND = 7,
  S3E_AUDIO_DURATION = 8,
  S3E_AUDIO_PLAYBACK_FROM_HTTP_AVAILABLE = 9,
} s3eAudioProperty;

typedef enum {
  S3E_AUDIO_STOPPED = 0,
  S3E_AUDIO_PLAYING = 1,
  S3E_AUDIO_PAUSED = 2,
  S3E_AUDIO_FAILED = 3,
} s3eAudioStatus;

typedef enum {
  S3E_AUDIO_STOP = 2,
  S3E_AUDIO_CALLBACK_MAX = 3,
} s3eAudioCallback;

typedef struct {
  uint32 m_ChannelID;
} s3eAudioCallbackData;

typedef enum {
  S3E_SOUND_VOLUME = 0,
  S3E_SOUND_OUTPUT_FREQ = 1,
  S3E_SOUND_DEFAULT_FREQ = 2,
  S3E_SOUND_NUM_CHANNELS = 3,
  S3E_SOUND_USED_CHANNELS = 4,
  S3E_SOUND_AVAILABLE = 5,
  S3E_SOUND_VOLUME_DEFAULT = 6,
  S3E_SOUND_STEREO_ENABLED = 7,
} s3eSoundProperty;

typedef enum {
  S3E_CHANNEL_PITCH = 0,
  S3E_CHANNEL_RATE = 1,
  S3E_CHANNEL_USERVAR = 2,
  S3E_CHANNEL_VOLUME = 3,
  S3E_CHANNEL_STATUS = 4,
  S3E_CHANNEL_PAUSED = 5,
} s3eSoundChannelProperty;

typedef enum {
  S3E_CHANNEL_END_SAMPLE = 0,
  S3E_CHANNEL_GEN_AUDIO = 1,
  S3E_CHANNEL_STOP_AUDIO = 2,
  S3E_CHANNEL_GEN_AUDIO_STEREO = 3,
  S3E_CHANNEL_CALLBACK_MAX = 4,
} s3eSoundChannelCallback;

typedef struct {
  int32 m_Channel;
  int32 m_RepsRemaining;
  int16 *m_NewData;
  uint32 m_NumSamples;
} s3eSoundEndSampleInfo;

typedef struct {
  int32 m_Channel;
  int16 *m_Target;
  uint32 m_NumSamples;
  int32 m_Mix;
  int16 *m_OrigStart;
  uintptr_t m_OrigNumSamples;
  uint32 m_OrigRepeat;
  s3eBool m_EndSample;
  s3eBool m_Stereo;
} s3eSoundGenAudioInfo;

typedef enum {
  S3E_COMPRESSION_ALG_AUTO = 0,
  S3E_COMPRESSION_ALG_NONE = 1,
  S3E_COMPRESSION_ALG_ZLIB = 2,
  S3E_COMPRESSION_ALG_GZIP = 3,
  S3E_COMPRESSION_ALG_LZMA = 4,
  S3E_COMPRESSION_ALG_MAX = 5,
} s3eCompressionAlgorithms;

typedef struct {
  void *m_Data;
  int m_Size;
} s3eDecompressionInput;

typedef enum {
  S3E_SOCKET_TCP = 0,
  S3E_SOCKET_UDP = 1,
  S3E_SOCKET_RAW = 2,
} s3eSocketType;

typedef enum {
  S3E_SOCKET_UNSPEC = 0,
  S3E_SOCKET_LOCAL = 1,
  S3E_SOCKET_INET = 2,
  S3E_SOCKET_INET6 = 30,
} s3eSocketDomain;

typedef enum {
  S3E_SOCKET_ADDR_UNRESOLVED = 0,
  S3E_SOCKET_ADDR_IPV4 = (1 << 0),
  S3E_SOCKET_ADDR_IPV6 = (1 << 1),
  S3E_SOCKET_ADDR_LOCAL = (1 << 2),
  S3E_SOCKET_ADDR_ANYIP = (S3E_SOCKET_ADDR_IPV4 | S3E_SOCKET_ADDR_IPV6),
} s3eSocketAddrType;

typedef uint32 s3eInetIPAddress;
typedef uint8 s3eInetIPv6Address[16];

typedef struct s3eInetAddress {
  uint32 m_Type;
  char m_Local;
  char m_LocalAddress[128];
  char m_Abstract;
  s3eInetIPAddress m_IPAddress;
  s3eInetIPv6Address m_IPv6Address;
  uint16 m_Port;
  char m_String[128];
  struct s3eInetAddress *m_Next;
} s3eInetAddress;

S3E_STATIC_ASSERT(offsetof(s3eInetAddress, m_Local) == 4, "s3eInetAddress ABI m_Local offset");
S3E_STATIC_ASSERT(offsetof(s3eInetAddress, m_IPAddress) == 136, "s3eInetAddress ABI m_IPAddress offset");
S3E_STATIC_ASSERT(offsetof(s3eInetAddress, m_String) == 158, "s3eInetAddress ABI m_String offset");
S3E_STATIC_ASSERT(offsetof(s3eInetAddress, m_Next) == 288, "s3eInetAddress ABI m_Next offset");

typedef enum {
  S3E_SOCKET_MAX_SOCKETS = 0,
  S3E_SOCKET_NETWORK_AVAILABLE = 1,
  S3E_SOCKET_NETWORK_TYPE = 2,
  S3E_SOCKET_DOMAINNAME = 3,
  S3E_SOCKET_HOSTNAME = 4,
  S3E_SOCKET_HTTP_PROXY = 5,
  S3E_SOCKET_UDP_AVAILABLE = 6,
} s3eSocketProperty;

typedef int32 (*s3eSocketCallbackFn)(s3eSocket *s, void *systemData, void *userData);

typedef enum {
  S3E_SOCKET_ERR_NONE = 0,
  S3E_SOCKET_ERR_PARAM = 1,
  S3E_SOCKET_ERR_TOO_MANY = 2,
  S3E_SOCKET_ERR_ALREADY_REG = 3,
  S3E_SOCKET_ERR_NOT_FOUND = 4,
  S3E_SOCKET_ERR_UNAVAIL = 5,
  S3E_SOCKET_ERR_UNSUPPORTED = 7,
  S3E_SOCKET_ERR_WOULDBLOCK = 1000,
  S3E_SOCKET_ERR_INPROGRESS = 1001,
  S3E_SOCKET_ERR_ALREADY = 1002,
  S3E_SOCKET_ERR_NOTSOCK = 1003,
  S3E_SOCKET_ERR_MSGSIZE = 1004,
  S3E_SOCKET_ERR_ADDRINUSE = 1005,
  S3E_SOCKET_ERR_NETDOWN = 1006,
  S3E_SOCKET_ERR_CONNRESET = 1007,
  S3E_SOCKET_ERR_ISCONN = 1008,
  S3E_SOCKET_ERR_NOTCONN = 1009,
  S3E_SOCKET_ERR_SHUTDOWN = 1010,
  S3E_SOCKET_ERR_TIMEDOUT = 1011,
  S3E_SOCKET_ERR_CONNREFUSED = 1012,
  S3E_SOCKET_ERR_UNKNOWN_HOST = 1013,
  S3E_SOCKET_ERR_NOTPERM = 1014,
} s3eSocketErrors;

typedef enum {
  S3E_VIDEO_AVAILABLE = 0,
  S3E_VIDEO_VOLUME = 1,
  S3E_VIDEO_STATUS = 2,
  S3E_VIDEO_POSITION = 3,
} s3eVideoProperty;

typedef enum {
  S3E_DEBUG_TRACE_ENABLED = 0,
  S3E_DEBUG_TRACE_TO_FILE = 1,
  S3E_DEBUG_ASSERT_ENABLED = 2,
  S3E_DEBUG_AVAILABLE = 3,
  S3E_DEBUG_FONT_SCALE = 4,
  S3E_DEBUG_FONT_WIDTH = 5,
  S3E_DEBUG_FONT_HEIGHT = 6,
} s3eDebugProperty;

typedef enum {
  S3E_MESSAGE_CONTINUE = 0,
  S3E_MESSAGE_CONTINUE_STOP = 1,
  S3E_MESSAGE_CONTINUE_STOP_IGNORE = 2,
} s3eMessageType;

typedef enum {
  S3E_ERROR_SHOW_CONTINUE = 0,
  S3E_ERROR_SHOW_STOP = 1,
  S3E_ERROR_SHOW_IGNORE = 2,
  S3E_ERROR_SHOW_AGAIN = 3,
} s3eErrorShowResult;

#ifdef __cplusplus
}
#endif

#endif
