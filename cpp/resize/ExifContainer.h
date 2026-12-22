#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include "include/codec/SkEncodedImageFormat.h"

namespace skiaresize {

/**
 Where JPEG, PNG and WebP files keep their EXIF, and how a copy gets it: the
 format of a file from its first bytes, the TIFF structure of its EXIF (see
 Exif), and a file with EXIF added to what an encoder wrote. Only the
 chunks and segments are touched: the image data is copied as is.
 */
class ExifContainer {
public:
  struct Span {
    const uint8_t *data;
    size_t size;
  };

  /**
   The format of an encoded image, from its signature: JPEG, PNG or WebP,
   nullopt for anything else.
   */
  static std::optional<SkEncodedImageFormat> sniff(const uint8_t *data,
                                                   size_t size) {
    static const uint8_t kPng[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (size >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
      return SkEncodedImageFormat::kJPEG;
    }
    if (size >= sizeof(kPng) && memcmp(data, kPng, sizeof(kPng)) == 0) {
      return SkEncodedImageFormat::kPNG;
    }
    if (size >= 12 && memcmp(data, "RIFF", 4) == 0 &&
        memcmp(data + 8, "WEBP", 4) == 0) {
      return SkEncodedImageFormat::kWEBP;
    }
    return std::nullopt;
  }

  /**
   The TIFF structure of the EXIF of a file of `format`: the first APP1
   "Exif" segment of a JPEG, the eXIf chunk of a PNG, the EXIF chunk of a
   WebP. nullopt when there is none.
   */
  static std::optional<Span> findExif(SkEncodedImageFormat format,
                                      const uint8_t *data, size_t size) {
    switch (format) {
    case SkEncodedImageFormat::kJPEG:
      return findInJpeg(data, size);
    case SkEncodedImageFormat::kPNG:
      return findInPng(data, size);
    case SkEncodedImageFormat::kWEBP:
      return findInWebp(data, size);
    default:
      return std::nullopt;
    }
  }

  /**
   `encoded`, a file of `format` as an encoder wrote it, `width` by
   `height`, with `tiff` as its EXIF. nullopt when it cannot hold it: a
   file that is not what an encoder writes, or EXIF larger than a JPEG
   segment.
   */
  static std::optional<std::vector<uint8_t>>
  embedExif(SkEncodedImageFormat format, const uint8_t *encoded, size_t size,
            const std::vector<uint8_t> &tiff, uint32_t width,
            uint32_t height) {
    switch (format) {
    case SkEncodedImageFormat::kJPEG:
      return embedInJpeg(encoded, size, tiff);
    case SkEncodedImageFormat::kPNG:
      return embedInPng(encoded, size, tiff);
    case SkEncodedImageFormat::kWEBP:
      return embedInWebp(encoded, size, tiff, width, height);
    default:
      return std::nullopt;
    }
  }

  /** The CRC of PNG chunks (ISO 3309, as in the PNG specification). */
  static uint32_t crc32(const uint8_t *data, size_t size) {
    static const auto table = [] {
      std::array<uint32_t, 256> values{};
      for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) {
          c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        values[n] = c;
      }
      return values;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; i++) {
      crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
  }

private:
  // What precedes the TIFF structure in a JPEG APP1 segment. Some writers
  // put it in PNG and WebP chunks too, where it does not belong.
  static constexpr uint8_t kExifHeader[6] = {'E', 'x', 'i', 'f', 0, 0};
  // The largest length of a JPEG segment, which counts its own two bytes.
  static constexpr size_t kMaxJpegSegmentLength = 0xFFFF;

  static uint32_t be32(const uint8_t *p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
  }

  static uint32_t le32(const uint8_t *p) {
    return (static_cast<uint32_t>(p[3]) << 24) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[1]) << 8) | p[0];
  }

