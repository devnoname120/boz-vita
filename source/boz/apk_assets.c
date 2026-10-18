#include "boz/apk_assets.h"

#include "boz/boz_paths.h"
#include "boz/boz_s3e_host.h"
#include "utils/dialog.h"
#include "utils/utils.h"

#include <sha1/sha1.h>

#include <dirent.h>
#include <errno.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <zlib.h>

#define BOZ_EXPECTED_APK_SIZE 48290070u
#define BOZ_EXPECTED_APK_SHA1 "df054e9144caea0781cf825d185403433d68a717"
#define BOZ_APK_SEGMENT_SIZE 10240u
#define BOZ_APK_MIDDLE_OFFSET 24139915u
#define BOZ_APK_FIRST_10K_SHA1 "81ee7281d1ec166705c422e37ae75369e2f98ddb"
#define BOZ_APK_MIDDLE_10K_SHA1 "be205bf8f477f887625bdfadca4723666c63c4c6"
#define BOZ_APK_LAST_10K_SHA1 "2d11f2637b2e2b6ae26b7eafdf194dae95ca81e4"

#define BOZ_EXPECTED_GLES_LOGICAL_SIZE 337594086u
#define BOZ_EXPECTED_GLES_SHA1 "ab7bac1675a2722986952b76f98bf8119ad8b6b0"
#define BOZ_GLES_SEGMENT_SIZE 10240u
#define BOZ_GLES_MIDDLE_OFFSET 168791923u
#define BOZ_GLES_FIRST_10K_SHA1 "19a5f99e22feedc6a144f0ae86de75ee98ea7149"
#define BOZ_GLES_MIDDLE_10K_SHA1 "b353d9211ccce7ea4dff30508259a5a66c18f343"
#define BOZ_GLES_LAST_10K_SHA1 "ce7d502896c57ff551fc8e5197001d7aea5030d7"

#define ZIP_LOCAL_FILE_HEADER_SIG 0x04034b50u
#define ZIP_CENTRAL_FILE_HEADER_SIG 0x02014b50u
#define ZIP_END_OF_CENTRAL_DIR_SIG 0x06054b50u
#define ZIP_METHOD_STORE 0u
#define ZIP_METHOD_DEFLATE 8u

typedef struct ApkZipEntry {
  char *name;
  uint16_t method;
  uint32_t compressed_size;
  uint32_t uncompressed_size;
  uint32_t local_header_offset;
} ApkZipEntry;

typedef struct ApkZipArchive {
  FILE *fp;
  ApkZipEntry *entries;
  size_t entry_count;
} ApkZipArchive;

typedef struct ApkCandidate {
  char path[512];
  uint64_t modified_time;
  size_t size;
  int valid;
} ApkCandidate;

typedef struct SegmentHash {
  uint32_t offset;
  uint32_t length;
  uint32_t seen;
  SHA1_CTX ctx;
} SegmentHash;

typedef struct SegmentExpectation {
  uint32_t offset;
  uint32_t length;
  const char *expected_sha1;
} SegmentExpectation;

static uint16_t read_le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }

static uint32_t read_le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static int read_exact(FILE *fp, void *buffer, size_t size) { return fread(buffer, 1, size, fp) == size; }

static int string_ends_with_case(const char *str, const char *suffix) {
  size_t str_len = str ? strlen(str) : 0;
  size_t suffix_len = suffix ? strlen(suffix) : 0;
  if (suffix_len > str_len) {
    return 0;
  }
  return strcasecmp(str + str_len - suffix_len, suffix) == 0;
}

static void sha1_to_hex_lower(const uint8_t sha1[SHA1_BLOCK_SIZE], char out[41]) {
  static const char hex[] = "0123456789abcdef";
  for (int i = 0; i < SHA1_BLOCK_SIZE; i++) {
    out[i * 2] = hex[(sha1[i] >> 4) & 0xf];
    out[i * 2 + 1] = hex[sha1[i] & 0xf];
  }
  out[40] = '\0';
}

static int file_sha1sum_segment(FILE *fp, const SegmentExpectation *segment, char out[41]) {
  if (fseek(fp, (long)segment->offset, SEEK_SET) != 0) {
    return 0;
  }
  SHA1_CTX ctx;
  sha1_init(&ctx);

  uint8_t buffer[10 * 1024];
  uint32_t remaining = segment->length;
  while (remaining > 0) {
    size_t chunk = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
    if (fread(buffer, 1, chunk, fp) != chunk) {
      return 0;
    }
    sha1_update(&ctx, buffer, chunk);
    remaining -= (uint32_t)chunk;
  }

  uint8_t hash[SHA1_BLOCK_SIZE];
  sha1_final(&ctx, hash);
  sha1_to_hex_lower(hash, out);
  return 1;
}

