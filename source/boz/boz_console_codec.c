#include "boz/boz_console_codec.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
  BOZ_CVAR_I32,
  BOZ_CVAR_FIXED,
  BOZ_CVAR_F32,
  BOZ_CVAR_BOOL,
  BOZ_CVAR_STRING,
  BOZ_CVAR_I32_ARRAY,
  BOZ_CVAR_F32_ARRAY,
  BOZ_CVAR_FIXED_GRAPH,
  BOZ_CVAR_F32_GRAPH,
  BOZ_CVAR_VEC3,
} BozCvarEncoding;

typedef struct {
  const char *name;
  uint32_t hash;
  BozCvarEncoding encoding;
} BozCvarType;

typedef struct {
  const BozCvarType *type;
  size_t record_offset;
  size_t name_offset;
  size_t name_size;
  size_t value_offset;
  size_t value_size;
} BozCvarRecord;

typedef struct {
  BozCvarRecord *records;
  uint32_t count;
  size_t suffix_offset;
} BozConsoleLayout;

typedef struct {
  uint8_t *data;
  size_t size;
  size_t capacity;
} BozBuffer;

typedef struct {
  const char *cursor;
  const char *end;
} BozTextCursor;

static const BozCvarType boz_cvar_types[] = {
    {"cvarangle", 0x206ad998u, BOZ_CVAR_FIXED},
    {"cvarbool", 0x3f0b907du, BOZ_CVAR_BOOL},
    {"cvarfixed", 0x20c2dda1u, BOZ_CVAR_FIXED},
    {"cvarfloat", 0x20c45c07u, BOZ_CVAR_F32},
    {"cvarfloatangle", 0xed4b576eu, BOZ_CVAR_F32},
    {"cvarfloatarray", 0xed4db666u, BOZ_CVAR_F32_ARRAY},
    {"cvarfloatgraph", 0xedba02f9u, BOZ_CVAR_F32_GRAPH},
    {"cvargraph", 0x20d98523u, BOZ_CVAR_FIXED_GRAPH},
    {"cvarint", 0xe2e16f9cu, BOZ_CVAR_I32},
    {"cvarintarray", 0x371f4f1bu, BOZ_CVAR_I32_ARRAY},
    {"cvarstring", 0x583577e8u, BOZ_CVAR_STRING},
    {"cvarvec3", 0x3f165bc2u, BOZ_CVAR_VEC3},
};

