// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_DET_MATH_COEFFICIENTS_H
#define PROOF_GK_DET_MATH_COEFFICIENTS_H
#include "dd.h"

// The evaluator and the exact table check must use the same binary literals.
namespace Proof::GK::detail {
inline constexpr double pio2[] = {0x1.921fb54442d18p+0,0x1.1a62633145c07p-54,-0x1.f1976b7ed8fbcp-110};
inline constexpr DD sine[] = {
    {0x1.0000000000000p+0,0x0.0p+0,0x0.0p+0},
    {-0x1.5555555555555p-3,-0x1.5555555555555p-57,0x1.5555555555556p-111},
    {0x1.1111111111111p-7,0x1.1111111111111p-63,0x1.1111111111112p-119},
    {-0x1.a01a01a01a01ap-13,-0x1.a01a01a01a01ap-73,0x1.a01a01a01a01bp-133},
    {0x1.71de3a556c734p-19,-0x1.c154f8ddc6c00p-73,0x1.71de3a556c735p-127},
    {-0x1.ae64567f544e4p-26,0x1.c062e06d1f209p-80,0x1.c7880adcbc46fp-136},
    {0x1.6124613a86d09p-33,0x1.f28e0cc748ebep-87,0x1.7b2c4c8a840bdp-141},
    {-0x1.ae7f3e733b81fp-41,-0x1.1d8656b0ee8cbp-97,0x1.6e142a138f826p-157},
    {0x1.952c77030ad4ap-49,0x1.ac981465ddc6cp-103,0x1.588b72e53bc60p-165},
    {-0x1.2f49b46814157p-57,-0x1.2650f61dbdcb4p-112,0x1.69502917cbf3cp-166},
    {0x1.71b8ef6dcf572p-66,-0x1.d043ae40c4647p-120,0x1.486121e81d5ffp-176},
    {-0x1.761b41316381ap-75,0x1.3423c7d91404fp-130,0x1.e6135bfc1194bp-185},
    {0x1.3f3ccdd165fa9p-84,-0x1.58ddadf344487p-139,0x1.e8ed8001ad67fp-193},
    {-0x1.d1ab1c2dccea3p-94,-0x1.054d0c78aea14p-149,0x1.196bf16c33a57p-203},
    {0x1.259f98b4358adp-103,0x1.eaf8c39dd9bc5p-157,0x1.6e29990a26fb7p-211},
};
inline constexpr DD cosine[] = {
    {0x1.0000000000000p+0,0x0.0p+0,0x0.0p+0},
    {-0x1.0000000000000p-1,0x0.0p+0,0x0.0p+0},
    {0x1.5555555555555p-5,0x1.5555555555555p-59,0x1.5555555555556p-113},
    {-0x1.6c16c16c16c17p-10,0x1.f49f49f49f49fp-65,0x1.27d27d27d27d3p-119},
    {0x1.a01a01a01a01ap-16,0x1.a01a01a01a01ap-76,0x1.a01a01a01a01bp-136},
    {-0x1.27e4fb7789f5cp-22,-0x1.cbbc05b4fa99ap-76,0x1.c6d278883e8f6p-132},
    {0x1.1eed8eff8d898p-29,-0x1.2aec959e14c06p-83,0x1.2fb0073dd2d9fp-139},
    {-0x1.93974a8c07c9dp-37,-0x1.05d6f8a2efd1fp-92,0x1.3aa3346236a5ep-147},
    {0x1.ae7f3e733b81fp-45,0x1.1d8656b0ee8cbp-101,0x1.6e142a138f826p-161},
    {-0x1.6827863b97d97p-53,-0x1.eec01221a8b0bp-107,0x1.568798662118cp-161},
    {0x1.e542ba4020225p-62,0x1.ea72b4afe3c2fp-120,0x1.44020dfd65c8dp-174},
    {-0x1.0ce396db7f853p-70,0x1.aebcdbd20331cp-124,0x1.38a88578b4d76p-178},
    {0x1.f2cf01972f578p-80,-0x1.9ada5fcc1ab14p-135,0x1.440ce7fd610ddp-189},
    {-0x1.88e85fc6a4e5ap-89,0x1.71c37ebd16540p-143,0x1.494676265a365p-197},
    {0x1.0a18a2635085dp-98,0x1.b9e2e28e1aa54p-153,0x1.a8549a9d99587p-207},
};
} // namespace Proof::GK::detail
#endif