static int validate_file_segments_for_file(const char *path, const SegmentExpectation *segments, size_t segment_count) {
  FILE *fp = fopen(path, "rb");
  int ok = fp != NULL;

  for (size_t i = 0; ok && i < segment_count; i++) {
    char sha1[41];
    if (!file_sha1sum_segment(fp, &segments[i], sha1)) {
      ok = 0;
      break;
    }
    if (strcasecmp(sha1, segments[i].expected_sha1) != 0) {
      ok = 0;
    }
  }

  if (fp) {
    fclose(fp);
  }

  return ok;
}

static void show_warning_dialog(const char *message) {
  if (init_msg_dialog(message) < 0) {
    return;
  }
  while (!get_msg_dialog_result()) {
    sceKernelDelayThread(10 * 1000);
  }
}

static void warn_apk_wrong_size(void) {
  show_warning_dialog("Warning: the APK has the wrong size. It should be 46 MB "
                      "with SHA-1 " BOZ_EXPECTED_APK_SHA1 ".");
}

static void warn_apk_unexpected(void) {
  show_warning_dialog("Warning: the APK is not the expected one. It should be "
                      "46 MB with SHA-1 " BOZ_EXPECTED_APK_SHA1 ".");
}

static void warn_apk_fallback(const char *path) {
  char message[512];
  snprintf(message, sizeof(message),
           "Warning: using %.350s, but the APK does not have the expected size 46 "
           "MB with SHA-1 " BOZ_EXPECTED_APK_SHA1 " and the game may misbehave.",
           path);
  show_warning_dialog(message);
}

static void warn_gles_wrong_size(uint32_t logical_size) {
  char message[512];
  snprintf(message, sizeof(message),
           "Warning: the resource archive has logical size %u bytes, but it "
           "should have the "
           "expected size of 322 MB and SHA-1 " BOZ_EXPECTED_GLES_SHA1 ".",
           (unsigned)logical_size);
  show_warning_dialog(message);
}

static void warn_gles_download_wrong_size(size_t size) {
  char message[512];
  snprintf(message, sizeof(message),
           "Warning: the downloaded resource archive has size %u bytes, but it "
           "should have the "
           "expected size of 322 MB and SHA-1 " BOZ_EXPECTED_GLES_SHA1 ".",
           (unsigned)size);
  show_warning_dialog(message);
}

static void warn_gles_wrong_hash(void) {
  show_warning_dialog("Warning: the resource archive has the right size 322 MB "
                      "but does not have "
                      "the right SHA-1 hash of " BOZ_EXPECTED_GLES_SHA1 ".");
}

static int apk_asset_name_is_safe(const char *name) {
  if (!name || !name[0] || name[0] == '/' || strchr(name, ':') || strchr(name, '\\')) {
    return 0;
  }
  if (strstr(name, "../") || strstr(name, "/..") || strcmp(name, "..") == 0) {
    return 0;
  }
  return 1;
}

static int find_end_of_central_dir(FILE *fp, uint32_t *central_dir_offset, uint16_t *entry_count) {
  if (fseek(fp, 0, SEEK_END) != 0) {
    return 0;
  }

  long file_size = ftell(fp);
  if (file_size < 22) {
    return 0;
  }

  long scan_size = file_size < (0xffff + 22) ? file_size : (0xffff + 22);
  uint8_t *tail = malloc((size_t)scan_size);
  if (!tail) {
    return 0;
  }

  if (fseek(fp, file_size - scan_size, SEEK_SET) != 0 || !read_exact(fp, tail, (size_t)scan_size)) {
    free(tail);
    return 0;
  }

  for (long pos = scan_size - 22; pos >= 0; pos--) {
    if (read_le32(tail + pos) != ZIP_END_OF_CENTRAL_DIR_SIG) {
      continue;
    }

    uint16_t disk_number = read_le16(tail + pos + 4);
    uint16_t central_disk = read_le16(tail + pos + 6);
    uint16_t entries_on_disk = read_le16(tail + pos + 8);
    uint16_t entries_total = read_le16(tail + pos + 10);
    uint32_t cd_offset = read_le32(tail + pos + 16);
    if (disk_number != 0 || central_disk != 0 || entries_on_disk != entries_total || entries_total == 0 || cd_offset == UINT32_MAX) {
      free(tail);
      return 0;
    }

    *central_dir_offset = cd_offset;
    *entry_count = entries_total;
    free(tail);
    return 1;
  }

  free(tail);
  return 0;
}

