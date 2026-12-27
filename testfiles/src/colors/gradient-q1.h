// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_TEST_GRADIENT_Q1_H
#define INKSCAPE_TEST_GRADIENT_Q1_H

// An opt-in comparison on one bundled fixture and one version of LittleCMS.
// The stage data are borrowed from the actual TransformColor for this test.
// No candidate arithmetic is installed in the renderer or PDF exporter.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <locale>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <glibmm/checksum.h>
#include <lcms2_plugin.h>

#include "colors/cms/profile.h"
#include "colors/cms/transform-color.h"
#include "colors/color.h"
#include "colors/spaces/cms.h"
#include "object/gradient-perceptual.h"

namespace Inkscape::GradientQ1Probe {

using Rgb = std::array<double, 3>;
using Plates = std::array<double, 4>;
using Colors::CMS::TransformColor;

inline void require(bool ok, char const *message)
{
    if (!ok) throw std::runtime_error(message);
}

// Stable ordering of stage signatures, dimensions, flags and values. Keep
// little-endian and big-endian hosts comparable, including binary64 coefficients.
struct Digest {
    Glib::Checksum sum{Glib::Checksum::Type::SHA256};
    void word(std::uint64_t x)
    {
        auto const value = GUINT64_TO_BE(x);
        sum.update(reinterpret_cast<guchar const *>(&value), sizeof(value));
    }
    void number(double x) { word(std::bit_cast<std::uint64_t>(x)); }
};

struct Curve {
    cmsCurveSegment const *segment;
    cmsUInt16Number const *table;
    unsigned count;

    explicit Curve(cmsToneCurve const *curve, Digest &hash, std::ostream &log)
        : segment(cmsGetToneCurveSegment(0, curve))
        , table(cmsGetToneCurveEstimatedTable(curve))
        , count(cmsGetToneCurveEstimatedTableEntries(curve))
    {
        auto type = cmsGetToneCurveParametricType(curve);
        hash.word(type);
        if (segment) {
            require(!cmsIsToneCurveMultisegment(curve) && segment->Type == type &&
                    (type == 1 || type == 4 || type == 5), "unsupported parametric curve");
            for (int i = 0; i < (type == 1 ? 1 : type == 4 ? 5 : 7); ++i) hash.number(segment->Params[i]);
            log << " type" << type;
        } else {
            // In 2.19 a native tabulated 16-bit curve has no float
            // segments. Never substitute a sampled estimate for a formula.
            require(type == 0 && table && count >= 2 && count <= 65536, "unsupported table curve");
            hash.word(count);
            for (unsigned i = 0; i < count; ++i) hash.word(table[i]);
            log << " table" << count;
        }
    }

