#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace skiaresize {

/**
 The EXIF metadata of an image, as the TIFF structure it is stored in: a
 header giving the byte order, then IFD0 (the main image), which points to
 the Exif IFD (with the Interoperability IFD inside it) and the GPS IFD, and
 to IFD1 (the thumbnail) as its next IFD.

 Only what a resized copy needs: the orientation of the original, and the
 metadata of the copy (see rewriteForCopy). Every entry is kept as it was
 read, its type, count and value bytes, so that tags this code knows nothing
 about (a MakerNote, a vendor's tags) come out unchanged; the offsets are the
 only thing written anew. The values stay in the byte order of the input,
 which the copy keeps for that reason.
 */
class Exif {
public:
  // TIFF field types (TIFF 6.0, section 2, and EXIF 2.3, section 4.6.2).
  static constexpr uint16_t kShort = 3;
  static constexpr uint16_t kLong = 4;
  static constexpr uint16_t kIfd = 13;

  // The tags this code reads or writes.
  static constexpr uint16_t kImageWidth = 0x0100;
  static constexpr uint16_t kImageLength = 0x0101;
  static constexpr uint16_t kOrientation = 0x0112;
  static constexpr uint16_t kJpegInterchangeFormat = 0x0201;
  static constexpr uint16_t kJpegInterchangeFormatLength = 0x0202;
  static constexpr uint16_t kExifIfdPointer = 0x8769;
  static constexpr uint16_t kGpsIfdPointer = 0x8825;
  static constexpr uint16_t kInteropIfdPointer = 0xA005;
  static constexpr uint16_t kPixelXDimension = 0xA002;
  static constexpr uint16_t kPixelYDimension = 0xA003;

  struct Entry {
    uint16_t tag = 0;
    uint16_t type = 0;
    uint32_t count = 0;
    // The value as stored, in the byte order of the TIFF: count values of
    // the type, or the 4 bytes of the value field for a type with no known
    // size.
    std::vector<uint8_t> value;
  };

  struct Ifd {
    // Without the pointers to other IFDs, which are written from the IFDs
    // themselves (see Tiff).
    std::vector<Entry> entries;
  };

  struct Tiff {
    bool bigEndian = true;
    Ifd ifd0;
    std::optional<Ifd> exif;
    std::optional<Ifd> gps;
    // Inside the Exif IFD: written only with it.
    std::optional<Ifd> interop;
    // The type each pointer was stored with (LONG, or IFD in newer files).
    uint16_t exifPointerType = kLong;
    uint16_t gpsPointerType = kLong;
    uint16_t interopPointerType = kLong;
  };

  /**
   Parses the TIFF structure of EXIF data (what follows "Exif\0\0" in a JPEG
   APP1 segment, a PNG eXIf chunk, a WebP EXIF chunk). nullopt when there is
   no IFD0 to read. Leniently otherwise: an entry whose value lies outside
   the data, or a sub-IFD that cannot be read, is left out rather than
   costing the rest. IFD1 is not read: a copy never keeps the thumbnail.
   */
  static std::optional<Tiff> parse(const uint8_t *data, size_t size) {
    if (data == nullptr || size < 8) {
      return std::nullopt;
    }
    Tiff tiff;
    if (data[0] == 'I' && data[1] == 'I') {
      tiff.bigEndian = false;
    } else if (data[0] == 'M' && data[1] == 'M') {
      tiff.bigEndian = true;
    } else {
      return std::nullopt;
    }
    Reader reader{data, size, tiff.bigEndian, kMaxValueCopies * size};
    if (reader.u16(2) != 42) {
      return std::nullopt;
    }
    std::vector<Entry> pointers;
    if (!readIfd(reader, reader.u32(4), tiff.ifd0, pointers)) {
      return std::nullopt;
    }
    for (const auto &pointer : pointers) {
      Ifd ifd;
      std::vector<Entry> nested;
      uint32_t offset = 0;
      if (!readPointer(reader, pointer, offset) ||
          !readIfd(reader, offset, ifd, nested)) {
        continue;
      }
      if (pointer.tag == kExifIfdPointer) {
        tiff.exifPointerType = pointer.type;
        // The Interoperability IFD is the only one the Exif IFD points to.
        for (const auto &inner : nested) {
          Ifd interop;
          std::vector<Entry> ignored;
          uint32_t interopOffset = 0;
          if (inner.tag == kInteropIfdPointer &&
              readPointer(reader, inner, interopOffset) &&
              readIfd(reader, interopOffset, interop, ignored)) {
            // Its own pointers, if any, are not EXIF's: kept as entries.
            appendAll(interop, ignored);
            tiff.interop = std::move(interop);
            tiff.interopPointerType = inner.type;
          } else if (inner.tag != kInteropIfdPointer) {
            ifd.entries.push_back(inner);
          }
        }
        tiff.exif = std::move(ifd);
      } else if (pointer.tag == kGpsIfdPointer) {
        appendAll(ifd, nested);
        tiff.gpsPointerType = pointer.type;
        tiff.gps = std::move(ifd);
      }
    }
    return tiff;
  }