static void apk_zip_close(ApkZipArchive *archive) {
  if (!archive) {
    return;
  }
  for (size_t i = 0; i < archive->entry_count; i++) {
    free(archive->entries[i].name);
  }
  free(archive->entries);
  if (archive->fp) {
    fclose(archive->fp);
  }
  memset(archive, 0, sizeof(*archive));
}

static int apk_zip_open(const char *path, ApkZipArchive *archive) {
  memset(archive, 0, sizeof(*archive));
  archive->fp = fopen(path, "rb");
  if (!archive->fp) {
    return 0;
  }

  uint32_t central_dir_offset = 0;
  uint16_t entry_count = 0;
  if (!find_end_of_central_dir(archive->fp, &central_dir_offset, &entry_count)) {
    apk_zip_close(archive);
    return 0;
  }

  archive->entries = calloc(entry_count, sizeof(*archive->entries));
  if (!archive->entries) {
    apk_zip_close(archive);
    return 0;
  }

  if (fseek(archive->fp, (long)central_dir_offset, SEEK_SET) != 0) {
    apk_zip_close(archive);
    return 0;
  }

  for (uint16_t i = 0; i < entry_count; i++) {
    uint8_t header[46];
    if (!read_exact(archive->fp, header, sizeof(header)) || read_le32(header) != ZIP_CENTRAL_FILE_HEADER_SIG) {
      apk_zip_close(archive);
      return 0;
    }

    uint16_t name_len = read_le16(header + 28);
    uint16_t extra_len = read_le16(header + 30);
    uint16_t comment_len = read_le16(header + 32);
    char *name = malloc((size_t)name_len + 1);
    if (!name || !read_exact(archive->fp, name, name_len)) {
      free(name);
      apk_zip_close(archive);
      return 0;
    }
    name[name_len] = '\0';

    archive->entries[i].name = name;
    archive->entries[i].method = read_le16(header + 10);
    archive->entries[i].compressed_size = read_le32(header + 20);
    archive->entries[i].uncompressed_size = read_le32(header + 24);
    archive->entries[i].local_header_offset = read_le32(header + 42);
    archive->entry_count++;

    if (fseek(archive->fp, (long)extra_len + (long)comment_len, SEEK_CUR) != 0) {
      apk_zip_close(archive);
      return 0;
    }
  }

  return 1;
}

static const ApkZipEntry *apk_zip_find(const ApkZipArchive *archive, const char *name) {
  for (size_t i = 0; i < archive->entry_count; i++) {
    if (strcmp(archive->entries[i].name, name) == 0) {
      return &archive->entries[i];
    }
  }
  return NULL;
}

static int apk_asset_is_loader_archive(const char *relative) { return string_ends_with_case(relative, "_loader.dz"); }

static const ApkZipEntry *apk_find_single_loader_archive_asset(const ApkZipArchive *archive) {
  const ApkZipEntry *found = NULL;
  for (size_t i = 0; i < archive->entry_count; i++) {
    const ApkZipEntry *entry = &archive->entries[i];
    if (strncmp(entry->name, "assets/", 7) != 0) {
      continue;
    }

    const char *relative = entry->name + 7;
    if (!relative[0] || relative[strlen(relative) - 1] == '/' || !apk_asset_name_is_safe(relative)) {
      continue;
    }
    if (!apk_asset_is_loader_archive(relative)) {
      continue;
    }

    if (!found) {
      found = entry;
    }
  }
  return found;
}

static int target_needs_extract(const char *destination, uint32_t expected_size) {
  return !file_exists(destination) || file_size(destination) != expected_size;
}

static int zip_copy_stored(FILE *in, FILE *out, uint32_t compressed_size) {
  uint8_t buffer[64 * 1024];
  uint32_t remaining = compressed_size;

  while (remaining > 0) {
    size_t chunk = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
    if (fread(buffer, 1, chunk, in) != chunk || fwrite(buffer, 1, chunk, out) != chunk) {
      return 0;
    }
    remaining -= (uint32_t)chunk;
  }

  return 1;
}

