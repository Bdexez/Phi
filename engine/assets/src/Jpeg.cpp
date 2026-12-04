// Baseline JPEG decoding (ITU T.81): Huffman-coded sequential DCT, 8-bit
// samples, grayscale or YCbCr (or Adobe RGB) with any sampling factors,
// interleaved or one scan per component, restart markers. Progressive and
// arithmetic-coded files are refused with a clear message.

#include <phi/assets/Image.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <string_view>

namespace phi::assets {
namespace {

constexpr std::array<u8, 64> kZigzag = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/// Codes up to this many bits are decoded with one table lookup.
constexpr u32 kFastBits = 9;

struct Huffman {
    // Canonical codes: for each length, the largest code and where its
    // values start.
    std::array<i32, 18> maxCode{};
    std::array<i32, 17> valueOffset{};
    std::array<u8, 256> values{};
    /// By the next kFastBits bits: (length << 8) | value for codes that
    /// short, 0 for longer ones.
    std::array<u16, 1u << kFastBits> fast{};
    bool defined = false;
};

struct Component {
    u8 id = 0;
    u32 h = 1;
    u32 v = 1;
    u32 quant = 0;
    u32 dcTable = 0;
    u32 acTable = 0;
    i32 dcPrediction = 0;
    u32 blocksPerLine = 0;  ///< In the padded plane.
    u32 blocksPerColumn = 0;
    std::vector<u8> plane;  ///< blocksPerLine * 8 wide.
};

/// Reads entropy-coded bits, skipping the 0x00 after each 0xFF and stopping
/// at markers. Keeps up to 64 bits ahead, so codes are looked up whole.
class BitReader {
public:
    BitReader(std::span<const u8> bytes, usize at) : bytes_(bytes), at_(at) {}

    /// The next `n` (1..16) bits, without consuming them; false once far
    /// past the data.
    [[nodiscard]] bool peek(u32 n, u32& value) {
        if (count_ < n) {
            fill();
            if (padding_ > kMaxPadding) {
                return false;
            }
        }
        value = static_cast<u32>(buffer_ >> (count_ - n)) & ((1u << n) - 1u);
        return true;
    }
    void skip(u32 n) { count_ -= n; }

    [[nodiscard]] std::optional<u32> bits(u32 n) {
        if (n == 0) {
            return 0u;
        }
        u32 value = 0;
        if (!peek(n, value)) {
            return std::nullopt;
        }
        skip(n);
        return value;
    }
    /// After a restart interval: drops leftover bits and expects RSTn.
    bool restart() {
        count_ = 0;
        buffer_ = 0;
        marker_ = false;
        padding_ = 0;
        while (at_ + 1 < bytes_.size() && bytes_[at_] == 0xFF && bytes_[at_ + 1] == 0xFF) {
            ++at_;  // fill bytes
        }
        if (at_ + 1 < bytes_.size() && bytes_[at_] == 0xFF && bytes_[at_ + 1] >= 0xD0 && bytes_[at_ + 1] <= 0xD7) {
            at_ += 2;
            return true;
        }
        return false;
    }
    /// Where parsing resumes after the scan: at its ending marker.
    [[nodiscard]] usize end() const {
        usize at = at_;
        while (at + 1 < bytes_.size() && !(bytes_[at] == 0xFF && bytes_[at + 1] != 0x00 &&
                                           !(bytes_[at + 1] >= 0xD0 && bytes_[at + 1] <= 0xD7))) {
            ++at;
        }
        return at;
    }

private:
    /// Bytes of 1 bits a decoder may make up past the data (the last code
    /// may end inside a byte) before calling the data truncated.
    static constexpr u32 kMaxPadding = 64 + 8;

    /// Tops the window up to at least 57 bits.
    void fill() {
        while (count_ <= 56) {
            u8 byte = 0xFF;
            if (marker_ || at_ >= bytes_.size()) {
                ++padding_;  // past the data (a marker): ones
            } else if (bytes_[at_] == 0xFF) {
                const u8 next = at_ + 1 < bytes_.size() ? bytes_[at_ + 1] : 0;
                if (next == 0x00) {
                    at_ += 2;
                } else {
                    marker_ = true;  // a marker: the data stops here
                    ++padding_;
                }
            } else {
                byte = bytes_[at_++];
            }
            buffer_ = (buffer_ << 8) | byte;
            count_ += 8;
        }
    }