  static void putBe32(std::vector<uint8_t> &out, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
      out.push_back(static_cast<uint8_t>(value >> shift));
    }
  }

  static void putLe(std::vector<uint8_t> &out, uint32_t value, int bytes) {
    for (int i = 0; i < bytes; i++) {
      out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }
  }

  static Span withoutExifHeader(const uint8_t *data, size_t size) {
    if (size >= sizeof(kExifHeader) &&
        memcmp(data, kExifHeader, sizeof(kExifHeader)) == 0) {
      return {data + sizeof(kExifHeader), size - sizeof(kExifHeader)};
    }
    return {data, size};
  }

  // JPEG -----------------------------------------------------------------

  // The segments ahead of the image data: a marker (0xFF and a code, maybe
  // after 0xFF fill bytes), then for all but the standalone markers a
  // big-endian length that counts itself, then the payload.
  static std::optional<Span> findInJpeg(const uint8_t *data, size_t size) {
    size_t pos = 2;
    while (pos + 4 <= size) {
      if (data[pos] != 0xFF) {
        return std::nullopt;
      }
      uint8_t marker = data[pos + 1];
      if (marker == 0xFF) {
        pos++;
        continue;
      }
      if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
        pos += 2;
        continue;
      }
      // Start of scan, end of image: no metadata past these.
      if (marker == 0xDA || marker == 0xD9) {
        return std::nullopt;
      }
      size_t length = (static_cast<size_t>(data[pos + 2]) << 8) | data[pos + 3];
      if (length < 2 || pos + 2 + length > size) {
        return std::nullopt;
      }
      const uint8_t *payload = data + pos + 4;
      size_t payloadSize = length - 2;
      if (marker == 0xE1 && payloadSize >= sizeof(kExifHeader) &&
          memcmp(payload, kExifHeader, sizeof(kExifHeader)) == 0) {
        return Span{payload + sizeof(kExifHeader),
                    payloadSize - sizeof(kExifHeader)};
      }
      pos += 2 + length;
    }
    return std::nullopt;
  }

  // An APP1 segment right after the start of image, or after the JFIF APP0
  // segment when the encoder wrote one: JFIF wants its segment first.
  static std::optional<std::vector<uint8_t>>
  embedInJpeg(const uint8_t *data, size_t size,
              const std::vector<uint8_t> &tiff) {
    if (size < 4 || data[0] != 0xFF || data[1] != 0xD8 ||
        2 + sizeof(kExifHeader) + tiff.size() > kMaxJpegSegmentLength) {
      return std::nullopt;
    }
    size_t insertAt = 2;
    if (size >= 11 && data[2] == 0xFF && data[3] == 0xE0 &&
        memcmp(data + 6, "JFIF\0", 5) == 0) {
      size_t length = (static_cast<size_t>(data[4]) << 8) | data[5];
      if (length < 2 || 4 + length > size) {
        return std::nullopt;
      }
      insertAt = 4 + length;
    }
    size_t length = 2 + sizeof(kExifHeader) + tiff.size();
    std::vector<uint8_t> out;
    out.reserve(size + 2 + length);
    out.insert(out.end(), data, data + insertAt);
    out.push_back(0xFF);
    out.push_back(0xE1);
    out.push_back(static_cast<uint8_t>(length >> 8));
    out.push_back(static_cast<uint8_t>(length));
    out.insert(out.end(), kExifHeader, kExifHeader + sizeof(kExifHeader));
    out.insert(out.end(), tiff.begin(), tiff.end());
    out.insert(out.end(), data + insertAt, data + size);
    return out;
  }

  // PNG ------------------------------------------------------------------

  // After the signature, chunks: a big-endian length, a type, the data and
  // a CRC.
  static std::optional<Span> findInPng(const uint8_t *data, size_t size) {
    size_t pos = 8;
    while (pos + 12 <= size) {
      size_t length = be32(data + pos);
      if (length > size - pos - 12) {
        return std::nullopt;
      }
      const uint8_t *type = data + pos + 4;
      if (memcmp(type, "eXIf", 4) == 0) {
        return withoutExifHeader(data + pos + 8, length);
      }
      if (memcmp(type, "IEND", 4) == 0) {
        return std::nullopt;
      }
      pos += 12 + length;
    }
    return std::nullopt;
  }

  // An eXIf chunk before the first IDAT, where the PNG specification puts
  // it.
  static std::optional<std::vector<uint8_t>>
  embedInPng(const uint8_t *data, size_t size,
             const std::vector<uint8_t> &tiff) {
    if (tiff.size() > 0x7FFFFFFF) {
      return std::nullopt;
    }
    size_t pos = 8;
    while (pos + 12 <= size) {
      size_t length = be32(data + pos);
      if (length > size - pos - 12) {
        return std::nullopt;
      }
      if (memcmp(data + pos + 4, "IDAT", 4) == 0) {
        std::vector<uint8_t> out;
        out.reserve(size + 12 + tiff.size());
        out.insert(out.end(), data, data + pos);
        putBe32(out, static_cast<uint32_t>(tiff.size()));
        size_t typeAt = out.size();
        out.insert(out.end(), {'e', 'X', 'I', 'f'});
        out.insert(out.end(), tiff.begin(), tiff.end());
        putBe32(out, crc32(out.data() + typeAt, out.size() - typeAt));
        out.insert(out.end(), data + pos, data + size);
        return out;
      }
      pos += 12 + length;
    }
    return std::nullopt;
  }

  // WebP -----------------------------------------------------------------

  // After the RIFF header ("RIFF", the size of what follows, "WEBP"),
  // chunks: a FourCC, a little-endian size, the data and a padding byte
  // when the size is odd.
  static std::optional<Span> findInWebp(const uint8_t *data, size_t size) {
    size_t end = riffEnd(data, size);
    size_t pos = 12;
    while (pos + 8 <= end) {
      size_t chunkSize = le32(data + pos + 4);
      if (chunkSize > end - pos - 8) {
        return std::nullopt;
      }
      if (memcmp(data + pos, "EXIF", 4) == 0) {
        return withoutExifHeader(data + pos + 8, chunkSize);
      }
      pos += 8 + chunkSize + (chunkSize & 1);
    }
    return std::nullopt;
  }

  static size_t riffEnd(const uint8_t *data, size_t size) {
    if (size < 12) {
      return 0;
    }
    uint64_t declared = static_cast<uint64_t>(le32(data + 4)) + 8;
    return declared < size ? static_cast<size_t>(declared) : size;
  }

  // EXIF needs the extended format: a VP8X chunk first, whose flags say
  // what the file holds, and the EXIF chunk after the image data. A simple
  // file (a lone VP8 or VP8L chunk, what the encoder writes for an image
  // without alpha or ICC profile) gets the VP8X chunk; an extended one gets
  // the EXIF flag.
  static std::optional<std::vector<uint8_t>>
  embedInWebp(const uint8_t *data, size_t size,
              const std::vector<uint8_t> &tiff, uint32_t width,
              uint32_t height) {
    size_t end = riffEnd(data, size);
    if (end < 20 || tiff.size() > 0xFFFFFFF0u || width < 1 || height < 1 ||
        width > (1u << 24) || height > (1u << 24)) {
      return std::nullopt;
    }
    // Validate the chunks, and see whether there is alpha.
    bool alpha = false;
    size_t pos = 12;
    while (pos + 8 <= end) {
      size_t chunkSize = le32(data + pos + 4);
      if (chunkSize > end - pos - 8) {
        return std::nullopt;
      }
      if (memcmp(data + pos, "ALPH", 4) == 0) {
        alpha = true;
      } else if (memcmp(data + pos, "VP8L", 4) == 0 && chunkSize >= 5 &&
                 data[pos + 8] == 0x2F) {
        // The lossless header: a signature byte, then 14 bits of width - 1,
        // 14 of height - 1 and the bit that says whether alpha is used.
        alpha = alpha || ((le32(data + pos + 9) >> 28) & 1) != 0;
      }
      pos += 8 + chunkSize + (chunkSize & 1);
    }
    if (pos != end && pos != end + 1) {
      return std::nullopt;
    }

    std::vector<uint8_t> out;
    out.reserve(end + 18 + 8 + tiff.size() + 1);
    out.insert(out.end(), {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P'});
    const uint8_t *first = data + 12;
    if (memcmp(first, "VP8X", 4) == 0) {
      if (le32(first + 4) < 10) {
        return std::nullopt;
      }
      size_t flagsAt = out.size() + 8;
      out.insert(out.end(), first, data + end);
      out[flagsAt] |= kExifFlag;
    } else if (memcmp(first, "VP8 ", 4) == 0 ||
               memcmp(first, "VP8L", 4) == 0) {
      out.insert(out.end(), {'V', 'P', '8', 'X'});
      putLe(out, 10, 4);
      out.push_back(kExifFlag | (alpha ? kAlphaFlag : 0));
      putLe(out, 0, 3);
      putLe(out, width - 1, 3);
      putLe(out, height - 1, 3);
      out.insert(out.end(), first, data + end);
    } else {
      return std::nullopt;
    }
    // A last chunk whose padding byte the RIFF size left out.
    if (out.size() % 2 != 0) {
      out.push_back(0);
    }
    out.insert(out.end(), {'E', 'X', 'I', 'F'});
    putLe(out, static_cast<uint32_t>(tiff.size()), 4);
    out.insert(out.end(), tiff.begin(), tiff.end());
    if (tiff.size() % 2 != 0) {
      out.push_back(0);
    }
    uint32_t riffSize = static_cast<uint32_t>(out.size() - 8);
    for (int i = 0; i < 4; i++) {
      out[4 + i] = static_cast<uint8_t>(riffSize >> (8 * i));
    }
    return out;
  }

  static constexpr uint8_t kAlphaFlag = 0x10;
  static constexpr uint8_t kExifFlag = 0x08;
};

} // namespace skiaresize