static int zip_copy_deflated(FILE *in, FILE *out, uint32_t compressed_size, uint32_t uncompressed_size) {
  uint8_t in_buffer[32 * 1024];
  uint8_t out_buffer[32 * 1024];
  uint32_t remaining = compressed_size;
  uint32_t total_out = 0;
  int ok = 1;

  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
    return 0;
  }

  while (ok && remaining > 0) {
    size_t chunk = remaining < sizeof(in_buffer) ? remaining : sizeof(in_buffer);
    if (fread(in_buffer, 1, chunk, in) != chunk) {
      ok = 0;
      break;
    }
    remaining -= (uint32_t)chunk;

    stream.next_in = in_buffer;
    stream.avail_in = (uInt)chunk;
    while (stream.avail_in > 0) {
      stream.next_out = out_buffer;
      stream.avail_out = sizeof(out_buffer);
      int zr = inflate(&stream, remaining == 0 ? Z_FINISH : Z_NO_FLUSH);
      if (zr != Z_OK && zr != Z_STREAM_END && zr != Z_BUF_ERROR) {
        ok = 0;
        break;
      }
      size_t produced = sizeof(out_buffer) - stream.avail_out;
      if (produced > 0 && fwrite(out_buffer, 1, produced, out) != produced) {
        ok = 0;
        break;
      }
      total_out += (uint32_t)produced;
      if (zr == Z_STREAM_END) {
        break;
      }
      if (produced == 0 && stream.avail_in == 0) {
        break;
      }
    }
  }

  int ended = stream.total_out == uncompressed_size;
  inflateEnd(&stream);
  return ok && ended && total_out == uncompressed_size;
}

static int apk_extract_entry(const ApkZipArchive *archive, const ApkZipEntry *entry, const char *destination) {
  if (!entry || !destination || !target_needs_extract(destination, entry->uncompressed_size)) {
    return 1;
  }

  if (!file_mkpath(destination, 0777)) {
    return 0;
  }

  FILE *fp = archive->fp;
  if (fseek(fp, (long)entry->local_header_offset, SEEK_SET) != 0) {
    return 0;
  }

  uint8_t local_header[30];
  if (!read_exact(fp, local_header, sizeof(local_header)) || read_le32(local_header) != ZIP_LOCAL_FILE_HEADER_SIG) {
    return 0;
  }

  uint16_t name_len = read_le16(local_header + 26);
  uint16_t extra_len = read_le16(local_header + 28);
  if (fseek(fp, (long)name_len + (long)extra_len, SEEK_CUR) != 0) {
    return 0;
  }

  char tmp_path[512];
  if (snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", destination) >= (int)sizeof(tmp_path)) {
    return 0;
  }

  FILE *out = fopen(tmp_path, "wb");
  if (!out) {
    return 0;
  }

  int ok = 0;
  if (entry->method == ZIP_METHOD_STORE) {
    ok = zip_copy_stored(fp, out, entry->compressed_size);
  } else if (entry->method == ZIP_METHOD_DEFLATE) {
    ok = zip_copy_deflated(fp, out, entry->compressed_size, entry->uncompressed_size);
  }

  if (fclose(out) != 0) {
    ok = 0;
  }

  if (!ok) {
    remove(tmp_path);
    return 0;
  }

  remove(destination);
  if (rename(tmp_path, destination) != 0) {
    remove(tmp_path);
    return 0;
  }

  return 1;
}

static int apk_extract_required_file(const ApkZipArchive *archive, const char *asset_name, const char *destination) {
  const ApkZipEntry *entry = apk_zip_find(archive, asset_name);
  if (!entry) {
    return 0;
  }
  return apk_extract_entry(archive, entry, destination);
}

static int apk_read_entry_data(const ApkZipArchive *archive, const ApkZipEntry *entry, uint8_t **data, size_t *size) {
  if (!archive || !entry || !data || !size || entry->uncompressed_size == 0) {
    return 0;
  }

  FILE *fp = archive->fp;
  if (fseek(fp, (long)entry->local_header_offset, SEEK_SET) != 0) {
    return 0;
  }

  uint8_t local_header[30];
  if (!read_exact(fp, local_header, sizeof(local_header)) || read_le32(local_header) != ZIP_LOCAL_FILE_HEADER_SIG) {
    return 0;
  }

  uint16_t name_len = read_le16(local_header + 26);
  uint16_t extra_len = read_le16(local_header + 28);
  if (fseek(fp, (long)name_len + (long)extra_len, SEEK_CUR) != 0) {
    return 0;
  }

  uint8_t *output = malloc(entry->uncompressed_size);
  if (!output) {
    return 0;
  }

  int ok = 0;
  if (entry->method == ZIP_METHOD_STORE) {
    ok = fread(output, 1, entry->uncompressed_size, fp) == entry->uncompressed_size;
  } else if (entry->method == ZIP_METHOD_DEFLATE) {
    uint8_t *compressed = malloc(entry->compressed_size);
    if (compressed && fread(compressed, 1, entry->compressed_size, fp) == entry->compressed_size) {
      z_stream stream;
      memset(&stream, 0, sizeof(stream));
      stream.next_in = compressed;
      stream.avail_in = entry->compressed_size;
      stream.next_out = output;
      stream.avail_out = entry->uncompressed_size;
      if (inflateInit2(&stream, -MAX_WBITS) == Z_OK) {
        int zr = inflate(&stream, Z_FINISH);
        ok = zr == Z_STREAM_END && stream.total_out == entry->uncompressed_size;
        inflateEnd(&stream);
      }
    }
    free(compressed);
  }

  if (!ok) {
    free(output);
    return 0;
  }

  *data = output;
  *size = entry->uncompressed_size;
  return 1;
}