    std::span<const u8> bytes_;
    usize at_;
    u64 buffer_ = 0;
    u32 count_ = 0;
    bool marker_ = false;
    u32 padding_ = 0;
};

std::optional<u32> decodeSymbol(BitReader& reader, const Huffman& table) {
    u32 ahead = 0;
    if (!reader.peek(kFastBits, ahead)) {
        return std::nullopt;
    }
    if (const u16 entry = table.fast[ahead]; entry != 0) {
        reader.skip(entry >> 8);
        return entry & 0xFFu;
    }
    // A longer code: compared length by length.
    u32 window = 0;
    if (!reader.peek(16, window)) {
        return std::nullopt;
    }
    for (u32 length = kFastBits + 1; length <= 16; ++length) {
        const auto code = static_cast<i32>(window >> (16 - length));
        if (code <= table.maxCode[length]) {
            const i32 index = table.valueOffset[length] + code;
            if (index < 0 || index >= 256) {
                return std::nullopt;
            }
            reader.skip(length);
            return table.values[static_cast<usize>(index)];
        }
    }
    return std::nullopt;
}

/// Rounds to the nearest byte value.
u8 toByte(f32 value) {
    return static_cast<u8>(std::clamp(value, 0.0f, 255.0f) + 0.5f);
}

/// The signed value of `size` extra bits (T.81 F.2.2.1 EXTEND).
i32 extend(u32 value, u32 size) {
    return size == 0 ? 0 : value < (1u << (size - 1)) ? static_cast<i32>(value) - static_cast<i32>((1u << size) - 1)
                                                        : static_cast<i32>(value);
}

/// cos((2x + 1) u pi / 16) * c(u), for the inverse DCT.
const std::array<f32, 64>& idctTable() {
    static const std::array<f32, 64> table = [] {
        std::array<f32, 64> t{};
        for (u32 x = 0; x < 8; ++x) {
            for (u32 u = 0; u < 8; ++u) {
                const f32 c = u == 0 ? std::numbers::sqrt2_v<f32> / 2.0f : 1.0f;
                t[x * 8 + u] = c * std::cos(static_cast<f32>((2 * x + 1) * u) * std::numbers::pi_v<f32> / 16.0f);
            }
        }
        return t;
    }();
    return table;
}

/// Inverse DCT of `coefficients` (natural order), level-shifted into `out`.
void inverseDct(const std::array<f32, 64>& coefficients, u8* out, usize stride) {
    const auto& table = idctTable();
    std::array<f32, 64> rows{};
    // Most rows of a compressed block are all zeros, and so are their
    // transforms: the columns only sum the rows up to the last non-zero one.
    u32 usedRows = 0;
    for (u32 y = 0; y < 8; ++y) {
        if (std::all_of(coefficients.begin() + y * 8, coefficients.begin() + y * 8 + 8, [](f32 c) { return c == 0.0f; })) {
            continue;
        }
        usedRows = y + 1;
        for (u32 x = 0; x < 8; ++x) {
            f32 sum = 0.0f;
            for (u32 u = 0; u < 8; ++u) {
                sum += table[x * 8 + u] * coefficients[y * 8 + u];
            }
            rows[y * 8 + x] = sum;
        }
    }
    for (u32 y = 0; y < 8; ++y) {
        std::array<f32, 8> sums{};
        for (u32 v = 0; v < usedRows; ++v) {
            const f32 weight = table[y * 8 + v];
            for (u32 x = 0; x < 8; ++x) {
                sums[x] += weight * rows[v * 8 + x];
            }
        }
        for (u32 x = 0; x < 8; ++x) {
            out[y * stride + x] = toByte(sums[x] / 4.0f + 128.0f);
        }
    }
}

struct Decoder {
    std::span<const u8> bytes;
    std::array<std::array<u16, 64>, 4> quant{};
    std::array<Huffman, 4> dc{};
    std::array<Huffman, 4> ac{};
    std::vector<Component> components;
    u32 width = 0;
    u32 height = 0;
    u32 hMax = 1;
    u32 vMax = 1;
    u32 mcusPerLine = 0;
    u32 mcusPerColumn = 0;
    u32 restartInterval = 0;
    bool frame = false;
    bool adobeRgb = false;