  /**
   The Orientation of IFD0, 1 to 8; 1 when it is missing or out of range.
   */
  static int orientation(const Tiff &tiff) {
    const auto *entry = find(tiff.ifd0, kOrientation);
    if (entry == nullptr || entry->count < 1) {
      return 1;
    }
    uint32_t value = 0;
    if (entry->type == kShort && entry->value.size() >= 2) {
      value = read16(entry->value.data(), tiff.bigEndian);
    } else if (entry->type == kLong && entry->value.size() >= 4) {
      value = read32(entry->value.data(), tiff.bigEndian);
    } else {
      return 1;
    }
    return value >= 1 && value <= 8 ? static_cast<int>(value) : 1;
  }

  /**
   The EXIF of a copy of the image the metadata came from, `width` by
   `height` and upright, serialized as a TIFF. From the input's metadata
   when there is some: Orientation 1, PixelXDimension and PixelYDimension
   the size of the copy (added when missing), ImageWidth and ImageLength
   the size of the copy when present, and no thumbnail (IFD1, and the
   JPEGInterchangeFormat tags that locate it); everything else as it was.
   Without it, only PixelXDimension and PixelYDimension: nothing else is
   known of the copy, and its orientation is the default.
   */
  static std::vector<uint8_t> rewriteForCopy(const std::optional<Tiff> &input,
                                             uint32_t width, uint32_t height) {
    if (!input.has_value()) {
      Tiff tiff;
      tiff.exif = Ifd();
      tiff.exif->entries.push_back(makeLong(kPixelXDimension, width, true));
      tiff.exif->entries.push_back(makeLong(kPixelYDimension, height, true));
      return serialize(tiff);
    }
    Tiff tiff = *input;
    auto &ifd0 = tiff.ifd0.entries;
    ifd0.erase(std::remove_if(ifd0.begin(), ifd0.end(),
                              [](const Entry &entry) {
                                return entry.tag == kJpegInterchangeFormat ||
                                       entry.tag ==
                                           kJpegInterchangeFormatLength;
                              }),
               ifd0.end());
    put(tiff.ifd0, makeShort(kOrientation, 1, tiff.bigEndian));
    updateDimension(tiff.ifd0, kImageWidth, width, tiff.bigEndian, false);
    updateDimension(tiff.ifd0, kImageLength, height, tiff.bigEndian, false);
    if (!tiff.exif.has_value()) {
      tiff.exif = Ifd();
    }
    updateDimension(*tiff.exif, kPixelXDimension, width, tiff.bigEndian, true);
    updateDimension(*tiff.exif, kPixelYDimension, height, tiff.bigEndian,
                    true);
    return serialize(tiff);
  }

