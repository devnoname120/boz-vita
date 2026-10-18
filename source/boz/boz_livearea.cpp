#include "boz/boz_livearea.h"

#include "boz/boz_paths.h"
#include "boz/pvrt-dec.h"
#include "utils/utils.h"

#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>
#include <psp2/types.h>

extern "C" SceInt32 sceLiveAreaGetRevision(SceInt64 *revision);
extern "C" SceInt32 sceLiveAreaReplaceAllForTitleAsync(const char *contentsPath, const char *titleId, const void *lastModified);
extern "C" SceInt32 sceLiveAreaEnableBgAppMode(void);
#endif

#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#ifndef BOZ_TITLE_ID
#define BOZ_TITLE_ID "BOZ000001"
#endif

namespace {

// Bump this whenever the generated LiveArea template, images, or installation behavior changes.
#define BOZ_LIVEAREA_CONTENT_REVISION 13
static_assert(BOZ_LIVEAREA_CONTENT_REVISION > 1, "Generated LiveArea revision must be newer than the packaged placeholder revision.");
#define BOZ_LIVEAREA_WORKER_PRIORITY 160
#define BOZ_LIVEAREA_WORKER_STACK_SIZE (512 * 1024)
constexpr uint32_t BOZ_TITLE_WIDTH = 2048;
constexpr uint32_t BOZ_TITLE_HEIGHT = 1024;
constexpr uint32_t BOZ_TITLE_STORAGE_WIDTH = 2048;
constexpr uint32_t BOZ_TITLE_STORAGE_HEIGHT = 2048;
constexpr uint32_t BOZ_TITLE_DATA_SIZE = 2097152;
constexpr uint32_t BOZ_PVRTC4_GL_FORMAT = 0x8c02;
constexpr size_t BOZ_IMAGE_HEADER_SIZE = 41;
constexpr size_t BOZ_IMAGE_METADATA_SIZE = 44;
constexpr size_t BOZ_IMAGE_DATA_DELTA = BOZ_IMAGE_HEADER_SIZE + BOZ_IMAGE_METADATA_SIZE;
constexpr uint64_t BOZ_TITLE_KNOWN_RECORD_OFFSET = 29798323;
constexpr int BOZ_PNG_COMPRESSION_LEVEL = 3;
constexpr size_t BOZ_STAGED_TEMPLATE_MAX_SIZE = 4096;

constexpr const char *kTitleGroupPath = BOZ_DATA_GLES1_PATH "frontend/frontend.group.bin";
constexpr const char *kContentsPath = BOZ_CACHE_PATH "livearea-generated-assets/sce_sys/livearea/contents";
constexpr const char *kContentsRoot = BOZ_CACHE_PATH "livearea-generated-assets/sce_sys/livearea/contents/";
std::atomic_bool g_livearea_worker_started{false};

struct RgbImage {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> pixels;
};

struct IndexedImage {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> pixels;
  std::array<uint8_t, 256 * 3> palette{};
};

struct GeneratedAsset {
  const char *relative_path;
  std::vector<uint8_t> data;
};

struct HistogramEntry {
  uint32_t count = 0;
  uint64_t red = 0;
  uint64_t green = 0;
  uint64_t blue = 0;
};

struct ColorPoint {
  uint16_t bin;
  uint8_t red;
  uint8_t green;
  uint8_t blue;
  HistogramEntry histogram;
};

struct ColorBox {
  size_t begin = 0;
  size_t end = 0;
  uint64_t count = 0;
  uint8_t red_min = 0;
  uint8_t red_max = 0;
  uint8_t green_min = 0;
  uint8_t green_max = 0;
  uint8_t blue_min = 0;
  uint8_t blue_max = 0;
};

static uint16_t read_le16(const uint8_t *data) { return (uint16_t)(data[0] | ((uint16_t)data[1] << 8)); }

static uint32_t read_le32(const uint8_t *data) {
  return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static uint32_t read_be32(const uint8_t *data) {
  return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | (uint32_t)data[3];
}

static void append_be32(std::vector<uint8_t> &data, uint32_t value) {
  data.push_back((uint8_t)(value >> 24));
  data.push_back((uint8_t)(value >> 16));
  data.push_back((uint8_t)(value >> 8));
  data.push_back((uint8_t)value);
}

static bool get_installed_content_revision(int64_t *revision) {
#ifdef __vita__
  bool module_was_loaded = sceSysmoduleIsLoaded(SCE_SYSMODULE_LIVEAREA) == SCE_SYSMODULE_LOADED;
  if (!module_was_loaded) {
    int load_result = sceSysmoduleLoadModule(SCE_SYSMODULE_LIVEAREA);
    if (load_result < 0) {
      return false;
    }
  }

  SceInt64 current_revision = 0;
  int revision_result = sceLiveAreaGetRevision(&current_revision);
  if (!module_was_loaded) {
    (void)sceSysmoduleUnloadModule(SCE_SYSMODULE_LIVEAREA);
  }
  if (revision_result < 0) {
    return false;
  }
  *revision = (int64_t)current_revision;
  return true;
#else
  (void)revision;
  return false;
#endif
}

static bool installed_livearea_is_current() {
  int64_t installed_revision = -1;
  if (!get_installed_content_revision(&installed_revision)) {
    return false;
  }
  if (installed_revision >= BOZ_LIVEAREA_CONTENT_REVISION) {
    return true;
  }
  return false;
}

static bool title_header_matches(const uint8_t *header) {
  return header[0] == 35 && read_le16(header + 3) == BOZ_TITLE_WIDTH && read_le16(header + 5) == BOZ_TITLE_HEIGHT &&
         read_le32(header + 21) == BOZ_PVRTC4_GL_FORMAT && read_le32(header + 29) == BOZ_TITLE_STORAGE_WIDTH &&
         read_le32(header + 33) == BOZ_TITLE_STORAGE_HEIGHT && read_le32(header + 37) == BOZ_TITLE_DATA_SIZE;
}

static bool title_record_matches_at(FILE *fp, uint64_t record_offset) {
  if (record_offset > LONG_MAX || fseek(fp, (long)record_offset, SEEK_SET) != 0) {
    return false;
  }
  std::array<uint8_t, BOZ_IMAGE_HEADER_SIZE> header{};
  return fread(header.data(), 1, header.size(), fp) == header.size() && title_header_matches(header.data());
}

static bool find_title_record(FILE *fp, uint64_t *record_offset) {
  constexpr size_t chunk_size = 64 * 1024;
  std::array<uint8_t, chunk_size + BOZ_IMAGE_HEADER_SIZE - 1> buffer{};
  size_t carry = 0;
  uint64_t buffer_offset = 0;
  uint64_t next_scan_offset = 0;
  int matches = 0;

  for (;;) {
    size_t got = fread(buffer.data() + carry, 1, chunk_size, fp);
    size_t total = carry + got;
    for (size_t i = 0; i + BOZ_IMAGE_HEADER_SIZE <= total; i++) {
      uint64_t absolute = buffer_offset + i;
      if (absolute >= next_scan_offset && title_header_matches(buffer.data() + i)) {
        *record_offset = absolute;
        matches++;
      }
    }

    if (got < chunk_size) {
      if (ferror(fp)) {
        return false;
      }
      break;
    }

    carry = std::min(total, BOZ_IMAGE_HEADER_SIZE - 1);
    memmove(buffer.data(), buffer.data() + total - carry, carry);
    buffer_offset += total - carry;
    next_scan_offset = buffer_offset;
  }

  return matches == 1;
}

static bool load_title_image(RgbImage *image) {
  FILE *fp = fopen(kTitleGroupPath, "rb");
  if (!fp) {
    return false;
  }

  uint64_t record_offset = 0;
  bool found = title_record_matches_at(fp, BOZ_TITLE_KNOWN_RECORD_OFFSET);
  if (found) {
    record_offset = BOZ_TITLE_KNOWN_RECORD_OFFSET;
  } else {
    if (fseek(fp, 0, SEEK_SET) != 0) {
      fclose(fp);
      return false;
    }
    found = find_title_record(fp, &record_offset);
  }
  if (!found || fseek(fp, (long)(record_offset + BOZ_IMAGE_DATA_DELTA), SEEK_SET) != 0) {
    fclose(fp);
    return false;
  }

  std::vector<uint8_t> compressed(BOZ_TITLE_DATA_SIZE);
  if (fread(compressed.data(), 1, compressed.size(), fp) != compressed.size()) {
    fclose(fp);
    return false;
  }
  fclose(fp);

  std::vector<uint8_t> rgba((size_t)BOZ_TITLE_STORAGE_WIDTH * BOZ_TITLE_STORAGE_HEIGHT * 4);
  pvr::PVRTDecompressPVRTC(compressed.data(), 0, BOZ_TITLE_STORAGE_WIDTH, BOZ_TITLE_STORAGE_HEIGHT, 0, rgba.data());

  image->width = BOZ_TITLE_WIDTH;
  image->height = BOZ_TITLE_HEIGHT;
  image->pixels.resize((size_t)image->width * image->height * 3);
  for (uint32_t y = 0; y < image->height; y++) {
    for (uint32_t x = 0; x < image->width; x++) {
      size_t source = ((size_t)y * BOZ_TITLE_STORAGE_WIDTH + x) * 4;
      size_t target = ((size_t)y * image->width + x) * 3;
      uint32_t alpha = rgba[source + 3];
      image->pixels[target] = (uint8_t)((rgba[source] * alpha + 127) / 255);
      image->pixels[target + 1] = (uint8_t)((rgba[source + 1] * alpha + 127) / 255);
      image->pixels[target + 2] = (uint8_t)((rgba[source + 2] * alpha + 127) / 255);
    }
  }
  return true;
}

static RgbImage resize_cover(const RgbImage &source, uint32_t target_width, uint32_t target_height) {
  RgbImage target;
  target.width = target_width;
  target.height = target_height;
  target.pixels.resize((size_t)target_width * target_height * 3);

  double scale = std::max((double)target_width / source.width, (double)target_height / source.height);
  double visible_width = target_width / scale;
  double visible_height = target_height / scale;
  double source_left = ((double)source.width - visible_width) * 0.5;
  double source_top = ((double)source.height - visible_height) * 0.5;

  for (uint32_t y = 0; y < target_height; y++) {
    double source_y = source_top + ((double)y + 0.5) / scale - 0.5;
    int y0 = std::clamp((int)floor(source_y), 0, (int)source.height - 1);
    int y1 = std::min(y0 + 1, (int)source.height - 1);
    double fy = std::clamp(source_y - floor(source_y), 0.0, 1.0);
    for (uint32_t x = 0; x < target_width; x++) {
      double source_x = source_left + ((double)x + 0.5) / scale - 0.5;
      int x0 = std::clamp((int)floor(source_x), 0, (int)source.width - 1);
      int x1 = std::min(x0 + 1, (int)source.width - 1);
      double fx = std::clamp(source_x - floor(source_x), 0.0, 1.0);
      for (int channel = 0; channel < 3; channel++) {
        double top = source.pixels[((size_t)y0 * source.width + x0) * 3 + channel] * (1.0 - fx) +
                     source.pixels[((size_t)y0 * source.width + x1) * 3 + channel] * fx;
        double bottom = source.pixels[((size_t)y1 * source.width + x0) * 3 + channel] * (1.0 - fx) +
                        source.pixels[((size_t)y1 * source.width + x1) * 3 + channel] * fx;
        target.pixels[((size_t)y * target_width + x) * 3 + channel] = (uint8_t)std::clamp((int)lround(top * (1.0 - fy) + bottom * fy), 0, 255);
      }
    }
  }
  return target;
}

static void update_box(const std::vector<ColorPoint> &points, ColorBox *box) {
  const ColorPoint &first = points[box->begin];
  box->count = 0;
  box->red_min = box->red_max = first.red;
  box->green_min = box->green_max = first.green;
  box->blue_min = box->blue_max = first.blue;
  for (size_t i = box->begin; i < box->end; i++) {
    const ColorPoint &point = points[i];
    box->count += point.histogram.count;
    box->red_min = std::min(box->red_min, point.red);
    box->red_max = std::max(box->red_max, point.red);
    box->green_min = std::min(box->green_min, point.green);
    box->green_max = std::max(box->green_max, point.green);
    box->blue_min = std::min(box->blue_min, point.blue);
    box->blue_max = std::max(box->blue_max, point.blue);
  }
}

static IndexedImage quantize_image(const RgbImage &source) {
  std::vector<HistogramEntry> histogram(32 * 32 * 32);
  size_t pixel_count = (size_t)source.width * source.height;
  for (size_t pixel = 0; pixel < pixel_count; pixel++) {
    uint8_t red = source.pixels[pixel * 3];
    uint8_t green = source.pixels[pixel * 3 + 1];
    uint8_t blue = source.pixels[pixel * 3 + 2];
    uint16_t bin = (uint16_t)(((red >> 3) << 10) | ((green >> 3) << 5) | (blue >> 3));
    HistogramEntry &entry = histogram[bin];
    entry.count++;
    entry.red += red;
    entry.green += green;
    entry.blue += blue;
  }

  std::vector<ColorPoint> points;
  points.reserve(histogram.size());
  for (uint32_t bin = 0; bin < histogram.size(); bin++) {
    if (histogram[bin].count) {
      points.push_back({(uint16_t)bin, (uint8_t)(bin >> 10), (uint8_t)((bin >> 5) & 31), (uint8_t)(bin & 31), histogram[bin]});
    }
  }

  std::vector<ColorBox> boxes;
  boxes.reserve(256);
  boxes.push_back({0, points.size()});
  update_box(points, &boxes[0]);

  while (boxes.size() < 256) {
    size_t selected = boxes.size();
    uint64_t selected_score = 0;
    for (size_t i = 0; i < boxes.size(); i++) {
      const ColorBox &box = boxes[i];
      if (box.end - box.begin < 2) {
        continue;
      }
      uint64_t red_range = box.red_max - box.red_min;
      uint64_t green_range = box.green_max - box.green_min;
      uint64_t blue_range = box.blue_max - box.blue_min;
      uint64_t score = box.count * (red_range * red_range + green_range * green_range + blue_range * blue_range);
      if (selected == boxes.size() || score > selected_score) {
        selected = i;
        selected_score = score;
      }
    }
    if (selected == boxes.size()) {
      break;
    }

    ColorBox original = boxes[selected];
    int channel = 0;
    int red_range = original.red_max - original.red_min;
    int green_range = original.green_max - original.green_min;
    int blue_range = original.blue_max - original.blue_min;
    if (green_range > red_range && green_range >= blue_range) {
      channel = 1;
    } else if (blue_range > red_range && blue_range > green_range) {
      channel = 2;
    }
    std::sort(points.begin() + original.begin, points.begin() + original.end, [channel](const ColorPoint &left, const ColorPoint &right) {
      uint8_t left_value = channel == 0 ? left.red : channel == 1 ? left.green : left.blue;
      uint8_t right_value = channel == 0 ? right.red : channel == 1 ? right.green : right.blue;
      return left_value < right_value;
    });

    uint64_t half = original.count / 2;
    uint64_t accumulated = 0;
    size_t split = original.begin + 1;
    for (size_t i = original.begin; i + 1 < original.end; i++) {
      accumulated += points[i].histogram.count;
      if (accumulated >= half) {
        split = i + 1;
        break;
      }
    }
    split = std::clamp(split, original.begin + 1, original.end - 1);

    boxes[selected] = {original.begin, split};
    update_box(points, &boxes[selected]);
    boxes.push_back({split, original.end});
    update_box(points, &boxes.back());
  }

  IndexedImage indexed;
  indexed.width = source.width;
  indexed.height = source.height;
  indexed.pixels.resize(pixel_count);
  std::vector<uint8_t> lookup(32 * 32 * 32);

  for (size_t palette_index = 0; palette_index < boxes.size(); palette_index++) {
    const ColorBox &box = boxes[palette_index];
    uint64_t count = 0;
    uint64_t red = 0;
    uint64_t green = 0;
    uint64_t blue = 0;
    for (size_t i = box.begin; i < box.end; i++) {
      count += points[i].histogram.count;
      red += points[i].histogram.red;
      green += points[i].histogram.green;
      blue += points[i].histogram.blue;
    }
    indexed.palette[palette_index * 3] = (uint8_t)((red + count / 2) / count);
    indexed.palette[palette_index * 3 + 1] = (uint8_t)((green + count / 2) / count);
    indexed.palette[palette_index * 3 + 2] = (uint8_t)((blue + count / 2) / count);
  }

  for (const ColorPoint &point : points) {
    uint64_t best_distance = UINT64_MAX;
    uint8_t best = 0;
    uint32_t red = (uint32_t)(point.histogram.red / point.histogram.count);
    uint32_t green = (uint32_t)(point.histogram.green / point.histogram.count);
    uint32_t blue = (uint32_t)(point.histogram.blue / point.histogram.count);
    for (size_t palette_index = 0; palette_index < boxes.size(); palette_index++) {
      int red_delta = (int)red - indexed.palette[palette_index * 3];
      int green_delta = (int)green - indexed.palette[palette_index * 3 + 1];
      int blue_delta = (int)blue - indexed.palette[palette_index * 3 + 2];
      uint64_t distance = (uint64_t)(red_delta * red_delta + green_delta * green_delta + blue_delta * blue_delta);
      if (distance < best_distance) {
        best_distance = distance;
        best = (uint8_t)palette_index;
      }
    }
    lookup[point.bin] = best;
  }

  for (size_t pixel = 0; pixel < pixel_count; pixel++) {
    uint8_t red = source.pixels[pixel * 3];
    uint8_t green = source.pixels[pixel * 3 + 1];
    uint8_t blue = source.pixels[pixel * 3 + 2];
    uint16_t bin = (uint16_t)(((red >> 3) << 10) | ((green >> 3) << 5) | (blue >> 3));
    indexed.pixels[pixel] = lookup[bin];
  }
  return indexed;
}

static IndexedImage crop_indexed(const IndexedImage &source, uint32_t left, uint32_t top, uint32_t width, uint32_t height) {
  IndexedImage target;
  target.width = width;
  target.height = height;
  target.palette = source.palette;
  target.pixels.resize((size_t)width * height);
  for (uint32_t y = 0; y < height; y++) {
    memcpy(target.pixels.data() + (size_t)y * width, source.pixels.data() + (size_t)(top + y) * source.width + left, width);
  }
  return target;
}

static void append_png_chunk(std::vector<uint8_t> &png, const char type[4], const uint8_t *data, size_t size) {
  append_be32(png, (uint32_t)size);
  size_t crc_start = png.size();
  png.insert(png.end(), type, type + 4);
  if (size) {
    png.insert(png.end(), data, data + size);
  }
  uLong crc = crc32(0L, Z_NULL, 0);
  crc = crc32(crc, png.data() + crc_start, 4 + size);
  append_be32(png, (uint32_t)crc);
}

static std::vector<uint8_t> encode_indexed_png(const IndexedImage &image) {
  std::vector<uint8_t> raw(((size_t)image.width + 1) * image.height);
  for (uint32_t y = 0; y < image.height; y++) {
    size_t row = (size_t)y * (image.width + 1);
    raw[row] = 0;
    memcpy(raw.data() + row + 1, image.pixels.data() + (size_t)y * image.width, image.width);
  }

  uLongf compressed_size = compressBound(raw.size());
  std::vector<uint8_t> compressed(compressed_size);
  if (compress2(compressed.data(), &compressed_size, raw.data(), raw.size(), BOZ_PNG_COMPRESSION_LEVEL) != Z_OK) {
    return {};
  }
  compressed.resize(compressed_size);

  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  uint8_t ihdr[13] = {
      (uint8_t)(image.width >> 24), (uint8_t)(image.width >> 16), (uint8_t)(image.width >> 8), (uint8_t)image.width,
      (uint8_t)(image.height >> 24), (uint8_t)(image.height >> 16), (uint8_t)(image.height >> 8), (uint8_t)image.height,
      8, 3, 0, 0, 0,
  };
  append_png_chunk(png, "IHDR", ihdr, sizeof(ihdr));
  append_png_chunk(png, "PLTE", image.palette.data(), image.palette.size());
  append_png_chunk(png, "IDAT", compressed.data(), compressed.size());
  append_png_chunk(png, "IEND", nullptr, 0);
  return png;
}

static std::vector<uint8_t> make_template() {
  char xml[384];
  int length = snprintf(xml, sizeof(xml),
                        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n\n"
                        "<livearea style=\"a1\" format-ver=\"01.00\" content-rev=\"%d\">\n"
                        "\t<livearea-background>\n\t\t<image>bg0.png</image>\n\t</livearea-background>\n\n"
                        "\t<gate>\n\t\t<startup-image>startup.png</startup-image>\n\t</gate>\n"
                        "</livearea>\n",
                        BOZ_LIVEAREA_CONTENT_REVISION);
  if (length <= 0 || length >= (int)sizeof(xml)) {
    return {};
  }
  return std::vector<uint8_t>(xml, xml + length);
}

static bool make_staged_path(char path[320], const char *relative_path) {
  if (!relative_path) {
    return false;
  }
  int length = snprintf(path, 320, "%s%s", kContentsRoot, relative_path);
  return length >= 0 && length < 320;
}

static bool staged_template_is_current() {
  char path[320];
  if (!make_staged_path(path, "template.xml")) {
    return false;
  }

  FILE *fp = fopen(path, "rb");
  if (!fp) {
    return false;
  }

  std::array<char, BOZ_STAGED_TEMPLATE_MAX_SIZE> contents{};
  size_t size = fread(contents.data(), 1, contents.size() - 1, fp);
  bool read_ok = !ferror(fp) && feof(fp);
  fclose(fp);
  if (!read_ok) {
    return false;
  }

  std::string xml(contents.data(), size);
  size_t livearea_start = xml.find("<livearea");
  size_t tag_end = livearea_start == std::string::npos ? std::string::npos : xml.find('>', livearea_start);
  constexpr const char *revision_attribute = "content-rev=\"";
  size_t revision_start = livearea_start == std::string::npos ? std::string::npos : xml.find(revision_attribute, livearea_start);
  if (tag_end == std::string::npos || revision_start == std::string::npos || revision_start >= tag_end) {
    return false;
  }

  revision_start += strlen(revision_attribute);
  size_t cursor = revision_start;
  int64_t staged_revision = 0;
  while (cursor < tag_end && xml[cursor] >= '0' && xml[cursor] <= '9') {
    int digit = xml[cursor] - '0';
    if (staged_revision > (INT64_MAX - digit) / 10) {
      return false;
    }
    staged_revision = staged_revision * 10 + digit;
    cursor++;
  }
  if (cursor == revision_start || cursor >= tag_end || xml[cursor] != '"') {
    return false;
  }
  return staged_revision >= BOZ_LIVEAREA_CONTENT_REVISION;
}

static bool staged_png_is_valid(const char *relative_path, uint32_t width, uint32_t height) {
  char path[320];
  if (!make_staged_path(path, relative_path)) {
    return false;
  }

  FILE *fp = fopen(path, "rb");
  if (!fp) {
    return false;
  }

  std::array<uint8_t, 29> header{};
  std::array<uint8_t, 12> ending{};
  static constexpr uint8_t png_signature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  bool valid = fread(header.data(), 1, header.size(), fp) == header.size() && memcmp(header.data(), png_signature, sizeof(png_signature)) == 0 &&
               read_be32(header.data() + 8) == 13 && memcmp(header.data() + 12, "IHDR", 4) == 0 && read_be32(header.data() + 16) == width &&
               read_be32(header.data() + 20) == height && header[24] == 8 && header[25] == 3 && header[26] == 0 && header[27] == 0 && header[28] == 0 &&
               fseek(fp, -(long)ending.size(), SEEK_END) == 0 && fread(ending.data(), 1, ending.size(), fp) == ending.size() && read_be32(ending.data()) == 0 &&
               memcmp(ending.data() + 4, "IEND", 4) == 0;
  fclose(fp);
  return valid;
}

static bool staged_assets_are_current() {
  return staged_template_is_current() && staged_png_is_valid("bg0.png", 840, 500) && staged_png_is_valid("startup.png", 280, 158);
}

static bool write_atomic(const char *path, const uint8_t *data, size_t size) {
  char temporary[320];
  if (snprintf(temporary, sizeof(temporary), "%s.boz-tmp", path) >= (int)sizeof(temporary) || !file_mkpath(temporary, 0777)) {
    return false;
  }

  FILE *fp = fopen(temporary, "wb");
  bool ok = fp && fwrite(data, 1, size, fp) == size;
  if (fp && fclose(fp) != 0) {
    ok = false;
  }
  if (!ok) {
    remove(temporary);
    return false;
  }

  remove(path);
  if (rename(temporary, path) != 0) {
    remove(temporary);
    return false;
  }
  return true;
}

static bool stage_assets(const std::vector<GeneratedAsset> &assets) {
  char destination[320];
  for (const GeneratedAsset &asset : assets) {
    if (asset.data.empty() || snprintf(destination, sizeof(destination), "%s%s", kContentsRoot, asset.relative_path) >= (int)sizeof(destination) ||
        !write_atomic(destination, asset.data.data(), asset.data.size())) {
      return false;
    }
  }
  return true;
}

static bool queue_livearea_replacement() {
#ifdef __vita__
  bool module_was_loaded = sceSysmoduleIsLoaded(SCE_SYSMODULE_LIVEAREA) == SCE_SYSMODULE_LOADED;
  if (!module_was_loaded) {
    int load_result = sceSysmoduleLoadModule(SCE_SYSMODULE_LIVEAREA);
    if (load_result < 0) {
      return false;
    }
  }

  int background_result = sceLiveAreaEnableBgAppMode();
  if (background_result < 0) {
    if (!module_was_loaded) {
      sceSysmoduleUnloadModule(SCE_SYSMODULE_LIVEAREA);
    }
    return false;
  }

  int replace_result = sceLiveAreaReplaceAllForTitleAsync(kContentsPath, BOZ_TITLE_ID, nullptr);
  if (replace_result < 0) {
    if (!module_was_loaded) {
      sceSysmoduleUnloadModule(SCE_SYSMODULE_LIVEAREA);
    }
    return false;
  }

  // The asynchronous request may still use the module after this function returns.
#endif
  return true;
}

static bool generate_assets(std::vector<GeneratedAsset> *assets) {
  RgbImage title;
  if (!load_title_image(&title)) {
    return false;
  }

  IndexedImage indexed_background = quantize_image(resize_cover(title, 840, 500));
  IndexedImage indexed_startup = crop_indexed(indexed_background, 280, 139, 280, 158);

  assets->push_back({"bg0.png", encode_indexed_png(indexed_background)});
  assets->push_back({"startup.png", encode_indexed_png(indexed_startup)});
  assets->push_back({"template.xml", make_template()});
  return std::all_of(assets->begin(), assets->end(), [](const GeneratedAsset &asset) { return !asset.data.empty(); });
}

static void generate_livearea_if_needed() {
  if (installed_livearea_is_current()) {
    return;
  }
  if (staged_assets_are_current()) {
    if (!queue_livearea_replacement()) {
      return;
    }
    return;
  }
  if (!file_exists(kTitleGroupPath)) {
    return;
  }

  std::vector<GeneratedAsset> assets;
  if (!generate_assets(&assets)) {
    return;
  }
  if (!stage_assets(assets)) {
    return;
  }
  if (!queue_livearea_replacement()) {
    return;
  }
}

#ifdef __vita__
static int livearea_worker_entry(SceSize args, void *argp) {
  (void)args;
  (void)argp;
  generate_livearea_if_needed();
  sceKernelExitDeleteThread(0);
  return 0;
}
#endif

} // namespace

extern "C" void boz_livearea_generate_if_needed(void) {
#ifdef __vita__
  bool expected = false;
  if (!g_livearea_worker_started.compare_exchange_strong(expected, true)) {
    return;
  }

  SceUID thread = sceKernelCreateThread("boz_livearea", livearea_worker_entry, BOZ_LIVEAREA_WORKER_PRIORITY,
                                        BOZ_LIVEAREA_WORKER_STACK_SIZE, 0, 0, nullptr);
  if (thread < 0) {
    g_livearea_worker_started.store(false);
    return;
  }

  int start_result = sceKernelStartThread(thread, 0, nullptr);
  if (start_result < 0) {
    sceKernelDeleteThread(thread);
    g_livearea_worker_started.store(false);
    return;
  }
#else
  generate_livearea_if_needed();
#endif
}