static uint32_t boz_read_u32(const uint8_t *data) {
  return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static int32_t boz_read_i32(const uint8_t *data) { return (int32_t)boz_read_u32(data); }

static float boz_read_f32(const uint8_t *data) {
  uint32_t bits = boz_read_u32(data);
  float value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

static int boz_buffer_reserve(BozBuffer *buffer, size_t extra) {
  if (extra > SIZE_MAX - buffer->size) {
    return 0;
  }
  size_t required = buffer->size + extra;
  if (required <= buffer->capacity) {
    return 1;
  }

  size_t capacity = buffer->capacity ? buffer->capacity : 256;
  while (capacity < required) {
    if (capacity > SIZE_MAX / 2) {
      capacity = required;
      break;
    }
    capacity *= 2;
  }

  uint8_t *data = realloc(buffer->data, capacity);
  if (!data) {
    return 0;
  }
  buffer->data = data;
  buffer->capacity = capacity;
  return 1;
}

static int boz_buffer_append(BozBuffer *buffer, const void *data, size_t size) {
  if (!boz_buffer_reserve(buffer, size)) {
    return 0;
  }
  if (size) {
    memcpy(buffer->data + buffer->size, data, size);
  }
  buffer->size += size;
  return 1;
}

static int boz_buffer_append_char(BozBuffer *buffer, char value) { return boz_buffer_append(buffer, &value, 1); }

static int boz_buffer_append_u32(BozBuffer *buffer, uint32_t value) {
  uint8_t bytes[4] = {
      (uint8_t)value,
      (uint8_t)(value >> 8),
      (uint8_t)(value >> 16),
      (uint8_t)(value >> 24),
  };
  return boz_buffer_append(buffer, bytes, sizeof(bytes));
}

static int boz_buffer_append_i32(BozBuffer *buffer, int32_t value) { return boz_buffer_append_u32(buffer, (uint32_t)value); }

static int boz_buffer_append_f32(BozBuffer *buffer, float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return boz_buffer_append_u32(buffer, bits);
}

static int boz_buffer_append_format(BozBuffer *buffer, const char *format, ...) {
  char stack[128];
  va_list args;
  va_start(args, format);
  int length = vsnprintf(stack, sizeof(stack), format, args);
  va_end(args);
  if (length < 0) {
    return 0;
  }
  if ((size_t)length < sizeof(stack)) {
    return boz_buffer_append(buffer, stack, (size_t)length);
  }

  char *text = malloc((size_t)length + 1);
  if (!text) {
    return 0;
  }
  va_start(args, format);
  vsnprintf(text, (size_t)length + 1, format, args);
  va_end(args);
  int result = boz_buffer_append(buffer, text, (size_t)length);
  free(text);
  return result;
}

static const BozCvarType *boz_cvar_type_by_hash(uint32_t hash) {
  for (size_t i = 0; i < sizeof(boz_cvar_types) / sizeof(boz_cvar_types[0]); i++) {
    if (boz_cvar_types[i].hash == hash) {
      return &boz_cvar_types[i];
    }
  }
  return NULL;
}

static const BozCvarType *boz_cvar_type_by_name(const char *name, size_t name_size) {
  for (size_t i = 0; i < sizeof(boz_cvar_types) / sizeof(boz_cvar_types[0]); i++) {
    if (strlen(boz_cvar_types[i].name) == name_size && memcmp(boz_cvar_types[i].name, name, name_size) == 0) {
      return &boz_cvar_types[i];
    }
  }
  return NULL;
}

static int boz_checked_count_size(uint32_t count, size_t element_size, size_t remaining, size_t *size_out) {
  if ((size_t)count > (SIZE_MAX - 4) / element_size) {
    return 0;
  }
  size_t size = 4 + (size_t)count * element_size;
  if (size > remaining) {
    return 0;
  }
  *size_out = size;
  return 1;
}

static int boz_console_parse_layout(const uint8_t *binary, size_t binary_size, BozConsoleLayout *layout) {
  memset(layout, 0, sizeof(*layout));
  if (!binary || binary_size < 4) {
    return 0;
  }

  uint32_t count = boz_read_u32(binary);
  if (count > (binary_size - 4) / 6) {
    return 0;
  }
  BozCvarRecord *records = calloc(count ? count : 1, sizeof(*records));
  if (!records) {
    return 0;
  }

  size_t offset = 4;
  for (uint32_t i = 0; i < count; i++) {
    if (binary_size - offset < 5) {
      free(records);
      return 0;
    }

    BozCvarRecord *record = &records[i];
    record->record_offset = offset;
    record->type = boz_cvar_type_by_hash(boz_read_u32(binary + offset));
    if (!record->type) {
      free(records);
      return 0;
    }
    offset += 4;

    record->name_offset = offset;
    const uint8_t *terminator = memchr(binary + offset, 0, binary_size - offset);
    if (!terminator) {
      free(records);
      return 0;
    }
    record->name_size = (size_t)(terminator - (binary + offset));
    offset += record->name_size + 1;
    record->value_offset = offset;

    size_t remaining = binary_size - offset;
    switch (record->type->encoding) {
    case BOZ_CVAR_I32:
    case BOZ_CVAR_FIXED:
    case BOZ_CVAR_F32:
      record->value_size = 4;
      break;
    case BOZ_CVAR_BOOL:
      record->value_size = 1;
      break;
    case BOZ_CVAR_STRING: {
      const uint8_t *value_end = memchr(binary + offset, 0, remaining);
      if (!value_end) {
        free(records);
        return 0;
      }
      record->value_size = (size_t)(value_end - (binary + offset)) + 1;
      break;
    }
    case BOZ_CVAR_I32_ARRAY:
    case BOZ_CVAR_F32_ARRAY:
    case BOZ_CVAR_VEC3:
      if (remaining < 4 || !boz_checked_count_size(boz_read_u32(binary + offset), 4, remaining, &record->value_size)) {
        free(records);
        return 0;
      }
      break;
    case BOZ_CVAR_FIXED_GRAPH:
    case BOZ_CVAR_F32_GRAPH:
      if (remaining < 4 || !boz_checked_count_size(boz_read_u32(binary + offset), 8, remaining, &record->value_size)) {
        free(records);
        return 0;
      }
      break;
    }

    if (record->value_size > remaining) {
      free(records);
      return 0;
    }
    offset += record->value_size;
  }

  layout->records = records;
  layout->count = count;
  layout->suffix_offset = offset;
  return 1;
}

static void boz_console_free_layout(BozConsoleLayout *layout) {
  free(layout->records);
  memset(layout, 0, sizeof(*layout));
}

static int boz_append_escaped_string(BozBuffer *output, const uint8_t *value, size_t size) {
  if (!boz_buffer_append_char(output, '"')) {
    return 0;
  }
  for (size_t i = 0; i < size; i++) {
    uint8_t ch = value[i];
    switch (ch) {
    case '\\':
      if (!boz_buffer_append(output, "\\\\", 2)) {
        return 0;
      }
      break;
    case '"':
      if (!boz_buffer_append(output, "\\\"", 2)) {
        return 0;
      }
      break;
    case '\n':
      if (!boz_buffer_append(output, "\\n", 2)) {
        return 0;
      }
      break;
    case '\r':
      if (!boz_buffer_append(output, "\\r", 2)) {
        return 0;
      }
      break;
    case '\t':
      if (!boz_buffer_append(output, "\\t", 2)) {
        return 0;
      }
      break;
    default:
      if (ch < 0x20 || ch == 0x7f) {
        if (!boz_buffer_append_format(output, "\\x%02X", ch)) {
          return 0;
        }
      } else if (!boz_buffer_append(output, &ch, 1)) {
        return 0;
      }
      break;
    }
  }
  return boz_buffer_append_char(output, '"');
}

static int boz_append_fixed(BozBuffer *output, int32_t raw) { return boz_buffer_append_format(output, "%.12g", (double)raw / 4096.0); }

static int boz_append_float(BozBuffer *output, float value) { return boz_buffer_append_format(output, "%.9g", (double)value); }

static int boz_append_array(BozBuffer *output, const uint8_t *value, int is_float, int is_fixed) {
  uint32_t count = boz_read_u32(value);
  if (!boz_buffer_append_char(output, '[')) {
    return 0;
  }
  for (uint32_t i = 0; i < count; i++) {
    if (i && !boz_buffer_append_char(output, ',')) {
      return 0;
    }
    const uint8_t *item = value + 4 + (size_t)i * 4;
    if (is_float) {
      if (!boz_append_float(output, boz_read_f32(item))) {
        return 0;
      }
    } else if (is_fixed) {
      if (!boz_append_fixed(output, boz_read_i32(item))) {
        return 0;
      }
    } else if (!boz_buffer_append_format(output, "%d", boz_read_i32(item))) {
      return 0;
    }
  }
  return boz_buffer_append_char(output, ']');
}

static int boz_append_graph(BozBuffer *output, const uint8_t *value, int is_float) {
  uint32_t count = boz_read_u32(value);
  if (!boz_buffer_append_char(output, '[')) {
    return 0;
  }
  for (uint32_t i = 0; i < count; i++) {
    if (i && !boz_buffer_append_char(output, ',')) {
      return 0;
    }
    const uint8_t *point = value + 4 + (size_t)i * 8;
    if (!boz_buffer_append_char(output, '[')) {
      return 0;
    }
    if (is_float) {
      if (!boz_append_float(output, boz_read_f32(point)) || !boz_buffer_append_char(output, ',') || !boz_append_float(output, boz_read_f32(point + 4))) {
        return 0;
      }
    } else if (!boz_append_fixed(output, boz_read_i32(point)) || !boz_buffer_append_char(output, ',') || !boz_append_fixed(output, boz_read_i32(point + 4))) {
      return 0;
    }
    if (!boz_buffer_append_char(output, ']')) {
      return 0;
    }
  }
  return boz_buffer_append_char(output, ']');
}

static int boz_append_record_value(BozBuffer *output, const uint8_t *binary, const BozCvarRecord *record) {
  const uint8_t *value = binary + record->value_offset;
  switch (record->type->encoding) {
  case BOZ_CVAR_I32:
    return boz_buffer_append_format(output, "%d", boz_read_i32(value));
  case BOZ_CVAR_FIXED:
    return boz_append_fixed(output, boz_read_i32(value));
  case BOZ_CVAR_F32:
    return boz_append_float(output, boz_read_f32(value));
  case BOZ_CVAR_BOOL:
    return boz_buffer_append_char(output, value[0] ? '1' : '0');
  case BOZ_CVAR_STRING:
    return boz_append_escaped_string(output, value, record->value_size - 1);
  case BOZ_CVAR_I32_ARRAY:
  case BOZ_CVAR_VEC3:
    return boz_append_array(output, value, 0, 0);
  case BOZ_CVAR_F32_ARRAY:
    return boz_append_array(output, value, 1, 0);
  case BOZ_CVAR_FIXED_GRAPH:
    return boz_append_graph(output, value, 0);
  case BOZ_CVAR_F32_GRAPH:
    return boz_append_graph(output, value, 1);
  }
  return 0;
}

int boz_console_binary_to_text(const uint8_t *binary, size_t binary_size, char **text_out, size_t *text_size_out) {
  if (!text_out || !text_size_out) {
    return 0;
  }
  *text_out = NULL;
  *text_size_out = 0;

  BozConsoleLayout layout;
  if (!boz_console_parse_layout(binary, binary_size, &layout)) {
    return 0;
  }

  BozBuffer output = {0};
  int result = 1;
  for (uint32_t i = 0; i < layout.count && result; i++) {
    const BozCvarRecord *record = &layout.records[i];
    result = boz_buffer_append_format(&output, "%s ", record->type->name) && boz_buffer_append(&output, binary + record->name_offset, record->name_size) &&
             boz_buffer_append_char(&output, '=') && boz_append_record_value(&output, binary, record) && boz_buffer_append_char(&output, '\n');
  }
  if (result) {
    result = boz_buffer_append_char(&output, '\0');
  }

  boz_console_free_layout(&layout);
  if (!result) {
    free(output.data);
    return 0;
  }

  *text_out = (char *)output.data;
  *text_size_out = output.size - 1;
  return 1;
}

static void boz_text_skip_spaces(BozTextCursor *cursor) {
  while (cursor->cursor < cursor->end && isspace((unsigned char)*cursor->cursor)) {
    cursor->cursor++;
  }
}

static int boz_text_consume(BozTextCursor *cursor, char expected) {
  boz_text_skip_spaces(cursor);
  if (cursor->cursor == cursor->end || *cursor->cursor != expected) {
    return 0;
  }
  cursor->cursor++;
  return 1;
}

static int boz_text_finished(BozTextCursor *cursor) {
  boz_text_skip_spaces(cursor);
  return cursor->cursor == cursor->end;
}

static int boz_text_number_token(BozTextCursor *cursor, char *token, size_t token_size) {
  boz_text_skip_spaces(cursor);
  const char *start = cursor->cursor;
  while (cursor->cursor < cursor->end && !isspace((unsigned char)*cursor->cursor) && *cursor->cursor != ',' && *cursor->cursor != ']') {
    cursor->cursor++;
  }
  size_t size = (size_t)(cursor->cursor - start);
  if (!size || size >= token_size) {
    return 0;
  }
  memcpy(token, start, size);
  token[size] = '\0';
  return 1;
}

static int boz_parse_i32(BozTextCursor *cursor, int32_t *value_out) {
  char token[64];
  if (!boz_text_number_token(cursor, token, sizeof(token))) {
    return 0;
  }
  errno = 0;
  char *end = NULL;
  long value = strtol(token, &end, 0);
  if (errno == ERANGE || !end || *end || value < INT32_MIN || value > INT32_MAX) {
    return 0;
  }
  *value_out = (int32_t)value;
  return 1;
}

static int boz_parse_f32(BozTextCursor *cursor, float *value_out) {
  char token[64];
  if (!boz_text_number_token(cursor, token, sizeof(token))) {
    return 0;
  }
  errno = 0;
  char *end = NULL;
  float value = strtof(token, &end);
  if (errno == ERANGE || !end || *end || !isfinite(value)) {
    return 0;
  }
  *value_out = value;
  return 1;
}

static int boz_parse_fixed(BozTextCursor *cursor, int32_t *value_out) {
  char token[64];
  if (!boz_text_number_token(cursor, token, sizeof(token))) {
    return 0;
  }
  errno = 0;
  char *end = NULL;
  double value = strtod(token, &end);
  double scaled = value * 4096.0;
  if (errno == ERANGE || !end || *end || !isfinite(value) || scaled < (double)INT32_MIN - 0.5 || scaled > (double)INT32_MAX + 0.5) {
    return 0;
  }
  int64_t rounded = scaled < 0.0 ? (int64_t)(scaled - 0.5) : (int64_t)(scaled + 0.5);
  if (rounded < INT32_MIN || rounded > INT32_MAX) {
    return 0;
  }
  *value_out = (int32_t)rounded;
  return 1;
}

static int boz_parse_bool(BozTextCursor *cursor, uint8_t *value_out) {
  char token[16];
  if (!boz_text_number_token(cursor, token, sizeof(token))) {
    return 0;
  }
  for (char *ch = token; *ch; ch++) {
    *ch = (char)tolower((unsigned char)*ch);
  }
  if (strcmp(token, "1") == 0 || strcmp(token, "true") == 0) {
    *value_out = 1;
    return 1;
  }
  if (strcmp(token, "0") == 0 || strcmp(token, "false") == 0) {
    *value_out = 0;
    return 1;
  }
  return 0;
}

static int boz_hex_digit(char ch) {
  if (ch >= '0' && ch <= '9') {
    return ch - '0';
  }
  if (ch >= 'a' && ch <= 'f') {
    return ch - 'a' + 10;
  }
  if (ch >= 'A' && ch <= 'F') {
    return ch - 'A' + 10;
  }
  return -1;
}

static int boz_parse_string(BozTextCursor *cursor, BozBuffer *output) {
  boz_text_skip_spaces(cursor);
  if (cursor->cursor == cursor->end || *cursor->cursor++ != '"') {
    return 0;
  }

  int closed = 0;
  while (cursor->cursor < cursor->end) {
    uint8_t ch = (uint8_t)*cursor->cursor++;
    if (ch == '"') {
      closed = 1;
      break;
    }
    if (ch == '\\') {
      if (cursor->cursor == cursor->end) {
        return 0;
      }
      ch = (uint8_t)*cursor->cursor++;
      switch (ch) {
      case '\\':
      case '"':
        break;
      case 'n':
        ch = '\n';
        break;
      case 'r':
        ch = '\r';
        break;
      case 't':
        ch = '\t';
        break;
      case 'x': {
        if (cursor->end - cursor->cursor < 2) {
          return 0;
        }
        int high = boz_hex_digit(cursor->cursor[0]);
        int low = boz_hex_digit(cursor->cursor[1]);
        if (high < 0 || low < 0) {
          return 0;
        }
        ch = (uint8_t)((high << 4) | low);
        cursor->cursor += 2;
        break;
      }
      default:
        return 0;
      }
    }
    if (!ch || !boz_buffer_append(output, &ch, 1)) {
      return 0;
    }
  }
  return closed && boz_text_finished(cursor) && boz_buffer_append_char(output, '\0');
}

static int boz_parse_array(BozTextCursor *cursor, BozBuffer *output, BozCvarEncoding encoding) {
  if (!boz_text_consume(cursor, '[') || !boz_buffer_append_u32(output, 0)) {
    return 0;
  }

  uint32_t count = 0;
  boz_text_skip_spaces(cursor);
  if (cursor->cursor < cursor->end && *cursor->cursor != ']') {
    for (;;) {
      if (count == UINT32_MAX) {
        return 0;
      }
      if (encoding == BOZ_CVAR_F32_ARRAY) {
        float value;
        if (!boz_parse_f32(cursor, &value) || !boz_buffer_append_f32(output, value)) {
          return 0;
        }
      } else {
        int32_t value;
        if (!boz_parse_i32(cursor, &value) || !boz_buffer_append_i32(output, value)) {
          return 0;
        }
      }
      count++;
      boz_text_skip_spaces(cursor);
      if (cursor->cursor < cursor->end && *cursor->cursor == ',') {
        cursor->cursor++;
        continue;
      }
      break;
    }
  }

  if (!boz_text_consume(cursor, ']') || !boz_text_finished(cursor) || (encoding == BOZ_CVAR_VEC3 && count != 3)) {
    return 0;
  }
  output->data[0] = (uint8_t)count;
  output->data[1] = (uint8_t)(count >> 8);
  output->data[2] = (uint8_t)(count >> 16);
  output->data[3] = (uint8_t)(count >> 24);
  return 1;
}

static int boz_parse_graph(BozTextCursor *cursor, BozBuffer *output, int is_float) {
  if (!boz_text_consume(cursor, '[') || !boz_buffer_append_u32(output, 0)) {
    return 0;
  }

  uint32_t count = 0;
  boz_text_skip_spaces(cursor);
  if (cursor->cursor < cursor->end && *cursor->cursor != ']') {
    for (;;) {
      if (count == UINT32_MAX || !boz_text_consume(cursor, '[')) {
        return 0;
      }
      if (is_float) {
        float x;
        float y;
        if (!boz_parse_f32(cursor, &x) || !boz_text_consume(cursor, ',') || !boz_parse_f32(cursor, &y) || !boz_buffer_append_f32(output, x) ||
            !boz_buffer_append_f32(output, y)) {
          return 0;
        }
      } else {
        int32_t x;
        int32_t y;
        if (!boz_parse_fixed(cursor, &x) || !boz_text_consume(cursor, ',') || !boz_parse_fixed(cursor, &y) || !boz_buffer_append_i32(output, x) ||
            !boz_buffer_append_i32(output, y)) {
          return 0;
        }
      }
      if (!boz_text_consume(cursor, ']')) {
        return 0;
      }
      count++;
      boz_text_skip_spaces(cursor);
      if (cursor->cursor < cursor->end && *cursor->cursor == ',') {
        cursor->cursor++;
        continue;
      }
      break;
    }
  }

  if (!boz_text_consume(cursor, ']') || !boz_text_finished(cursor)) {
    return 0;
  }
  output->data[0] = (uint8_t)count;
  output->data[1] = (uint8_t)(count >> 8);
  output->data[2] = (uint8_t)(count >> 16);
  output->data[3] = (uint8_t)(count >> 24);
  return 1;
}

static int boz_encode_value(const BozCvarType *type, const char *text, size_t text_size, BozBuffer *output) {
  BozTextCursor cursor = {text, text + text_size};
  switch (type->encoding) {
  case BOZ_CVAR_I32: {
    int32_t value;
    return boz_parse_i32(&cursor, &value) && boz_text_finished(&cursor) && boz_buffer_append_i32(output, value);
  }
  case BOZ_CVAR_FIXED: {
    int32_t value;
    return boz_parse_fixed(&cursor, &value) && boz_text_finished(&cursor) && boz_buffer_append_i32(output, value);
  }
  case BOZ_CVAR_F32: {
    float value;
    return boz_parse_f32(&cursor, &value) && boz_text_finished(&cursor) && boz_buffer_append_f32(output, value);
  }
  case BOZ_CVAR_BOOL: {
    uint8_t value;
    return boz_parse_bool(&cursor, &value) && boz_text_finished(&cursor) && boz_buffer_append(output, &value, 1);
  }
  case BOZ_CVAR_STRING:
    return boz_parse_string(&cursor, output);
  case BOZ_CVAR_I32_ARRAY:
  case BOZ_CVAR_F32_ARRAY:
  case BOZ_CVAR_VEC3:
    return boz_parse_array(&cursor, output, type->encoding);
  case BOZ_CVAR_FIXED_GRAPH:
    return boz_parse_graph(&cursor, output, 0);
  case BOZ_CVAR_F32_GRAPH:
    return boz_parse_graph(&cursor, output, 1);
  }
  return 0;
}

static int boz_append_text_records(const char *text, size_t text_size, BozBuffer *output, uint32_t *count_out, size_t *error_line_out) {
  const char *cursor = text;
  const char *end = text + text_size;
  uint32_t count = 0;
  size_t line_number = 1;
  while (cursor < end) {
    const char *line_end = memchr(cursor, '\n', (size_t)(end - cursor));
    line_end = line_end ? line_end : end;
    const char *trimmed_end = line_end;
    while (trimmed_end > cursor && (trimmed_end[-1] == '\r' || trimmed_end[-1] == ' ' || trimmed_end[-1] == '\t')) {
      trimmed_end--;
    }
    const char *line = cursor;
    while (line < trimmed_end && (*line == ' ' || *line == '\t')) {
      line++;
    }

    if (line < trimmed_end && *line != '#') {
      const char *type_end = line;
      while (type_end < trimmed_end && !isspace((unsigned char)*type_end)) {
        type_end++;
      }
      const BozCvarType *type = boz_cvar_type_by_name(line, (size_t)(type_end - line));
      if (!type || type_end == trimmed_end) {
        *error_line_out = line_number;
        return 0;
      }

      const char *name = type_end;
      while (name < trimmed_end && isspace((unsigned char)*name)) {
        name++;
      }
      const char *equals = memchr(name, '=', (size_t)(trimmed_end - name));
      if (!equals) {
        *error_line_out = line_number;
        return 0;
      }
      const char *name_end = equals;
      while (name_end > name && isspace((unsigned char)name_end[-1])) {
        name_end--;
      }
      if (name_end == name) {
        *error_line_out = line_number;
        return 0;
      }

      const char *value = equals + 1;
      while (value < trimmed_end && isspace((unsigned char)*value)) {
        value++;
      }
      if (count == UINT32_MAX) {
        *error_line_out = line_number;
        return 0;
      }

      BozBuffer encoded = {0};
      if (!boz_encode_value(type, value, (size_t)(trimmed_end - value), &encoded)) {
        free(encoded.data);
        *error_line_out = line_number;
        return 0;
      }
      int appended = boz_buffer_append_u32(output, type->hash) && boz_buffer_append(output, name, (size_t)(name_end - name)) &&
                     boz_buffer_append_char(output, '\0') && boz_buffer_append(output, encoded.data, encoded.size);
      free(encoded.data);
      if (!appended) {
        *error_line_out = line_number;
        return 0;
      }
      count++;
    }

    cursor = line_end < end ? line_end + 1 : end;
    line_number++;
  }

  *count_out = count;
  return 1;
}

int boz_console_text_to_binary(const uint8_t *original, size_t original_size, const char *text, size_t text_size, uint8_t **binary_out, size_t *binary_size_out,
                               size_t *error_line_out) {
  if (!text || !binary_out || !binary_size_out || !error_line_out) {
    return 0;
  }
  *binary_out = NULL;
  *binary_size_out = 0;
  *error_line_out = 0;

  BozConsoleLayout layout;
  if (!boz_console_parse_layout(original, original_size, &layout)) {
    return 0;
  }

  BozBuffer output = {0};
  uint32_t count = 0;
  if (!boz_buffer_append_u32(&output, 0) || !boz_append_text_records(text, text_size, &output, &count, error_line_out)) {
    free(output.data);
    boz_console_free_layout(&layout);
    return 0;
  }

  int result = boz_buffer_append(&output, original + layout.suffix_offset, original_size - layout.suffix_offset);
  boz_console_free_layout(&layout);
  if (!result) {
    free(output.data);
    return 0;
  }

  output.data[0] = (uint8_t)count;
  output.data[1] = (uint8_t)(count >> 8);
  output.data[2] = (uint8_t)(count >> 16);
  output.data[3] = (uint8_t)(count >> 24);

  *binary_out = output.data;
  *binary_size_out = output.size;
  return 1;
}