static int apk_extract_all_assets(const ApkZipArchive *archive) {
  int seen = 0;
  char destination[512];

  for (size_t i = 0; i < archive->entry_count; i++) {
    const ApkZipEntry *entry = &archive->entries[i];
    if (strncmp(entry->name, "assets/", 7) == 0) {
      const char *relative = entry->name + 7;
      if (!relative[0] || relative[strlen(relative) - 1] == '/') {
        continue;
      }
      if (!apk_asset_name_is_safe(relative)) {
        return 0;
      }
      if (snprintf(destination, sizeof(destination), BOZ_APK_ASSETS_PATH "%s", relative) >= (int)sizeof(destination)) {
        return 0;
      }
      if (!apk_extract_entry(archive, entry, destination)) {
        return 0;
      }
      seen++;
    }
  }

  if (seen == 0) {
    return 0;
  }
  return 1;
}

static int ensure_directory(const char *path) {
  if (is_dir(path)) {
    return 1;
  }
  file_mkpath(path, 0777);
  if (mkdir(path, 0777) == 0 || errno == EEXIST) {
    return is_dir(path);
  }
  return 0;
}

static int validate_apk_segments_for_file(const char *path, int warn_on_mismatch) {
  const SegmentExpectation segments[] = {
      {0, BOZ_APK_SEGMENT_SIZE, BOZ_APK_FIRST_10K_SHA1},
      {BOZ_APK_MIDDLE_OFFSET, BOZ_APK_SEGMENT_SIZE, BOZ_APK_MIDDLE_10K_SHA1},
      {BOZ_EXPECTED_APK_SIZE - BOZ_APK_SEGMENT_SIZE, BOZ_APK_SEGMENT_SIZE, BOZ_APK_LAST_10K_SHA1},
  };

  int ok = validate_file_segments_for_file(path, segments, sizeof(segments) / sizeof(segments[0]));
  if (!ok) {
    if (warn_on_mismatch) {
      warn_apk_unexpected();
    }
    return 0;
  }
  return 1;
}

static int validate_exact_apk_path(char *out, size_t out_size) {
  if (!file_exists(BOZ_APK_PATH)) {
    return 0;
  }

  if (boz_s3e_data_file_verification_enabled()) {
    size_t size = file_size(BOZ_APK_PATH);
    if (size != BOZ_EXPECTED_APK_SIZE) {
      warn_apk_wrong_size();
    } else {
      validate_apk_segments_for_file(BOZ_APK_PATH, 1);
    }
  }
  snprintf(out, out_size, "%s", BOZ_APK_PATH);
  return 1;
}

static int find_best_apk_path(char *out, size_t out_size) {
  if (validate_exact_apk_path(out, out_size)) {
    return 1;
  }

  DIR *dir = opendir(DATA_PATH);
  if (!dir) {
    return 0;
  }

  ApkCandidate most_recent;
  memset(&most_recent, 0, sizeof(most_recent));
  int verify = boz_s3e_data_file_verification_enabled();

  struct dirent *entry;
  while ((entry = readdir(dir)) != NULL) {
    if (!string_ends_with_case(entry->d_name, ".apk")) {
      continue;
    }

    char path[512];
    if (snprintf(path, sizeof(path), DATA_PATH "%s", entry->d_name) >= (int)sizeof(path)) {
      continue;
    }

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
      continue;
    }

    uint64_t modified = (uint64_t)st.st_mtime;
    if (!most_recent.valid || modified >= most_recent.modified_time) {
      snprintf(most_recent.path, sizeof(most_recent.path), "%s", path);
      most_recent.modified_time = modified;
      most_recent.size = (size_t)st.st_size;
      most_recent.valid = 1;
    }

    if (verify && (size_t)st.st_size == BOZ_EXPECTED_APK_SIZE && validate_apk_segments_for_file(path, 0)) {
      snprintf(out, out_size, "%s", path);
      closedir(dir);
      return 1;
    }
  }
  closedir(dir);

  if (!most_recent.valid) {
    return 0;
  }

  if (verify) {
    warn_apk_fallback(most_recent.path);
    if (most_recent.size == BOZ_EXPECTED_APK_SIZE) {
      validate_apk_segments_for_file(most_recent.path, 0);
    }
  }
  snprintf(out, out_size, "%s", most_recent.path);
  return 1;
}

