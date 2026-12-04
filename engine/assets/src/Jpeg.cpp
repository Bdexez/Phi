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

struct Huffman {
    // Canonical codes: for each length, the largest code and where its
    // values start.
    std::array<i32, 18> maxCode{};
    std::array<i32, 17> valueOffset{};
    std::array<u8, 256> values{};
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
/// at markers.
class BitReader {
public:
    BitReader(std::span<const u8> bytes, usize at) : bytes_(bytes), at_(at) {}

    [[nodiscard]] std::optional<u32> bit() {
        if (count_ == 0 && !fill()) {
            return std::nullopt;
        }
        --count_;
        return (buffer_ >> count_) & 1u;
    }
    [[nodiscard]] std::optional<u32> bits(u32 n) {
        u32 value = 0;
        for (u32 i = 0; i < n; ++i) {
            const auto b = bit();
            if (!b) {
                return std::nullopt;
            }
            value = (value << 1) | *b;
        }
        return value;
    }
    /// After a restart interval: drops leftover bits and expects RSTn.
    bool restart() {
        count_ = 0;
        marker_ = false;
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
    bool fill() {
        if (marker_ || at_ >= bytes_.size()) {
            // Past the data (a marker): pad with ones, as a decoder must
            // when the last code ends inside a byte.
            if (padding_++ > 64) {
                return false;
            }
            buffer_ = 0xFF;
            count_ = 8;
            return true;
        }
        const u8 byte = bytes_[at_];
        if (byte == 0xFF) {
            const u8 next = at_ + 1 < bytes_.size() ? bytes_[at_ + 1] : 0;
            if (next == 0x00) {
                at_ += 2;
            } else {
                marker_ = true;  // a marker: the data stops here
                return fill();
            }
        } else {
            ++at_;
        }
        buffer_ = byte;
        count_ = 8;
        return true;
    }

    std::span<const u8> bytes_;
    usize at_;
    u32 buffer_ = 0;
    u32 count_ = 0;
    bool marker_ = false;
    u32 padding_ = 0;
};

std::optional<u32> decodeSymbol(BitReader& reader, const Huffman& table) {
    i32 code = 0;
    for (u32 length = 1; length <= 16; ++length) {
        const auto b = reader.bit();
        if (!b) {
            return std::nullopt;
        }
        code = (code << 1) | static_cast<i32>(*b);
        if (code <= table.maxCode[length]) {
            const i32 index = table.valueOffset[length] + code;
            if (index < 0 || index >= 256) {
                return std::nullopt;
            }
            return table.values[static_cast<usize>(index)];
        }
    }
    return std::nullopt;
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
    for (u32 y = 0; y < 8; ++y) {
        // Most rows of a compressed block are all zeros.
        if (std::all_of(coefficients.begin() + y * 8, coefficients.begin() + y * 8 + 8, [](f32 c) { return c == 0.0f; })) {
            continue;
        }
        for (u32 x = 0; x < 8; ++x) {
            f32 sum = 0.0f;
            for (u32 u = 0; u < 8; ++u) {
                sum += table[x * 8 + u] * coefficients[y * 8 + u];
            }
            rows[y * 8 + x] = sum;
        }
    }
    for (u32 x = 0; x < 8; ++x) {
        for (u32 y = 0; y < 8; ++y) {
            f32 sum = 0.0f;
            for (u32 v = 0; v < 8; ++v) {
                sum += table[y * 8 + v] * rows[v * 8 + x];
            }
            out[y * stride + x] = static_cast<u8>(std::clamp(std::lround(sum / 4.0f + 128.0f), 0L, 255L));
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
            const auto value = static_cast<u8>(std::clamp(std::lround(block[0] / 8.0f + 128.0f), 0L, 255L));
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

    /// The component's sample at image pixel (x, y), upsampled bilinearly.
    [[nodiscard]] f32 sample(const Component& component, u32 x, u32 y) const {
        const usize stride = static_cast<usize>(component.blocksPerLine) * 8;
        if (component.h == hMax && component.v == vMax) {
            return component.plane[y * stride + x];
        }
        const f32 sx = (static_cast<f32>(x) + 0.5f) * static_cast<f32>(component.h) / static_cast<f32>(hMax) - 0.5f;
        const f32 sy = (static_cast<f32>(y) + 0.5f) * static_cast<f32>(component.v) / static_cast<f32>(vMax) - 0.5f;
        const i32 limitX = static_cast<i32>((width * component.h + hMax - 1) / hMax) - 1;
        const i32 limitY = static_cast<i32>((height * component.v + vMax - 1) / vMax) - 1;
        const i32 x0 = std::clamp(static_cast<i32>(std::floor(sx)), 0, limitX);
        const i32 y0 = std::clamp(static_cast<i32>(std::floor(sy)), 0, limitY);
        const i32 x1 = std::min(x0 + 1, limitX);
        const i32 y1 = std::min(y0 + 1, limitY);
        const f32 fx = std::clamp(sx - static_cast<f32>(x0), 0.0f, 1.0f);
        const f32 fy = std::clamp(sy - static_cast<f32>(y0), 0.0f, 1.0f);
        const auto at = [&](i32 px, i32 py) {
            return static_cast<f32>(component.plane[static_cast<usize>(py) * stride + static_cast<usize>(px)]);
        };
        const auto mix = [](f32 a, f32 b, f32 t) { return a + (b - a) * t; };
        return mix(mix(at(x0, y0), at(x1, y0), fx), mix(at(x0, y1), at(x1, y1), fx), fy);
    }

    [[nodiscard]] ImageData output() const {
        ImageData image;
        image.width = width;
        image.height = height;
        image.pixels.resize(static_cast<usize>(width) * height * 4);
        const auto clamp8 = [](f32 value) { return static_cast<u8>(std::clamp(std::lround(value), 0L, 255L)); };
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                u8* pixel = image.pixels.data() + (static_cast<usize>(y) * width + x) * 4;
                pixel[3] = 255;
                if (components.size() == 1) {
                    pixel[0] = pixel[1] = pixel[2] = clamp8(sample(components[0], x, y));
                    continue;
                }
                const f32 c0 = sample(components[0], x, y);
                const f32 c1 = sample(components[1], x, y);
                const f32 c2 = sample(components[2], x, y);
                if (adobeRgb) {
                    pixel[0] = clamp8(c0);
                    pixel[1] = clamp8(c1);
                    pixel[2] = clamp8(c2);
                    continue;
                }
                const f32 cb = c1 - 128.0f;
                const f32 cr = c2 - 128.0f;
                pixel[0] = clamp8(c0 + 1.402f * cr);
                pixel[1] = clamp8(c0 - 0.344136f * cb - 0.714136f * cr);
                pixel[2] = clamp8(c0 + 1.772f * cb);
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