    Result<> decodeBlock(BitReader& reader, Component& component, u32 blockRow, u32 blockColumn) {
        const auto dcSize = decodeSymbol(reader, dc[component.dcTable]);
        if (!dcSize || *dcSize > 11) {
            return fail("jpeg: corrupt data (DC)");
        }
        const auto dcBits = reader.bits(*dcSize);
        if (!dcBits) {
            return fail("jpeg: truncated data");
        }
        component.dcPrediction += extend(*dcBits, *dcSize);
        const auto& table = quant[component.quant];
        std::array<f32, 64> block{};
        block[0] = static_cast<f32>(component.dcPrediction * table[0]);
        bool flat = true;  ///< Only a DC coefficient: one value for the whole block.
        for (u32 k = 1; k < 64;) {
            const auto symbol = decodeSymbol(reader, ac[component.acTable]);
            if (!symbol) {
                return fail("jpeg: corrupt data (AC)");
            }
            const u32 run = *symbol >> 4;
            const u32 size = *symbol & 15;
            if (size == 0) {
                if (run != 15) {
                    break;  // end of block
                }
                k += 16;
                continue;
            }
            k += run;
            if (k > 63) {
                return fail("jpeg: corrupt data (AC run)");
            }
            const auto acBits = reader.bits(size);
            if (!acBits) {
                return fail("jpeg: truncated data");
            }
            block[kZigzag[k]] = static_cast<f32>(extend(*acBits, size) * table[k]);
            flat = false;
            ++k;
        }
        const usize stride = static_cast<usize>(component.blocksPerLine) * 8;
        u8* out = component.plane.data() + static_cast<usize>(blockRow) * 8 * stride + blockColumn * 8;
        if (flat) {
            const u8 value = toByte(block[0] / 8.0f + 128.0f);
            for (u32 y = 0; y < 8; ++y) {
                std::fill_n(out + y * stride, 8, value);
            }
            return {};
        }
        inverseDct(block, out, stride);
        return {};
    }

    Result<usize> decodeScan(usize at, std::span<Component*> scan) {
        BitReader reader(bytes, at);
        for (Component* component : scan) {
            component->dcPrediction = 0;
        }
        // One component: its blocks in raster order, as far as the image
        // reaches. Several: MCUs, each with every component's blocks.
        const bool single = scan.size() == 1;
        u32 units = mcusPerLine * mcusPerColumn;
        u32 unitsPerLine = mcusPerLine;
        if (single) {
            const Component& only = *scan[0];
            unitsPerLine = (((width * only.h + hMax - 1) / hMax) + 7) / 8;
            units = unitsPerLine * ((((height * only.v + vMax - 1) / vMax) + 7) / 8);
        }
        for (u32 unit = 0; unit < units; ++unit) {
            if (restartInterval != 0 && unit != 0 && unit % restartInterval == 0) {
                if (!reader.restart()) {
                    return fail("jpeg: missing restart marker");
                }
                for (Component* component : scan) {
                    component->dcPrediction = 0;
                }
            }
            const u32 row = unit / unitsPerLine;
            const u32 column = unit % unitsPerLine;
            if (single) {
                if (const auto decoded = decodeBlock(reader, *scan[0], row, column); !decoded) {
                    return std::unexpected(decoded.error());
                }
                continue;
            }
            for (Component* component : scan) {
                for (u32 y = 0; y < component->v; ++y) {
                    for (u32 x = 0; x < component->h; ++x) {
                        if (const auto decoded =
                                decodeBlock(reader, *component, row * component->v + y, column * component->h + x);
                            !decoded) {
                            return std::unexpected(decoded.error());
                        }
                    }
                }
            }
        }
        return reader.end();
    }