    double evaluate(double x) const
    {
        if (segment) {
            auto p = segment->Params;
            if (segment->Type == 1) return p[0] == 1 ? x : std::pow(std::max(x, 0.), p[0]);
            if (x < p[4]) return p[3] * x + (segment->Type == 5 ? p[6] : 0.);
            return std::pow(std::max(p[1] * x + p[2], 0.), p[0]) + (segment->Type == 5 ? p[5] : 0.);
        }
        auto const u = std::clamp(x, 0., 1.) * (count - 1);
        auto const i = std::min(static_cast<unsigned>(u), count - 2);
        return (table[i] + (u - i) * (table[i + 1] - table[i])) / 65535.;
    }
};

// B2A in the pinned fixture is a single 33 x 33 x 33, three-to-four LUT8.
// The pipeline expands the entries to 16 bits. Keep all fractional cell
// coordinates in binary64 instead of rounding inputs to 16-bit codes.
inline Plates clut(cmsUInt16Number const *table, Plates const &input, bool trilinear)
{
    constexpr unsigned stride[] = {33 * 33 * 4, 33 * 4, 4};
    unsigned base = 0;
    Rgb fraction{};
    for (unsigned i = 0; i < 3; ++i) {
        double u = std::clamp(input[i], 0., 1.) * 32;
        auto cell = std::min(static_cast<unsigned>(u), 31u);
        base += cell * stride[i];
        fraction[i] = u - cell;
    }
    Plates result{};
    auto add = [&](unsigned index, double weight) {
        for (unsigned c = 0; c < 4; ++c) result[c] += weight * (table[index + c] / 65535.);
    };
    if (trilinear) {
        for (unsigned corner = 0; corner < 8; ++corner) {
            unsigned index = base;
            double weight = 1;
            for (unsigned i = 0; i < 3; ++i) {
                bool high = corner & (1u << i);
                if (high) index += stride[i];
                weight *= high ? fraction[i] : 1 - fraction[i];
            }
            add(index, weight);
        }
    } else {
        std::array<unsigned, 3> order{0, 1, 2};
        std::sort(order.begin(), order.end(), [&](unsigned a, unsigned b) { return fraction[a] > fraction[b]; });
        double previous = 1;
        for (unsigned axis : order) {
            add(base, previous - fraction[axis]);
            previous = fraction[axis];
            base += stride[axis];
        }
        add(base, previous);
    }
    return result;
}

// CMS_LERP_FLAGS_TRILINEAR is a hint. Check the selected 16-bit function
// against both rules at asymmetric interior positions. These code-unit
// residuals diagnose the rule only. They do not set the Q1 ink budget.
inline bool interpolation(cmsInterpParams const &p, cmsUInt16Number const *table, std::ostream &log)
{
    require(p.Interpolation.Lerp16 && p.Table == table, "missing native CLUT interpolation");
    double error[2]{};
    for (unsigned i = 1; i <= 64; ++i) {
        cmsUInt16Number in[]{static_cast<cmsUInt16Number>(i * 1543u), static_cast<cmsUInt16Number>(i * 3779u),
                             static_cast<cmsUInt16Number>(i * 8467u)};
        cmsUInt16Number out[4]{};
        p.Interpolation.Lerp16(in, out, &p);
        for (unsigned rule : {0u, 1u}) {
            auto const value = clut(table, {in[0] / 65535., in[1] / 65535., in[2] / 65535., 0}, rule);
            for (unsigned c = 0; c < 4; ++c) {
                error[rule] = std::max(error[rule], std::abs(value[c] * 65535. - out[c]));
            }
        }
    }
    log << "hint=" << p.dwFlags << " 16-bit residuals tetra=" << error[0] << " tri=" << error[1] << " ";
    require(std::min(error[0], error[1]) <= 2 && std::max(error[0], error[1]) > 2,
            "could not distinguish the CLUT interpolation rules");
    return error[1] < error[0];
}

struct Stage {
    cmsStageSignature kind;
    std::vector<Curve> curves;
    _cmsStageMatrixData const *matrix = nullptr;
    cmsUInt16Number const *table = nullptr;
    bool trilinear = false;

    Stage(cmsStage const *stage, Digest &hash, std::ostream &log)
        : kind(cmsStageType(stage))
    {
        auto const inputs = cmsStageInputChannels(stage);
        auto const outputs = cmsStageOutputChannels(stage);
        hash.word(kind);
        hash.word(inputs);
        hash.word(outputs);
        log << "  " << inputs << "->" << outputs << " ";
        auto data = cmsStageData(stage);
        if (kind == cmsSigCurveSetElemType) {
            auto const *set = static_cast<_cmsStageToneCurvesData const *>(data);
            require(set && inputs == outputs && inputs == set->nCurves && inputs <= 4 && set->TheCurves,
                    "unsupported curve set");
            log << "curves";
            for (unsigned i = 0; i < inputs; ++i) {
                require(set->TheCurves[i], "missing curve");
                curves.emplace_back(set->TheCurves[i], hash, log);
            }
        } else if (kind == cmsSigMatrixElemType) {
            matrix = static_cast<_cmsStageMatrixData const *>(data);
            require(matrix && matrix->Double && inputs == 3 && outputs == 3, "unsupported matrix");
            for (unsigned i = 0; i < 9; ++i) hash.number(matrix->Double[i]);
            for (unsigned i = 0; i < 3; ++i) hash.number(matrix->Offset ? matrix->Offset[i] : 0.);
            log << "matrix";
        } else if (kind == cmsSigXYZ2LabElemType) {
            require(inputs == 3 && outputs == 3, "unsupported XYZ to Lab");
            log << "XYZ to Lab D50";
        } else if (kind == cmsSigCLutElemType) {
            auto const *lut = static_cast<_cmsStageCLutData const *>(data);
            require(inputs == 3 && outputs == 4 && lut && !lut->HasFloatValues && lut->Tab.T &&
                    lut->nEntries == 33 * 33 * 33 * 4 && lut->Params, "unsupported CLUT");
            auto const &p = *lut->Params;
            require(p.nInputs == 3 && p.nOutputs == 4 && p.nSamples[0] == 33 &&
                    p.nSamples[1] == 33 && p.nSamples[2] == 33 && p.opta[0] == 4 &&
                    p.opta[1] == 132 && p.opta[2] == 4356 && !(p.dwFlags & ~CMS_LERP_FLAGS_TRILINEAR),
                    "unsupported grid or interpolation flags");
            table = lut->Tab.T;
            trilinear = interpolation(p, table, log);
            hash.word(p.dwFlags);
            hash.word(trilinear);
            hash.word(lut->nEntries);
            for (unsigned i = 0; i < lut->nEntries; ++i) hash.word(table[i]);
            log << "33^3 CLUT " << (trilinear ? "trilinear" : "tetrahedral");
        } else if (kind == cmsSigIdentityElemType && inputs == outputs) {
            log << "identity";
        } else {
            throw std::runtime_error("unsupported stage signature " + std::to_string(kind));
        }
        log << '\n';
    }