static int gzip_logical_size(const char *path, uint32_t *out_size) {
  FILE *fp = fopen(path, "rb");
  if (!fp) {
    return 0;
  }
  if (fseek(fp, -4, SEEK_END) != 0) {
    fclose(fp);
    return 0;
  }
  uint8_t bytes[4];
  int ok = read_exact(fp, bytes, sizeof(bytes));
  fclose(fp);
  if (!ok) {
    return 0;
  }
  *out_size = read_le32(bytes);
  return 1;
}

static int extracted_gzip_is_current(const char *source, const char *destination, uint32_t logical_size, int have_logical_size) {
  struct stat source_stat;
  struct stat destination_stat;
  if (stat(source, &source_stat) != 0 || stat(destination, &destination_stat) != 0 || !S_ISREG(destination_stat.st_mode)) {
    return 0;
  }
  if (have_logical_size && (size_t)destination_stat.st_size != logical_size) {
    return 0;
  }
  return destination_stat.st_mtime >= source_stat.st_mtime;
}

static void segment_hash_init(SegmentHash *segment, uint32_t offset, uint32_t length) {
  memset(segment, 0, sizeof(*segment));
  segment->offset = offset;
  segment->length = length;
  sha1_init(&segment->ctx);
}

static void segment_hash_update(SegmentHash *segment, uint32_t stream_offset, const uint8_t *data, uint32_t size) {
  uint32_t segment_end = segment->offset + segment->length;
  uint32_t chunk_end = stream_offset + size;
  if (chunk_end <= segment->offset || stream_offset >= segment_end) {
    return;
  }

  uint32_t begin = stream_offset < segment->offset ? segment->offset : stream_offset;
  uint32_t end = chunk_end > segment_end ? segment_end : chunk_end;
  if (end <= begin) {
    return;
  }

  sha1_update(&segment->ctx, data + (begin - stream_offset), end - begin);
  segment->seen += end - begin;
}

static int segment_hash_finish_matches(SegmentHash *segment, const char *expected) {
  uint8_t hash[SHA1_BLOCK_SIZE];
  char hex[41];
  sha1_final(&segment->ctx, hash);
  sha1_to_hex_lower(hash, hex);
  if (segment->seen != segment->length || strcasecmp(hex, expected) != 0) {
    return 0;
  }
  return 1;
}

static int validate_gles_segments_for_file(const char *path) {
  const SegmentExpectation segments[] = {
      {0, BOZ_GLES_SEGMENT_SIZE, BOZ_GLES_FIRST_10K_SHA1},
      {BOZ_GLES_MIDDLE_OFFSET, BOZ_GLES_SEGMENT_SIZE, BOZ_GLES_MIDDLE_10K_SHA1},
      {BOZ_EXPECTED_GLES_LOGICAL_SIZE - BOZ_GLES_SEGMENT_SIZE, BOZ_GLES_SEGMENT_SIZE, BOZ_GLES_LAST_10K_SHA1},
  };

  return validate_file_segments_for_file(path, segments, sizeof(segments) / sizeof(segments[0]));
}

static int find_best_resource_gzip_path(char *out, size_t out_size) {
  DIR *dir = opendir(DATA_PATH);
  if (!dir) {
    return 0;
  }

  ApkCandidate most_recent;
  ApkCandidate matching;
  memset(&most_recent, 0, sizeof(most_recent));
  memset(&matching, 0, sizeof(matching));
  int verify = boz_s3e_data_file_verification_enabled();

  struct dirent *entry;
  while ((entry = readdir(dir)) != NULL) {
    if (!string_ends_with_case(entry->d_name, ".gz")) {
      continue;
    }

    char path[512];
    if (snprintf(path, sizeof(path), DATA_PATH "%s", entry->d_name) >= (int)sizeof(path)) {
      continue;
    }

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
      continue;
    }

    uint64_t modified = (uint64_t)st.st_mtime;
    if (!most_recent.valid || modified >= most_recent.modified_time) {
      snprintf(most_recent.path, sizeof(most_recent.path), "%s", path);
      most_recent.modified_time = modified;
      most_recent.size = (size_t)st.st_size;
      most_recent.valid = 1;
    }

    if (verify) {
      uint32_t logical_size = 0;
      if (gzip_logical_size(path, &logical_size) && logical_size == BOZ_EXPECTED_GLES_LOGICAL_SIZE && (!matching.valid || modified >= matching.modified_time)) {
        snprintf(matching.path, sizeof(matching.path), "%s", path);
        matching.modified_time = modified;
        matching.size = (size_t)st.st_size;
        matching.valid = 1;
      }
    }
  }
  closedir(dir);

  if (matching.valid) {
    snprintf(out, out_size, "%s", matching.path);
    return 1;
  }
  if (!most_recent.valid) {
    return 0;
  }

  if (verify) {
    uint32_t logical_size = 0;
    int have_logical_size = gzip_logical_size(most_recent.path, &logical_size);
    warn_gles_wrong_size(have_logical_size ? logical_size : 0);
  }
  snprintf(out, out_size, "%s", most_recent.path);
  return 1;
}