  /**
   Writes the TIFF: the header, then each IFD followed by the values that do
   not fit in its entries, IFD0 first and with no next IFD. Entries sorted
   by tag, as TIFF requires, and every IFD and value at an even offset.
   */
  static std::vector<uint8_t> serialize(const Tiff &tiff) {
    Writer writer{{}, tiff.bigEndian};
    auto &out = writer.out;
    out.push_back(tiff.bigEndian ? 'M' : 'I');
    out.push_back(tiff.bigEndian ? 'M' : 'I');
    writer.put16(42);
    writer.put32(8);

    std::vector<std::pair<uint16_t, uint16_t>> ifd0Pointers;
    if (tiff.exif.has_value()) {
      ifd0Pointers.emplace_back(kExifIfdPointer, tiff.exifPointerType);
    }
    if (tiff.gps.has_value()) {
      ifd0Pointers.emplace_back(kGpsIfdPointer, tiff.gpsPointerType);
    }
    auto ifd0Slots = writeIfd(writer, tiff.ifd0, ifd0Pointers);

    if (tiff.exif.has_value()) {
      std::vector<std::pair<uint16_t, uint16_t>> exifPointers;
      if (tiff.interop.has_value()) {
        exifPointers.emplace_back(kInteropIfdPointer, tiff.interopPointerType);
      }
      writer.patch32(slotOf(ifd0Slots, kExifIfdPointer), alignedSize(writer));
      auto exifSlots = writeIfd(writer, *tiff.exif, exifPointers);
      if (tiff.interop.has_value()) {
        writer.patch32(slotOf(exifSlots, kInteropIfdPointer),
                       alignedSize(writer));
        writeIfd(writer, *tiff.interop, {});
      }
    }
    if (tiff.gps.has_value()) {
      writer.patch32(slotOf(ifd0Slots, kGpsIfdPointer), alignedSize(writer));
      writeIfd(writer, *tiff.gps, {});
    }
    return std::move(writer.out);
  }

  static uint16_t read16(const uint8_t *bytes, bool bigEndian) {
    return bigEndian ? static_cast<uint16_t>((bytes[0] << 8) | bytes[1])
                     : static_cast<uint16_t>((bytes[1] << 8) | bytes[0]);
  }

  static uint32_t read32(const uint8_t *bytes, bool bigEndian) {
    return bigEndian ? (static_cast<uint32_t>(bytes[0]) << 24) |
                           (static_cast<uint32_t>(bytes[1]) << 16) |
                           (static_cast<uint32_t>(bytes[2]) << 8) | bytes[3]
                     : (static_cast<uint32_t>(bytes[3]) << 24) |
                           (static_cast<uint32_t>(bytes[2]) << 16) |
                           (static_cast<uint32_t>(bytes[1]) << 8) | bytes[0];
  }

  static const Entry *find(const Ifd &ifd, uint16_t tag) {
    for (const auto &entry : ifd.entries) {
      if (entry.tag == tag) {
        return &entry;
      }
    }
    return nullptr;
  }

private:
  // Entries may share a value, so the values can add up to more than the data.
  // A crafted file could point thousands of entries at the same large value;
  // this caps the total at a multiple of the data no real file comes near.
  static constexpr uint64_t kMaxValueCopies = 4;

  struct Reader {
    const uint8_t *data;
    size_t size;
    bool bigEndian;
    // How many more bytes of values may be copied out of the data.
    uint64_t budget;

    // Callers check the bounds first.
    uint16_t u16(size_t offset) const {
      return read16(data + offset, bigEndian);
    }
    uint32_t u32(size_t offset) const {
      return read32(data + offset, bigEndian);
    }
  };

  struct Writer {
    std::vector<uint8_t> out;
    bool bigEndian;

    void put16(uint16_t value) {
      if (bigEndian) {
        out.push_back(static_cast<uint8_t>(value >> 8));
        out.push_back(static_cast<uint8_t>(value));
      } else {
        out.push_back(static_cast<uint8_t>(value));
        out.push_back(static_cast<uint8_t>(value >> 8));
      }
    }

    void put32(uint32_t value) {
      out.resize(out.size() + 4);
      patch32(out.size() - 4, value);
    }

