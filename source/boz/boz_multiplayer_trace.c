#include "boz/boz_multiplayer_trace.h"

#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define TRACE_PATH DATA_PATH "multiplayer_trace.txt"
#define TRACE_BUFFER_SIZE (256u * 1024u)
#define TRACE_FILE_LIMIT (8u * 1024u * 1024u)
#define TRACE_FLUSH_INTERVAL_US 500000u
#define TRACE_MAX_BYTES 256u

static char trace_buffer[TRACE_BUFFER_SIZE];
static uint32_t trace_used;
static uint32_t trace_written;
static uint32_t trace_dropped;
static uint64_t trace_flushed_at;
static int trace_started;
static volatile int trace_locked;

static void trace_lock(void) {
  while (__sync_lock_test_and_set(&trace_locked, 1)) {
    sceKernelDelayThread(50);
  }
}

static void trace_unlock(void) {
  __sync_lock_release(&trace_locked);
}

static void trace_append(const char *line, uint32_t size) {
  trace_lock();
  if (trace_used + size > sizeof(trace_buffer)) {
    trace_dropped++;
  } else {
    memcpy(trace_buffer + trace_used, line, size);
    trace_used += size;
  }
  trace_unlock();
}

void boz_multiplayer_trace(const char *format, ...) {
  char line[512];
  int used = snprintf(line, sizeof(line), "%10llu ", (unsigned long long)(sceKernelGetProcessTimeWide() / 1000u));
  va_list args;
  va_start(args, format);
  int added = vsnprintf(line + used, sizeof(line) - (size_t)used - 1u, format, args);
  va_end(args);
  if (added < 0) {
    return;
  }
  uint32_t size = strlen(line);
  line[size++] = '\n';
  trace_append(line, size);
}

void boz_multiplayer_trace_bytes(const char *label, const void *data, uint32_t size) {
  static const char digits[] = "0123456789abcdef";
  char hex[TRACE_MAX_BYTES * 2u + 1u];
  uint32_t shown = size < TRACE_MAX_BYTES ? size : TRACE_MAX_BYTES;
  for (uint32_t i = 0; i < shown; i++) {
    uint8_t value = ((const uint8_t *)data)[i];
    hex[i * 2u] = digits[value >> 4];
    hex[i * 2u + 1u] = digits[value & 15u];
  }
  hex[shown * 2u] = '\0';

  char line[TRACE_MAX_BYTES * 2u + 160u];
  int used = snprintf(line, sizeof(line), "%10llu %s size=%lu %s\n", (unsigned long long)(sceKernelGetProcessTimeWide() / 1000u), label, (unsigned long)size, hex);
  if (used > 0 && (uint32_t)used < sizeof(line)) {
    trace_append(line, (uint32_t)used);
  }
}

void boz_multiplayer_trace_datagram(const char *label, uint32_t addr, uint16_t port, const void *data, int size, int result) {
  const uint8_t *ip = (const uint8_t *)&addr;
  const uint8_t *port_bytes = (const uint8_t *)&port;
  char full[96];
  snprintf(full, sizeof(full), "%s %u.%u.%u.%u:%u result=%d", label, ip[0], ip[1], ip[2], ip[3], (port_bytes[0] << 8) | port_bytes[1], result);
  boz_multiplayer_trace_bytes(full, data, size > 0 ? (uint32_t)size : 0u);
}

/* Called from the network pump, on the game thread. */
void boz_multiplayer_trace_flush(void) {
  uint64_t now = sceKernelGetProcessTimeWide();
  if (!trace_used || now - trace_flushed_at < TRACE_FLUSH_INTERVAL_US) {
    return;
  }
  trace_flushed_at = now;

  trace_lock();
  if (trace_written < TRACE_FILE_LIMIT) {
    SceUID file = sceIoOpen(TRACE_PATH, SCE_O_WRONLY | SCE_O_CREAT | (trace_started ? SCE_O_APPEND : SCE_O_TRUNC), 0666);
    if (file >= 0) {
      trace_started = 1;
      sceIoWrite(file, trace_buffer, trace_used);
      sceIoClose(file);
      trace_written += trace_used;
    }
  }
  trace_used = 0;
  trace_unlock();
}