static int find_downloaded_gles_archive_path(char *out, size_t out_size) {
  DIR *dir = opendir(DATA_PATH);
  if (!dir) {
    return 0;
  }

  ApkCandidate most_recent;
  ApkCandidate matching;
  memset(&most_recent, 0, sizeof(most_recent));
  memset(&matching, 0, sizeof(matching));
  int verify = boz_s3e_data_file_verification_enabled();

  struct dirent *entry;
  while ((entry = readdir(dir)) != NULL) {
    if (!string_ends_with_case(entry->d_name, BOZ_RESOURCE_ARCHIVE_SUFFIX)) {
      continue;
    }

    char path[512];
    if (snprintf(path, sizeof(path), DATA_PATH "%s", entry->d_name) >= (int)sizeof(path)) {
      continue;
    }

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
      continue;
    }

    uint64_t modified = (uint64_t)st.st_mtime;
    if (!most_recent.valid || modified >= most_recent.modified_time) {
      snprintf(most_recent.path, sizeof(most_recent.path), "%s", path);
      most_recent.modified_time = modified;
      most_recent.size = (size_t)st.st_size;
      most_recent.valid = 1;
    }

    if (verify && (size_t)st.st_size == BOZ_EXPECTED_GLES_LOGICAL_SIZE && (!matching.valid || modified >= matching.modified_time)) {
      snprintf(matching.path, sizeof(matching.path), "%s", path);
      matching.modified_time = modified;
      matching.size = (size_t)st.st_size;
      matching.valid = 1;
    }
  }
  closedir(dir);

  if (matching.valid) {
    snprintf(out, out_size, "%s", matching.path);
    return 1;
  }
  if (most_recent.valid) {
    snprintf(out, out_size, "%s", most_recent.path);
    return 1;
  }
  return 0;
}

static int validate_downloaded_gles_archive(void) {
  char path[512];
  if (!find_downloaded_gles_archive_path(path, sizeof(path))) {
    return 1;
  }
  if (!boz_s3e_data_file_verification_enabled()) {
    return 1;
  }

  size_t size = file_size(path);
  if (size != BOZ_EXPECTED_GLES_LOGICAL_SIZE) {
    warn_gles_download_wrong_size(size);
    return 0;
  }

  if (!validate_gles_segments_for_file(path)) {
    warn_gles_wrong_hash();
    return 0;
  }

  return 1;
}

static int make_resource_archive_destination(const char *source, char *out, size_t out_size) {
  const char *base = source ? strrchr(source, '/') : NULL;
  base = base ? base + 1 : source;
  if (!base || !base[0]) {
    return 0;
  }

  char name[256];
  size_t base_length = strlen(base);
  if (base_length >= sizeof(name)) {
    return 0;
  }
  memcpy(name, base, base_length + 1);
  size_t len = strlen(name);
  if (len > 3 && strcasecmp(name + len - 3, ".gz") == 0) {
    name[len - 3] = '\0';
    len -= 3;
  }

  char archive_name[300];
  if (len > 0 && name[len - 1] == '1') {
    snprintf(archive_name, sizeof(archive_name), "%s.dz", name);
  } else {
    snprintf(archive_name, sizeof(archive_name), "%s1.dz", name);
  }

  return snprintf(out, out_size, DATA_PATH "%s", archive_name) < (int)out_size;
}