    void patch32(size_t at, uint32_t value) {
      for (int i = 0; i < 4; i++) {
        int shift = bigEndian ? 24 - 8 * i : 8 * i;
        out[at + i] = static_cast<uint8_t>(value >> shift);
      }
    }
  };

  // The size in bytes of one value of `type`; 0 for a type TIFF and EXIF do
  // not define.
  static uint32_t typeSize(uint16_t type) {
    switch (type) {
    case 1:  // BYTE
    case 2:  // ASCII
    case 6:  // SBYTE
    case 7:  // UNDEFINED
      return 1;
    case 3:  // SHORT
    case 8:  // SSHORT
      return 2;
    case 4:  // LONG
    case 9:  // SLONG
    case 11: // FLOAT
    case 13: // IFD
      return 4;
    case 5:  // RATIONAL
    case 10: // SRATIONAL
    case 12: // DOUBLE
      return 8;
    default:
      return 0;
    }
  }

  static bool isPointer(uint16_t tag) {
    return tag == kExifIfdPointer || tag == kGpsIfdPointer ||
           tag == kInteropIfdPointer;
  }

  // Reads the IFD at `offset` into `ifd`, its pointers to other IFDs into
  // `pointers`. False when the IFD itself lies outside the data; an entry
  // whose value does, that repeats a tag, or that exceeds the reader's budget
  // is left out.
  static bool readIfd(Reader &reader, uint32_t offset, Ifd &ifd,
                      std::vector<Entry> &pointers) {
    if (offset < 8 || static_cast<uint64_t>(offset) + 2 > reader.size) {
      return false;
    }
    uint16_t count = reader.u16(offset);
    uint64_t table = static_cast<uint64_t>(offset) + 2;
    if (table + 12ULL * count > reader.size) {
      return false;
    }
    for (uint16_t i = 0; i < count; i++) {
      size_t at = static_cast<size_t>(table + 12ULL * i);
      Entry entry;
      entry.tag = reader.u16(at);
      entry.type = reader.u16(at + 2);
      entry.count = reader.u32(at + 4);
      if (find(ifd, entry.tag) != nullptr ||
          std::any_of(pointers.begin(), pointers.end(),
                      [&](const Entry &e) { return e.tag == entry.tag; })) {
        continue;
      }
      uint64_t size = static_cast<uint64_t>(typeSize(entry.type)) * entry.count;
      const uint8_t *value = reader.data + at + 8;
      if (typeSize(entry.type) == 0) {
        // Unknown size: the value field is all there is to keep.
        size = 4;
      } else if (size > 4) {
        uint32_t valueOffset = reader.u32(at + 8);
        if (valueOffset + size > reader.size) {
          continue;
        }
        value = reader.data + valueOffset;
      }
      if (size > reader.budget) {
        continue;
      }
      reader.budget -= size;
      entry.value.assign(value, value + size);
      if (isPointer(entry.tag)) {
        pointers.push_back(std::move(entry));
      } else {
        ifd.entries.push_back(std::move(entry));
      }
    }
    return true;
  }

  static bool readPointer(const Reader &reader, const Entry &entry,
                          uint32_t &offset) {
    if ((entry.type != kLong && entry.type != kIfd) || entry.count != 1 ||
        entry.value.size() != 4) {
      return false;
    }
    offset = read32(entry.value.data(), reader.bigEndian);
    return true;
  }

  // Keeps pointers that lead nowhere this code follows as ordinary entries.
  static void appendAll(Ifd &ifd, const std::vector<Entry> &entries) {
    for (const auto &entry : entries) {
      ifd.entries.push_back(entry);
    }
  }

  static Entry makeShort(uint16_t tag, uint16_t value, bool bigEndian) {
    Entry entry{tag, kShort, 1, {}};
    entry.value = bigEndian ? std::vector<uint8_t>{static_cast<uint8_t>(
                                                       value >> 8),
                                                   static_cast<uint8_t>(value)}
                            : std::vector<uint8_t>{
                                  static_cast<uint8_t>(value),
                                  static_cast<uint8_t>(value >> 8)};
    return entry;
  }

