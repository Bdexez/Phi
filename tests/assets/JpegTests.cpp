#include <phi/assets/Gltf.hpp>
#include <phi/assets/Image.hpp>

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

using namespace phi;

namespace {

#include "JpegVectors.inc"

struct Difference {
    int largest = 0;
    double mean = 0.0;
};

/// How far a decoded RGBA image is from libjpeg's RGB pixels.
Difference compare(const assets::ImageData& image, const std::vector<u8>& expected) {
    Difference difference;
    const usize pixels = static_cast<usize>(image.width) * image.height;
    EXPECT_EQ(expected.size(), pixels * 3);
    for (usize i = 0; i < pixels && i * 3 + 2 < expected.size(); ++i) {
        EXPECT_EQ(image.pixels[i * 4 + 3], 255);
        for (usize c = 0; c < 3; ++c) {
            const int d = std::abs(int(image.pixels[i * 4 + c]) - int(expected[i * 3 + c]));
            difference.largest = std::max(difference.largest, d);
            difference.mean += d;
        }
    }
    difference.mean /= static_cast<double>(pixels * 3);
    return difference;
}

}  // namespace

TEST(Jpeg, DecodesLikeLibjpeg) {
    struct Case {
        const char* name;
        const std::vector<u8>* file;
        const std::vector<u8>* pixels;
        u32 width;
        u32 height;
        int largest;  ///< libjpeg's integer IDCT and chroma upsampling round a little differently
    };
    const Case cases[] = {
        {"4:2:0", &kColor420, &kColor420Pixels, 24, 20, 3},
        {"4:2:2", &kColor422, &kColor422Pixels, 16, 8, 3},
        {"4:4:4, restart markers", &kColor444Restarts, &kColor444RestartsPixels, 17, 11, 2},
        {"grayscale", &kGray, &kGrayPixels, 13, 9, 1},
    };
    for (const Case& test : cases) {
        SCOPED_TRACE(test.name);
        EXPECT_TRUE(assets::isJpeg(*test.file));
        const auto image = assets::decodeJpeg(*test.file);
        ASSERT_TRUE(image.has_value()) << image.error().message;
        EXPECT_EQ(image->width, test.width);
        EXPECT_EQ(image->height, test.height);
        ASSERT_TRUE(image->valid());
        const Difference difference = compare(*image, *test.pixels);
        EXPECT_LE(difference.largest, test.largest);
        EXPECT_LT(difference.mean, 0.5);
    }
}

TEST(Jpeg, RefusesWhatItCannotDecodeSayingWhy) {
    const auto progressive = assets::decodeJpeg(kProgressive);
    ASSERT_FALSE(progressive.has_value());
    EXPECT_NE(progressive.error().message.find("progressive"), std::string::npos);

    EXPECT_FALSE(assets::decodeJpeg(std::vector<u8>{0x89, 'P', 'N', 'G'}).has_value());
    // Cut anywhere, it fails cleanly (or decodes what is there), never crashes.
    for (usize size = 0; size < kColor420.size(); size += 7) {
        (void)assets::decodeJpeg(std::span(kColor420).first(size));
    }
    // A header claiming a huge image the data cannot hold: refused before
    // anything that size is allocated.
    std::vector<u8> huge = kGray;
    for (usize i = 0; i + 8 < huge.size(); ++i) {
        if (huge[i] == 0xFF && huge[i + 1] == 0xC0) {
            huge[i + 5] = huge[i + 7] = 0x3F;  // 16 K lines of 16 K pixels
            huge[i + 6] = huge[i + 8] = 0xFF;
            break;
        }
    }
    const auto refused = assets::decodeJpeg(huge);
    ASSERT_FALSE(refused.has_value());
    EXPECT_NE(refused.error().message.find("can hold"), std::string::npos) << refused.error().message;

    // Damaged entropy-coded data: an error or an image, never a crash.
    std::vector<u8> damaged = kColor444Restarts;
    for (usize i = damaged.size() / 2; i < damaged.size() - 2; i += 3) {
        damaged[i] ^= 0x5A;
    }
    (void)assets::decodeJpeg(damaged);
}

TEST(Jpeg, DecodeImageTellsPngFromJpeg) {
    const auto jpeg = assets::decodeImage(kGray);
    ASSERT_TRUE(jpeg.has_value());
    EXPECT_EQ(jpeg->width, 13u);
    const auto png = assets::decodeImage(assets::encodePng(assets::makeSolidImage(3, 2, {1, 2, 3, 255})));
    ASSERT_TRUE(png.has_value());
    EXPECT_EQ(png->width, 3u);
    EXPECT_FALSE(assets::decodeImage(std::vector<u8>{1, 2, 3, 4, 5, 6, 7, 8, 9}).has_value());
}
