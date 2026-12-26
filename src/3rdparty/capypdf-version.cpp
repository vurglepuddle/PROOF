// SPDX-License-Identifier: GPL-2.0-or-later
#include "capypdf-version.h"
#include <document.hpp>
#include <generator.hpp>
#include <utils.hpp>
#include <cstddef>
#include <cstdint>
#include <new>

namespace capypdf::internal {
namespace {

constexpr bool fits_rgb_prediction(std::uint32_t width, std::uint32_t height, std::size_t bytes)
{
    auto const pixels = std::uint64_t(width) * height;
    return width >= 2 && height && pixels <= (16u << 20) / 3 && bytes == pixels * 3;
}

// The last complete RGB triple below 16 MiB and the next one.
static_assert(fits_rgb_prediction(5'592'405, 1, 16'777'215));
static_assert(!fits_rgb_prediction(5'592'406, 1, 16'777'218));
static_assert(!fits_rgb_prediction(2, 1, 5));
static_assert(!fits_rgb_prediction(65'537, 65'536, 3 * 65'536)); // A 32-bit pixel count would wrap.

} // namespace

bool ImageObjectMetadata::try_rgb_prediction(std::span<const std::byte> samples,
                                             std::vector<std::byte> &compressed) const
{
    // The extra dictionary must also fit within the saving. Limit the
    // scratch plane and check the entire row layout before indexing it.
    constexpr std::size_t saving = 128;
    auto const *space = std::get_if<CapyPDF_Image_Colorspace>(&cs);
    if (!space || *space != CAPY_IMAGE_CS_RGB || depth != 8 || (decode && !decode->empty()) ||
        !fits_rgb_prediction(w, h, samples.size()) || compressed.size() <= saving) {
        return false;
    }
    try {
        // TIFF Predictor 2 leaves the first pixel of each row intact.
        // Differences are relative to the previous pixel's same channel.
        std::vector<std::byte> delta(samples.begin(), samples.end());
        auto const stride = std::size_t(w) * 3;
        for (std::size_t row = 0; row < samples.size(); row += stride) {
            for (std::size_t i = row + 3; i < row + stride; ++i) {
                auto const diff = std::to_integer<int>(samples[i]) - std::to_integer<int>(samples[i - 3]);
                delta[i] = std::byte(diff & 255);
            }
        }
        auto predicted = flate_compress(delta);
        if (!predicted || predicted->size() > compressed.size() - saving) return false;
        compressed = std::move(*predicted);
        return true;
    } catch (std::bad_alloc const &) {
        return false;
    } catch (ErrorCode) {
        return false; // CapyPDF can also be built with throwing compressors.
    }
}

} // namespace capypdf::internal

namespace capypdf::proof {
void set_press_intent(CapyPDF_Generator *generator, CapyPDF_IccColorSpaceId id, std::string_view description)
{
    auto label = internal::u8string::from_view(description);
    if (!label) throw capypdf::PdfException(capy_error_message((CapyPDF_EC)label.error()));
    static_cast<internal::PdfGen *>(generator)->set_press_intent(id, label.value());
}

void DocumentProperties::set_content_compression(bool enabled)
{
    static_cast<internal::DocumentProperties *>(_d.get())->compress_content_streams = enabled;
}

void DocumentProperties::set_rgb_prediction(bool enabled)
{
    static_cast<internal::DocumentProperties *>(_d.get())->predict_rgb_images = enabled;
}

bool set_pdf17(CapyPDF_DocumentProperties *properties)
{
    if (!properties) return false;
    auto *doc = static_cast<internal::DocumentProperties *>(properties);
    if (!std::holds_alternative<std::monostate>(doc->subtype)) return false;
    doc->pdf_version = internal::PdfVersion::v17;
    return true;
}

CapyPDF_SeparationId add_icc_separation(CapyPDF_Generator *generator, std::string_view name, CapyPDF_IccColorSpaceId icc,
                                        CapyPDF_FunctionId tint_transform)
{
    auto fail = [](internal::ErrorCode ec) { throw capypdf::PdfException(capy_error_message((CapyPDF_EC)ec)); };
    if (!generator) fail(internal::ErrorCode::ArgIsNull);
    auto ascii = internal::u8string::from_view(name);
    if (!ascii) fail(ascii.error());
    auto made = static_cast<internal::PdfGen *>(generator)->create_icc_separation(ascii.value(), icc, tint_transform);
    if (!made) fail(made.error());
    return made.value();
}

CapyPDF_IccColorSpaceId separation_space(CapyPDF_Generator *generator, CapyPDF_SeparationId plate)
{
    return static_cast<internal::PdfGen *>(generator)->separation_space(plate);
}

CapyPDF_IccColorSpaceId add_ink_space(CapyPDF_Generator *generator,
                                      std::vector<std::pair<std::string, CapyPDF_SeparationId>> const &inks,
                                      std::vector<std::string_view> const &process,
                                      std::optional<CapyPDF_IccColorSpaceId> alternate, CapyPDF_FunctionId tint_transform)
{
    auto fail = [](internal::ErrorCode ec) { throw capypdf::PdfException(capy_error_message((CapyPDF_EC)ec)); };
    std::vector<std::pair<internal::u8string, CapyPDF_SeparationId>> names;
    for (auto const &[name, plate] : inks) {
        auto text = internal::u8string::from_view(name);
        if (!text) fail(text.error());
        names.emplace_back(std::move(text.value()), plate);
    }
    auto made = static_cast<internal::PdfGen *>(generator)->create_ink_space(names, process, alternate, tint_transform);
    if (!made) fail(made.error());
    return made.value();
}
}