static int extract_gzip_to_file(const char *source, const char *destination, int validate_segments) {
  if (!file_mkpath(destination, 0777)) {
    return 0;
  }

  char tmp_path[512];
  if (snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", destination) >= (int)sizeof(tmp_path)) {
    return 0;
  }

  gzFile gz = gzopen(source, "rb");
  if (!gz) {
    return 0;
  }

  FILE *out = fopen(tmp_path, "wb");
  if (!out) {
    gzclose(gz);
    return 0;
  }

  SegmentHash first;
  SegmentHash middle;
  SegmentHash last;
  if (validate_segments) {
    segment_hash_init(&first, 0, BOZ_GLES_SEGMENT_SIZE);
    segment_hash_init(&middle, BOZ_GLES_MIDDLE_OFFSET, BOZ_GLES_SEGMENT_SIZE);
    segment_hash_init(&last, BOZ_EXPECTED_GLES_LOGICAL_SIZE - BOZ_GLES_SEGMENT_SIZE, BOZ_GLES_SEGMENT_SIZE);
  }

  uint8_t buffer[64 * 1024];
  uint32_t total_out = 0;
  int ok = 1;
  for (;;) {
    int got = gzread(gz, buffer, sizeof(buffer));
    if (got < 0) {
      ok = 0;
      break;
    }
    if (got == 0) {
      break;
    }
    if (fwrite(buffer, 1, (size_t)got, out) != (size_t)got) {
      ok = 0;
      break;
    }
    if (validate_segments) {
      segment_hash_update(&first, total_out, buffer, (uint32_t)got);
      segment_hash_update(&middle, total_out, buffer, (uint32_t)got);
      segment_hash_update(&last, total_out, buffer, (uint32_t)got);
    }
    total_out += (uint32_t)got;
  }

  if (fclose(out) != 0) {
    ok = 0;
  }
  gzclose(gz);

  if (validate_segments) {
    ok = ok && total_out == BOZ_EXPECTED_GLES_LOGICAL_SIZE;
    ok = segment_hash_finish_matches(&first, BOZ_GLES_FIRST_10K_SHA1) && ok;
    ok = segment_hash_finish_matches(&middle, BOZ_GLES_MIDDLE_10K_SHA1) && ok;
    ok = segment_hash_finish_matches(&last, BOZ_GLES_LAST_10K_SHA1) && ok;
    if (!ok) {
      warn_gles_wrong_hash();
    }
  }

  if (!ok) {
    remove(tmp_path);
    return 0;
  }

  remove(destination);
  if (rename(tmp_path, destination) != 0) {
    remove(tmp_path);
    return 0;
  }

  return 1;
}

static int prepare_gles_resource_archive(void) {
  char source[512];
  if (!find_best_resource_gzip_path(source, sizeof(source))) {
    return validate_downloaded_gles_archive();
  }

  char destination[512];
  if (!make_resource_archive_destination(source, destination, sizeof(destination))) {
    return 0;
  }

  int verify = boz_s3e_data_file_verification_enabled();
  uint32_t logical_size = 0;
  int have_logical_size = gzip_logical_size(source, &logical_size);
  int validate_segments = verify && have_logical_size && logical_size == BOZ_EXPECTED_GLES_LOGICAL_SIZE;

  if (verify && !validate_segments) {
    warn_gles_wrong_size(have_logical_size ? logical_size : 0);
  }

  if (!verify && extracted_gzip_is_current(source, destination, logical_size, have_logical_size)) {
    return 1;
  }

  if (validate_segments && file_exists(destination) && file_size(destination) == BOZ_EXPECTED_GLES_LOGICAL_SIZE &&
      validate_gles_segments_for_file(destination)) {
    return 1;
  }

  return extract_gzip_to_file(source, destination, validate_segments);
}

int boz_apk_prepare_data_files(void) {
  char apk_path[512];
  if (!find_best_apk_path(apk_path, sizeof(apk_path))) {
    return -1;
  }

  ApkZipArchive archive;
  if (!apk_zip_open(apk_path, &archive)) {
    return -1;
  }

  int ok = 1;
  ok = apk_extract_required_file(&archive, "assets/boz.s3e", BOZ_GAME_S3E_PATH) && ok;
  if (!apk_find_single_loader_archive_asset(&archive)) {
    ok = 0;
  }
  ok = apk_extract_all_assets(&archive) && ok;
  ok = ensure_directory(BOZ_DATA_GLES1_PATH) && ok;
  if (!file_exists(BOZ_GAME_S3E_PATH)) {
    ok = 0;
  }

  apk_zip_close(&archive);

  ok = prepare_gles_resource_archive() && ok;
  return ok ? 0 : -1;
}

int boz_apk_read_entry(const char *entry_name, uint8_t **data, size_t *size) {
  if (!entry_name || !data || !size) {
    return 0;
  }
  *data = NULL;
  *size = 0;

  char apk_path[512];
  if (!find_best_apk_path(apk_path, sizeof(apk_path))) {
    return 0;
  }

  ApkZipArchive archive;
  if (!apk_zip_open(apk_path, &archive)) {
    return 0;
  }

  const ApkZipEntry *entry = apk_zip_find(&archive, entry_name);
  int ok = entry && apk_read_entry_data(&archive, entry, data, size);
  apk_zip_close(&archive);
  return ok;
}