    Result<> readFrame(std::span<const u8> segment) {
        if (frame) {
            return fail("jpeg: more than one frame");
        }
        if (segment.size() < 6 || segment[0] != 8) {
            return fail("jpeg: only 8-bit samples are supported");
        }
        height = static_cast<u32>(segment[1] << 8 | segment[2]);
        width = static_cast<u32>(segment[3] << 8 | segment[4]);
        const u32 count = segment[5];
        if (width == 0 || height == 0) {
            return fail("jpeg: image without a size (DNL is not supported)");
        }
        if (width > 16384 || height > 16384) {
            return fail("jpeg: {} x {} is too large", width, height);
        }
        if ((count != 1 && count != 3) || segment.size() < 6 + count * 3) {
            return fail("jpeg: {} components (only grayscale and color are supported)", count);
        }
        for (u32 i = 0; i < count; ++i) {
            const u8* entry = segment.data() + 6 + i * 3;
            Component component;
            component.id = entry[0];
            component.h = entry[1] >> 4;
            component.v = entry[1] & 15;
            component.quant = entry[2];
            if (component.h < 1 || component.h > 4 || component.v < 1 || component.v > 4 || component.quant > 3) {
                return fail("jpeg: bad component sampling");
            }
            hMax = std::max(hMax, component.h);
            vMax = std::max(vMax, component.v);
            components.push_back(component);
        }
        mcusPerLine = (width + 8 * hMax - 1) / (8 * hMax);
        mcusPerColumn = (height + 8 * vMax - 1) / (8 * vMax);
        // Every block takes at least two bits (a DC size and an end of
        // block): a header claiming more blocks than the file can hold is
        // damaged, and allocating for it could take gigabytes.
        u64 blocks = 0;
        for (const Component& component : components) {
            blocks += static_cast<u64>(mcusPerLine) * component.h * mcusPerColumn * component.v;
        }
        if (blocks * 2 > (static_cast<u64>(bytes.size()) + 64) * 8) {
            return fail("jpeg: {} x {} is more than the file's {} bytes can hold", width, height, bytes.size());
        }
        for (Component& component : components) {
            component.blocksPerLine = mcusPerLine * component.h;
            component.blocksPerColumn = mcusPerColumn * component.v;
            component.plane.assign(static_cast<usize>(component.blocksPerLine) * component.blocksPerColumn * 64, 128);
        }
        frame = true;
        return {};
    }

    Result<> readQuantization(std::span<const u8> segment) {
        usize at = 0;
        while (at < segment.size()) {
            const u32 precision = segment[at] >> 4;
            const u32 id = segment[at] & 15;
            const usize size = precision == 0 ? 64 : 128;
            if (id > 3 || precision > 1 || at + 1 + size > segment.size()) {
                return fail("jpeg: bad quantization table");
            }
            for (usize k = 0; k < 64; ++k) {
                quant[id][k] = precision == 0 ? segment[at + 1 + k]
                                              : static_cast<u16>(segment[at + 1 + k * 2] << 8 | segment[at + 2 + k * 2]);
            }
            at += 1 + size;
        }
        return {};
    }

    Result<> readHuffman(std::span<const u8> segment) {
        usize at = 0;
        while (at + 17 <= segment.size()) {
            const u32 kind = segment[at] >> 4;
            const u32 id = segment[at] & 15;
            if (kind > 1 || id > 3) {
                return fail("jpeg: bad Huffman table");
            }
            Huffman& table = kind == 0 ? dc[id] : ac[id];
            table = {};
            u32 total = 0;
            std::array<u32, 17> counts{};
            for (u32 length = 1; length <= 16; ++length) {
                counts[length] = segment[at + length];
                total += counts[length];
            }
            if (total > 256 || at + 17 + total > segment.size()) {
                return fail("jpeg: bad Huffman table");
            }
            std::copy_n(segment.begin() + static_cast<std::ptrdiff_t>(at + 17), total, table.values.begin());
            i32 code = 0;
            i32 index = 0;
            for (u32 length = 1; length <= 16; ++length) {
                table.valueOffset[length] = index - code;
                code += static_cast<i32>(counts[length]);
                index += static_cast<i32>(counts[length]);
                table.maxCode[length] = counts[length] > 0 ? code - 1 : -1;
                code <<= 1;
            }
            table.maxCode[17] = std::numeric_limits<i32>::max();
            // Every code of up to kFastBits bits fills the entries it prefixes.
            for (u32 length = 1; length <= kFastBits; ++length) {
                for (i32 c = table.maxCode[length] - static_cast<i32>(counts[length]) + 1; c <= table.maxCode[length];
                     ++c) {
                    const i32 valueIndex = table.valueOffset[length] + c;
                    if (c < 0 || c >= (1 << length) || valueIndex < 0 || valueIndex >= 256) {
                        continue;  // a malformed table: left to the slow path
                    }
                    const u32 first = static_cast<u32>(c) << (kFastBits - length);
                    const u32 entries = 1u << (kFastBits - length);
                    for (u32 e = 0; e < entries; ++e) {
                        table.fast[first + e] =
                            static_cast<u16>(length << 8 | table.values[static_cast<usize>(valueIndex)]);
                    }
                }
            }
            table.defined = true;
            at += 17 + total;
        }
        return {};
    }

