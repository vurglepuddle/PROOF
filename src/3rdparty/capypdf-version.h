// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_CAPYPDF_VERSION_H
#define PROOF_CAPYPDF_VERSION_H

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <capypdf.hpp>

namespace capypdf::proof {
// Select the engine's PDF 1.7 mode for a document containing compatible features.
// Ordinary documents otherwise keep PDF 2.0; conformance modes cannot be overridden.
bool set_pdf17(CapyPDF_DocumentProperties *properties);
// Attach original ICC bytes to a raw builder; PdfDocument deduplicates by profile content.
void set_raster_profile(CapyPDF_RasterImageBuilder *builder, std::string_view profile);
std::string_view cmyk_picture_profile(CapyPDF_RasterImage *image, bool clear);
// Borrows decoded samples until the owning image is changed or destroyed.
std::string_view png8_samples(CapyPDF_RasterImage const *image, int width, int height, bool gray);
void set_shading_profile(CapyPDF_Shading *shading, CapyPDF_IccColorSpaceId profile);
void set_shading_tensors(CapyPDF_Shading *shading, std::vector<std::array<double, 8>> points);
void set_press_intent(CapyPDF_Generator *generator, CapyPDF_IccColorSpaceId id, std::string_view description);

class DocumentProperties : public capypdf::DocumentProperties
{
public:
    bool set_pdf17() { return proof::set_pdf17(_d.get()); }
    void set_content_compression(bool enabled);
    void set_rgb_prediction(bool enabled);
};

// A Separation for the ink `name` (UTF-8), its alternate the ICC-based space `icc` and its tint
// transform the calculator function `tint_transform`. The C API has device alternates only.
// Throws capypdf::PdfException as the C++ wrapper does.
CapyPDF_SeparationId add_icc_separation(CapyPDF_Generator *generator, std::string_view name, CapyPDF_IccColorSpaceId icc,
                                        CapyPDF_FunctionId tint_transform);

// Colour spaces for set_shading_profile() in place of a profile: a Separation's own, and a /DeviceN of
// inks, each with its Separation, and process plates ("/Cyan" ... "/Black"). `tint_transform` takes
// their amounts, in that order, to `alternate`'s CMYK (DeviceCMYK without one).
CapyPDF_IccColorSpaceId separation_space(CapyPDF_Generator *generator, CapyPDF_SeparationId plate);
CapyPDF_IccColorSpaceId add_ink_space(CapyPDF_Generator *generator,
                                      std::vector<std::pair<std::string, CapyPDF_SeparationId>> const &inks,
                                      std::vector<std::string_view> const &process,
                                      std::optional<CapyPDF_IccColorSpaceId> alternate, CapyPDF_FunctionId tint_transform);
}

#endif