    Plates evaluate(Plates values) const
    {
        for (unsigned i = 0; i < curves.size(); ++i) values[i] = curves[i].evaluate(values[i]);
        if (table) return clut(table, values, trilinear);
        if (matrix) {
            Plates result{};
            for (unsigned i = 0; i < 3; ++i) {
                result[i] = matrix->Offset ? matrix->Offset[i] : 0.;
                for (unsigned j = 0; j < 3; ++j) result[i] += matrix->Double[3 * i + j] * values[j];
            }
            return result;
        }
        if (kind == cmsSigXYZ2LabElemType) {
            // XYZ PCS u1Fixed15, Lab PCS L*/100 and (a*,b* + 128)/255.
            auto f = [](double v) {
                return v > 216. / 24389. ? std::cbrt(v) : (24389. / 27. * v + 16.) / 116.;
            };
            constexpr double scale = 65535. / 32768.;
            double x = f(values[0] * scale / cmsD50X);
            double y = f(values[1] * scale / cmsD50Y);
            double z = f(values[2] * scale / cmsD50Z);
            return {(116 * y - 16) / 100, (500 * (x - y) + 128) / 255, (200 * (y - z) + 128) / 255, 0};
        }
        return values;
    }
};

struct Observations {
    struct Peak {
        double difference = -1;
        double before, after, position;
        Rgb input;
    };
    std::array<Peak, 4> peaks{};
    unsigned count = 0;

    void add(Rgb rgb, Plates before, Plates after, double position)
    {
        ++count;
        for (unsigned c = 0; c < 4; ++c) {
            double difference = std::abs(before[c] - after[c]);
            require(std::isfinite(difference), "non-finite separation");
            if (difference > peaks[c].difference) peaks[c] = {difference, before[c], after[c], position, rgb};
        }
    }