    Result<usize> readScan(std::span<const u8> segment, usize dataStart) {
        if (!frame) {
            return fail("jpeg: scan before the frame header");
        }
        const u32 count = segment.empty() ? 0 : segment[0];
        if (count == 0 || count > 4 || segment.size() < 1 + count * 2 + 3) {
            return fail("jpeg: bad scan header");
        }
        std::vector<Component*> scan;
        for (u32 i = 0; i < count; ++i) {
            const u8 id = segment[1 + i * 2];
            const auto found = std::ranges::find(components, id, &Component::id);
            if (found == components.end()) {
                return fail("jpeg: scan of an unknown component");
            }
            found->dcTable = segment[2 + i * 2] >> 4;
            found->acTable = segment[2 + i * 2] & 15;
            if (found->dcTable > 3 || found->acTable > 3 || !dc[found->dcTable].defined ||
                !ac[found->acTable].defined) {
                return fail("jpeg: scan uses a missing Huffman table");
            }
            scan.push_back(&*found);
        }
        return decodeScan(dataStart, scan);
    }

    /// Where an upsampled pixel reads its component's plane: between two
    /// samples, at a weight.
    struct Tap {
        u32 first = 0;
        u32 second = 0;
        f32 weight = 0.0f;
    };

    /// For each of `count` image pixels along an axis, its two samples of a
    /// component `factor` / `maxFactor` as dense, bilinearly.
    [[nodiscard]] static std::vector<Tap> taps(u32 count, u32 factor, u32 maxFactor) {
        std::vector<Tap> result(count);
        const i32 limit = static_cast<i32>((count * factor + maxFactor - 1) / maxFactor) - 1;
        for (u32 i = 0; i < count; ++i) {
            const f32 at = (static_cast<f32>(i) + 0.5f) * static_cast<f32>(factor) / static_cast<f32>(maxFactor) - 0.5f;
            const i32 first = std::clamp(static_cast<i32>(std::floor(at)), 0, limit);
            result[i] = {static_cast<u32>(first), static_cast<u32>(std::min(first + 1, limit)),
                         std::clamp(at - static_cast<f32>(first), 0.0f, 1.0f)};
        }
        return result;
    }

    /// Row `y` of a component at the image's resolution, upsampled
    /// bilinearly, into `out` (width values).
    void sampleRow(const Component& component, const std::vector<Tap>& columns, const Tap& row, f32* out) const {
        const usize stride = static_cast<usize>(component.blocksPerLine) * 8;
        const u8* top = component.plane.data() + row.first * stride;
        if (columns.empty()) {  // full resolution
            for (u32 x = 0; x < width; ++x) {
                out[x] = top[x];
            }
            return;
        }
        const u8* bottom = component.plane.data() + row.second * stride;
        const auto mix = [](f32 a, f32 b, f32 t) { return a + (b - a) * t; };
        for (u32 x = 0; x < width; ++x) {
            const Tap& column = columns[x];
            out[x] = mix(mix(static_cast<f32>(top[column.first]), static_cast<f32>(top[column.second]), column.weight),
                         mix(static_cast<f32>(bottom[column.first]), static_cast<f32>(bottom[column.second]),
                             column.weight),
                         row.weight);
        }
    }

