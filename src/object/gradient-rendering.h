// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * PROOF: the stops a gradient is drawn with on the screen and in its previews.
 *
 * Illustrator blends a CMYK document's gradients in CMYK and shows the blend through the
 * document's profile. Cairo, like a browser, blends what it is given in RGB: up to 31 levels from
 * Illustrator mid-ramp for two process stops (PROOF-ai-interchange.md, "Gradient stops of
 * different colour models"). So in a CMYK document the canvas draws a Classic gradient from
 * samples blended in CMYK, and a Perceptual one from its Oklab samples (gradient-perceptual.h).
 *
 * A stop's midpoint (proof:gradient-midpoint) bends the blend to the next one in both kinds.
 *
 * Drawing only. The stops in the document, and what the writers and PDF output take, stay as
 * they are: a PDF shading in a CMYK space blends in CMYK by itself.
 */
#ifndef PROOF_GRADIENT_RENDERING_H
#define PROOF_GRADIENT_RENDERING_H

#include <array>
#include <cstddef>
#include <optional>
#include <vector>

#include "sp-paint-server-data.h"
#include "spot-ink.h"

class SPDocument;
class SPGradient;
class SPStop;

namespace Inkscape::GradientRendering {

/// A snapshot of today's process-colour interpolation, with the current colour
/// transforms. The parameter is after spread, in [0,1]. This is a paint
/// (straight colour and stop alpha), not composited plates or an error bound.
class ReferenceField
{
public:
    enum class Status {
        Ok, UnsupportedGradient, MissingStops, StopLimit, InvalidStop, InvalidMidpoint,
        NamedInk, PerceptualInk, NonFinite, OutsideDomain, ConversionFailed
    };
    enum class Side { Left, Right };
    struct Sample {
        Status status;
        std::optional<Colors::Color> color;
    };
    struct Break {
        double offset;
        std::size_t first, last; ///< Inclusive indices in the effective SVG vector, including end caps.
        double midpoint; ///< Outgoing interval, from the last coincident stop.
    };

    static constexpr std::size_t MAX_STOPS = 32768; ///< Including implicit caps.
    static ReferenceField build(SPGradient const &gradient);
    static char const *reason(Status status);
    Status status() const { return _status; }
    std::vector<Break> const &breaks() const { return _breaks; }
    /// At a stack, Right gives the later colour and Left the incoming endpoint.
    Sample eval(double v, Side side = Side::Right) const;

private:
    explicit ReferenceField(Status status) : _status(status) {}
    Status _status;
    bool _perceptual = false;
    std::vector<Break> _breaks;
    std::vector<Colors::Color> _colors;
};

/// The gradient's stops as the screen and the gradient previews draw them. An ink beside process
/// colour overprints it, as Illustrator draws it (gradient-rendering.cpp, `ink_blend`).
SPGradientVector canvas_vector(SPGradient const *gradient);

/// The stops PDF output draws a gradient with, so that its page looks as the canvas does: a
/// Perceptual gradient's Oklab samples; an ink's tints, and an ink beside process colour
/// overprinted, in process colour; otherwise the stops themselves, a CMYK shading blending in CMYK
/// by itself. `midpoints` are then the ones between those stops, .5 between samples. A gradient
/// whose inks have plates prints its ink_ramp() instead.
SPGradientVector pdf_vector(SPGradient const *gradient, std::vector<double> *midpoints = nullptr);

/// What a new stop between two of a gradient's has to be for the gradient to look as it did: a
/// tint of their ink when both are in one, otherwise a colour; and the midpoints before and after it.
struct NewStop
{
    std::optional<SpotInk::Ink> ink;
    Colors::Color color;
    double before = .5, after = .5;
};
NewStop between(SPStop const *from, SPStop const *to, double offset);

/// Amounts of colorant: CMYK in a CMYK document, what each of R, G and B takes away from white in
/// an RGB one.
using Amounts = std::array<double, 4>;

/// What a gradient with inks prints: each ink's tint and the process colour at every stop, blended
/// in a straight line between them, or along the curve of the stop's midpoint.
struct InkRamp
{
    struct Stop
    {
        double offset;
        double opacity;
        std::vector<double> tints; ///< Of each of the inks.
        Amounts process;
        double midpoint = .5; ///< Between this stop and the next.

        Stop towards(Stop const &to, double u) const;
    };
    std::vector<SpotInk::Ink> inks; ///< Each once, at full strength.
    std::vector<Amounts> full;      ///< What each of them shows as.
    std::vector<Stop> stops;
    bool cmyk = false;

    std::array<bool, 4> process_used() const;
    bool one_ink() const; ///< Tints of one ink (or bare paper), and nothing else.
};

/// The ink ramp of a gradient, or nothing for one without inks, a Perceptual one (its colours are
/// blended as they show) or one with a stop whose colour can't be told.
std::optional<InkRamp> ink_ramp(SPGradient const *gradient);

/// In a CMYK document, the stops with samples between them blended in CMYK, every one a colour
/// of the document's CMYK (its profile's, or the working CMYK profile's when it has none). The
/// stops themselves keep their ink values: a CMYK stop its own numbers, others converted as the
/// document converts paint. In an RGB document, or when a stop can't be converted, the vector
/// as it is. `midpoints` are the ones between the stops, if there are any.
SPGradientVector cmyk_blend(SPDocument *document, SPGradientVector const &vector,
                            std::vector<double> const &midpoints = {});

/// A mesh's patches as the screen draws them. In a CMYK document a patch whose corners differ is
/// cut into smaller patches along its own parameters, the same surface exactly, each corner
/// coloured from the four blended in CMYK; Cairo then blends only within the small ones in RGB.
/// Otherwise, or when a corner can't be converted, the patches as they are.
SPGradientMesh canvas_mesh(SPDocument *document, SPGradientMesh const &mesh);

} // namespace Inkscape::GradientRendering

#endif