  static Entry makeLong(uint16_t tag, uint32_t value, bool bigEndian) {
    Writer writer{{}, bigEndian};
    writer.put32(value);
    return Entry{tag, kLong, 1, std::move(writer.out)};
  }

  // Replaces the entry with the tag of `entry`, or adds it.
  static void put(Ifd &ifd, Entry entry) {
    for (auto &existing : ifd.entries) {
      if (existing.tag == entry.tag) {
        existing = std::move(entry);
        return;
      }
    }
    ifd.entries.push_back(std::move(entry));
  }

  // A dimension stays a SHORT when it was one and the new value fits; it is
  // a LONG otherwise, which every reader accepts for these tags.
  static void updateDimension(Ifd &ifd, uint16_t tag, uint32_t value,
                              bool bigEndian, bool addWhenMissing) {
    const auto *existing = find(ifd, tag);
    if (existing == nullptr && !addWhenMissing) {
      return;
    }
    if (existing != nullptr && existing->type == kShort && value <= 0xFFFF) {
      put(ifd, makeShort(tag, static_cast<uint16_t>(value), bigEndian));
    } else {
      put(ifd, makeLong(tag, value, bigEndian));
    }
  }

  static uint32_t alignedSize(Writer &writer) {
    if (writer.out.size() % 2 != 0) {
      writer.out.push_back(0);
    }
    return static_cast<uint32_t>(writer.out.size());
  }

  static size_t
  slotOf(const std::vector<std::pair<uint16_t, size_t>> &slots, uint16_t tag) {
    for (const auto &slot : slots) {
      if (slot.first == tag) {
        return slot.second;
      }
    }
    return 0;
  }

  // Writes `ifd` at the next even offset, with an entry for each of
  // `pointers` (tag and type) whose value is left for the caller to patch:
  // returns where each of those values is.
  static std::vector<std::pair<uint16_t, size_t>>
  writeIfd(Writer &writer, const Ifd &ifd,
           const std::vector<std::pair<uint16_t, uint16_t>> &pointers) {
    // Each entry, and whether it is one of `pointers`.
    std::vector<std::pair<const Entry *, bool>> entries;
    std::vector<Entry> pointerEntries;
    pointerEntries.reserve(pointers.size());
    for (const auto &pointer : pointers) {
      pointerEntries.push_back(
          Entry{pointer.first, pointer.second, 1, std::vector<uint8_t>(4, 0)});
    }
    for (const auto &entry : ifd.entries) {
      entries.emplace_back(&entry, false);
    }
    for (const auto &entry : pointerEntries) {
      entries.emplace_back(&entry, true);
    }
    std::stable_sort(entries.begin(), entries.end(),
                     [](const auto &a, const auto &b) {
                       return a.first->tag < b.first->tag;
                     });

    alignedSize(writer);
    writer.put16(static_cast<uint16_t>(entries.size()));
    std::vector<std::pair<uint16_t, size_t>> slots;
    std::vector<std::pair<const Entry *, size_t>> outOfLine;
    for (const auto &[entry, isPointerEntry] : entries) {
      writer.put16(entry->tag);
      writer.put16(entry->type);
      writer.put32(entry->count);
      size_t field = writer.out.size();
      if (entry->value.size() <= 4) {
        // Left-justified in the value field, as TIFF stores small values.
        writer.out.insert(writer.out.end(), entry->value.begin(),
                          entry->value.end());
        writer.out.resize(field + 4, 0);
      } else {
        writer.put32(0);
        outOfLine.emplace_back(entry, field);
      }
      if (isPointerEntry) {
        slots.emplace_back(entry->tag, field);
      }
    }
    // No next IFD: the thumbnail (IFD1) is not kept.
    writer.put32(0);
    for (const auto &[entry, field] : outOfLine) {
      writer.patch32(field, alignedSize(writer));
      writer.out.insert(writer.out.end(), entry->value.begin(),
                        entry->value.end());
    }
    return slots;
  }
};

} // namespace skiaresize