    [[nodiscard]] ImageData output() const {
        ImageData image;
        image.width = width;
        image.height = height;
        image.pixels.resize(static_cast<usize>(width) * height * 4);
        // The taps of each subsampled component, computed once.
        const usize count = components.size() == 1 ? 1 : 3;
        std::array<std::vector<Tap>, 3> columns;
        std::array<std::vector<Tap>, 3> rows;
        for (usize c = 0; c < count; ++c) {
            const Component& component = components[c];
            if (component.h != hMax || component.v != vMax) {
                columns[c] = taps(width, component.h, hMax);
                rows[c] = taps(height, component.v, vMax);
            }
        }
        std::vector<f32> values(static_cast<usize>(width) * count);
        for (u32 y = 0; y < height; ++y) {
            for (usize c = 0; c < count; ++c) {
                const Tap row = rows[c].empty() ? Tap{y, y, 0.0f} : rows[c][y];
                sampleRow(components[c], columns[c], row, values.data() + c * width);
            }
            u8* pixel = image.pixels.data() + static_cast<usize>(y) * width * 4;
            const f32* c0 = values.data();
            if (count == 1) {
                for (u32 x = 0; x < width; ++x, pixel += 4) {
                    pixel[0] = pixel[1] = pixel[2] = toByte(c0[x]);
                    pixel[3] = 255;
                }
                continue;
            }
            const f32* c1 = c0 + width;
            const f32* c2 = c1 + width;
            for (u32 x = 0; x < width; ++x, pixel += 4) {
                pixel[3] = 255;
                if (adobeRgb) {
                    pixel[0] = toByte(c0[x]);
                    pixel[1] = toByte(c1[x]);
                    pixel[2] = toByte(c2[x]);
                    continue;
                }
                const f32 cb = c1[x] - 128.0f;
                const f32 cr = c2[x] - 128.0f;
                pixel[0] = toByte(c0[x] + 1.402f * cr);
                pixel[1] = toByte(c0[x] - 0.344136f * cb - 0.714136f * cr);
                pixel[2] = toByte(c0[x] + 1.772f * cb);
            }
        }
        return image;
    }
};

}  // namespace

bool isJpeg(std::span<const u8> bytes) {
    return bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF;
}

Result<ImageData> decodeJpeg(std::span<const u8> bytes) {
    if (bytes.size() < 4 || bytes[0] != 0xFF || bytes[1] != 0xD8) {
        return fail("jpeg: not a JPEG file");
    }
    Decoder decoder;
    decoder.bytes = bytes;
    bool scanned = false;
    usize at = 2;
    while (at + 4 <= bytes.size()) {
        if (bytes[at] != 0xFF) {
            ++at;  // stray bytes between segments: some encoders leave them
            continue;
        }
        const u8 marker = bytes[at + 1];
        if (marker == 0xFF) {
            ++at;  // fill byte
            continue;
        }
        if (marker == 0xD9) {
            break;  // end of image
        }
        if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01) {
            at += 2;  // no length
            continue;
        }
        const usize length = static_cast<usize>(bytes[at + 2] << 8 | bytes[at + 3]);
        if (length < 2 || at + 2 + length > bytes.size()) {
            return fail("jpeg: truncated segment");
        }
        const std::span<const u8> segment = bytes.subspan(at + 4, length - 2);
        const usize next = at + 2 + length;
        Result<> handled{};
        switch (marker) {
            case 0xC0:  // baseline
            case 0xC1:  // extended sequential, Huffman
                handled = decoder.readFrame(segment);
                break;
            case 0xC2:
            case 0xC6:
            case 0xCA:
            case 0xCE:
                return fail("jpeg: progressive JPEG is not supported (save it as baseline)");
            case 0xC3:
            case 0xC5:
            case 0xC7:
            case 0xCB:
            case 0xCD:
            case 0xCF:
                return fail("jpeg: lossless or hierarchical JPEG is not supported");
            case 0xC9:
                return fail("jpeg: arithmetic-coded JPEG is not supported");
            case 0xC4:
                handled = decoder.readHuffman(segment);
                break;
            case 0xDB:
                handled = decoder.readQuantization(segment);
                break;
            case 0xDD:
                if (segment.size() < 2) {
                    return fail("jpeg: bad restart interval");
                }
                decoder.restartInterval = static_cast<u32>(segment[0] << 8 | segment[1]);
                break;
            case 0xEE:  // Adobe: transform 0 means the components are RGB
                if (segment.size() >= 12 && std::string_view(reinterpret_cast<const char*>(segment.data()), 5) == "Adobe") {
                    decoder.adobeRgb = segment[11] == 0;
                }
                break;
            case 0xDA: {
                auto end = decoder.readScan(segment, next);
                if (!end) {
                    return std::unexpected(end.error());
                }
                scanned = true;
                at = *end;
                continue;
            }
            default:
                break;  // APPn, COM, ...: nothing the image needs
        }
        if (!handled) {
            return std::unexpected(handled.error());
        }
        at = next;
    }
    if (!decoder.frame || !scanned) {
        return fail("jpeg: no image data");
    }
    return decoder.output();
}

Result<ImageData> decodeImage(std::span<const u8> bytes) {
    if (isJpeg(bytes)) {
        return decodeJpeg(bytes);
    }
    static constexpr std::array<u8, 8> kPngSignature = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (bytes.size() >= kPngSignature.size() && std::equal(kPngSignature.begin(), kPngSignature.end(), bytes.begin())) {
        return decodePng(bytes);
    }
    return fail("image: neither PNG nor JPEG");
}

}  // namespace phi::assets