    void report(std::ostream &out, char const *set) const
    {
        out << set << " n=" << count << '\n';
        for (unsigned c = 0; c < 4; ++c) {
            auto const &p = peaks[c];
            auto compare = [&](double budget) {
                return p.difference < budget / 4 ? "below" : p.difference > budget / 4 ? "above" : "at";
            };
            out << "  " << "CMYK"[c] << " max_abs=" << p.difference << " before=" << p.before
                << " after=" << p.after << " rgb=" << p.input[0] << ',' << p.input[1] << ',' << p.input[2];
            if (p.position >= 0) out << " w=" << p.position;
            out << " normal=" << compare(5e-4) << " strict=" << compare(1e-4) << '\n';
        }
    }
};

inline void measure(std::string const &filename)
{
    using namespace Colors;
    auto press = CMS::Profile::create_from_uri(filename);
    require(press && press->getColorSpace() == cmsSigCmykData, "missing bundled press profile");
    auto const sha = [](auto const &bytes) {
        return Glib::Checksum::compute_checksum(Glib::Checksum::Type::SHA256, bytes.data(), bytes.size());
    };
    auto const press_hash = sha(press->dumpData());
    require(press_hash == "8472fa1493a024b800b67dee9424835ec0c41ab79490200ae8ec4a689fd1b9a9",
            "the bundled CMYK fixture has changed");
    auto cmyk = std::make_shared<Space::CMS>(press);
    cmyk->setIntent(RenderingIntent::RELATIVE_COLORIMETRIC);
    Color black(cmyk, {0, 0, 0, 1}), cyan(cmyk, {1, 0, 0, 0});
    auto clamp_rgb = [](std::optional<Color> color) {
        require(color && color->size() == 3, "RGB conversion failed");
        for (unsigned c = 0; c < 3; ++c) color->set(c, std::clamp((*color)[c], 0., 1.));
        return *color;
    };
    auto a = clamp_rgb(black.converted(Space::Type::RGB));
    auto b = clamp_rgb(cyan.converted(Space::Type::RGB));
    auto rgb = a.getSpace();
    auto intent = rgb->getBestIntent(cmyk);
    require(intent == RenderingIntent::RELATIVE_COLORIMETRIC && cmyk->getBestIntent(rgb) == intent,
            "unexpected effective intent");
    TransformColor transform(rgb->getProfile(), press, intent);
    require(transform.isValid() && transform._format_in == (FLOAT_SH(1) | CHANNELS_SH(3)) &&
            transform._format_out == (FLOAT_SH(1) | CHANNELS_SH(4)), "expected normalized RGB and CMYK doubles");
    auto pipeline = cmsGetTransformPipeline(transform.getHandle());
    require(pipeline && cmsPipelineInputChannels(pipeline) == 3 && cmsPipelineOutputChannels(pipeline) == 4,
            "expected an inspectable RGB to CMYK pipeline");

    std::ostringstream log;
    log.imbue(std::locale::classic());
    log << std::setprecision(17)
        << "Q1 RGB->CMYK candidate v1, LCMS=" << cmsGetEncodedCMMversion()
        << " intent=" << transform.lcms_intent(intent) << " flags=" << transform.lcms_bpc(intent)
        << " (relative colorimetric with BPC, optimization enabled)\n"
        << "sRGB serialized SHA-256=" << sha(rgb->getProfile()->dumpData()) << " (includes creation time)\n"
        << "bundled press SHA-256=" << press_hash << '\n';
    Digest hash;
    hash.sum.update("PROOF-Q1-RGB-CMYK-v1");
    std::vector<Stage> stages;
    for (auto stage = cmsPipelineGetPtrToFirstStage(pipeline); stage; stage = cmsStageNext(stage)) {
        stages.emplace_back(stage, hash, log);
    }
    require(stages.size() == cmsPipelineStageCount(pipeline) &&
            std::count_if(stages.begin(), stages.end(), [](auto const &s) { return s.table; }) == 1,
            "expected one recognized 33-cube separation table");
    log << "optimized stage data SHA-256=" << hash.sum.get_string() << '\n'
        << "Ink fractions. Before = production TransformColor. After = binary64 evaluation of these stages.\n"
        << "Example B keeps today's endpoint lifts and OKLab path. Only final RGB->CMYK changes.\n"
        << "Sampled evidence only. No uniform bound, visibility judgment, adoption or print certification.\n"
        << "Normal epsilon_a/4=0.000125, strict epsilon_a/4=0.000025.\n";

    Observations grid, path, knots;
    auto sample = [&](Observations &set, Rgb input, double w, bool checkpoint) {
        Plates before{}, after{input[0], input[1], input[2], 0};
        require(transform.do_transform(input, before), "current transform failed");
        for (auto const &stage : stages) {
            after = stage.evaluate(after);
            for (double value : after) require(std::isfinite(value), "non-finite candidate stage");
        }
        if (checkpoint) {
            auto existing = PerceptualGradient::interpolate(black, cyan, PerceptualGradient::blend_at(.35, w));
            require(existing && existing->size() == 4, "missing existing Perceptual result");
            log << "w=" << w << " CMYK before";
            for (unsigned c = 0; c < 4; ++c) {
                require(before[c] == (*existing)[c], "isolated path differs from current CMYK interpolation");
                log << ' ' << before[c];
            }
            log << " after";
            for (double value : after) log << ' ' << value;
            log << '\n';
        }
        set.add(input, before, after, w);
    };
    for (unsigned r = 0; r <= 32; ++r) {
        for (unsigned g = 0; g <= 32; ++g) {
            for (unsigned b = 0; b <= 32; ++b) sample(grid, {r / 32., g / 32., b / 32.}, -1, false);
        }
    }
    auto position = [&](Observations &set, double w, bool checkpoint = false) {
        double t = PerceptualGradient::blend_at(.35, w);
        auto color = clamp_rgb(PerceptualGradient::interpolate(a, b, t));
        sample(set, {color[0], color[1], color[2]}, w, checkpoint);
    };
    for (unsigned i = 0; i <= 10000; ++i) {
        position(path, i / 10000., i == 0 || i == 3500 || i == 5000 || i == 10000);
    }
    // Today's two-stop rendering vector has 128 intervals. Probe each knot
    // and its binary64 neighbors inside [0,1], including the two end caps.
    for (unsigned k = 0; k <= 128; ++k) {
        auto const w = k / 128.;
        if (k) position(knots, std::nextafter(w, 0.));
        position(knots, w);
        if (k < 128) position(knots, std::nextafter(w, 1.));
    }
    require(grid.count == 35937 && path.count == 10001 && knots.count == 385, "incomplete sample sets");
    grid.report(log, "sRGB grid");
    path.report(log, "Example B 900 mm, K->C, Perceptual midpoint 0.35");
    knots.report(log, "Current knots and adjacent positions");
    std::cout << log.str();
}

} // namespace Inkscape::GradientQ1Probe

#endif
