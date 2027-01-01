// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Unit tests for parsing user entered mathamatic strings
 *
 * Copyright (C) 2025 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include <glib.h>
#include <gtest/gtest.h>

#include "test-utils.h"

#include "util/units.h"
#include "util/expression-evaluator.h"

using Inkscape::Util::UnitTable;
using Inkscape::Util::ExpressionEvaluator;

namespace {

struct in : traced_data
{
    const std::string expr;
    const double value;
    const std::string unit = "mm";
    const int dimension = 1;
};

class evaluateString : public testing::TestWithParam<in>
{
};

void PrintTo(const in &obj, std::ostream *oo)
{
    *oo << "'" << obj.expr << "'" ;
}

  
TEST_P(evaluateString, testResult)
{
    in test = GetParam();
    auto scope = test.enable_scope();
    auto unit = UnitTable::get().getUnit(test.unit);
    auto res = ExpressionEvaluator(test.expr.c_str(), unit).evaluate();
    EXPECT_TRUE(IsNear(res.value, test.value)) << "'" << test.expr << "': " << test.value << " != " << res.value;
    //EXPECT_EQ(res.dimension, test.dimension); // FIXME: This is often a negative number (except it cant be)
}

TEST(FieldExpression, LengthsAndFractionsUseTheDisplayedUnit)
{
    auto const pt = UnitTable::get().getUnit("pt");
    auto check = [&](char const *input, double expected) {
        SCOPED_TRACE(input);
        auto const result = ExpressionEvaluator::evaluateInput(input, *pt);
        ASSERT_TRUE(result);
        EXPECT_NEAR(*result, expected, 1e-9);
    };
    check("0", 0);
    check("12 / 2", 6);
    check("20mm + 3pt", 20 * 72 / 25.4 + 3);
    check("7 + 2.5", 9.5);
    check("3in / 4", 54);
    check("1/8 in", 9);
    check("-1/8 in", -9);
    check("+1/8 in", 9);
    check("(1/8 in) * 2", 18);
    check("3mm + 1/8in", 3 * 72 / 25.4 + 9);
    check("1/8e2", 1.0 / 800);
    check("1 / 8 IN + 1 pt", 10);
    check("(1/8) in", 9);
    check(" 2 * (3mm + 1) ", 2 * (3 * 72 / 25.4 + 1));
    check("2pc - 4px", 21);
    check("1cm + 5MM", 15 * 72 / 25.4);
    auto const ppi = Inkscape::Util::Unit::create("ppi");
    EXPECT_EQ(ExpressionEvaluator::evaluateInput("150 ppi * 2", *ppi), 300);
    EXPECT_EQ(ExpressionEvaluator::evaluateInput("600 / 2", *ppi), 300);
    for (auto bad : {"12pt", "2ppi * 3ppi", "300ppi/2ppi", "1e-999", "\f\v"}) {
        EXPECT_FALSE(ExpressionEvaluator::evaluateInput(bad, *ppi)) << bad;
    }
    auto const percent = Inkscape::Util::Unit::create("%");
    EXPECT_EQ(ExpressionEvaluator::evaluateInput("100% / 2 + 5", *percent), 55);
    EXPECT_FALSE(ExpressionEvaluator::evaluateInput("(5%)%", *percent));
}

TEST(FieldExpression, ExistingControlsKeepRatiosAndScalarPowers)
{
    auto const pt = UnitTable::get().getUnit("pt");
    auto read = [pt](char const *input) {
        return ExpressionEvaluator::evaluateInput(input, *pt, ExpressionEvaluator::Syntax::Extended);
    };
    EXPECT_EQ(read("2^4"), 16);
    EXPECT_EQ(read("0^2"), 0);
    EXPECT_EQ(read("1:50"), .02);
    EXPECT_EQ(read("8pt : 2"), 4);
    EXPECT_EQ(read("2 pt * 2^3"), 16);
    for (auto bad : {"6*", "6/", "2:", "3:0", "2^", "2^3mm", "3pt^2", "(-1)^0.5",
                     "2^-2000", "1 / (2^2000)", "1 / (0^-1)"}) {
        EXPECT_FALSE(read(bad)) << bad;
    }
}

TEST(FieldExpression, UnfinishedOrIncompatibleInputIsNeverAZero)
{
    auto const pt = UnitTable::get().getUnit("pt");
    for (auto input : {"", "   ", "1+", "2mm -", "1 *", "1 /", "1/0", "2/(3-3)", "1/(1/0)",
                       "2mm * 3in", "2mm / 3pt", "2/(3mm)", "1mmmmm", "2ptx", "5rad", "3em",
                       "300ppi", "4%", "1e999", "1e-999", "1e-300 * 1e-300", "1/0mm", "1/(1e300 * 1e300)", "nan", "inf", "1.2.3", "(4",
                       "0x10", "2^3", "1:4", "1in + 2turn", "1mm + 1ppi", "3 + ()"}) {
        EXPECT_FALSE(ExpressionEvaluator::evaluateInput(input, *pt)) << input;
    }
    EXPECT_FALSE(ExpressionEvaluator::evaluateInput(std::string("2\0mm", 4), *pt));
    EXPECT_FALSE(ExpressionEvaluator::evaluateInput(std::string(300, '0'), *pt));
    // The fraction is representable, but converting points to inches
    // would round this nonzero length down to zero.
    auto const inches = UnitTable::get().getUnit("in");
    EXPECT_FALSE(ExpressionEvaluator::evaluateInput("1e-15/1e308 pt", *inches));
    EXPECT_EQ(ExpressionEvaluator::evaluateInput("0/1e308 pt", *inches), 0);
    EXPECT_FALSE(ExpressionEvaluator::evaluateInput("1e308 in", *pt));
    // Existing free-form inputs keep their expression syntax.
    EXPECT_EQ(ExpressionEvaluator("2^3").evaluate().value, 8);
}

// clang-format off
INSTANTIATE_TEST_SUITE_P(expressionEvaluation, evaluateString, testing::Values(
      _P(in, "2",         2.0   )
    , _P(in, "2.2",       2.2   )
    , _P(in, "2+2",       4.0   )
    , _P(in, "2+2+4",     8.0   )
    , _P(in, "2 + 2",     4.0   )
    , _P(in, "2*4",       8.0   )
    , _P(in, "2^4",       16.0  )
    , _P(in, "5.3 * 2.2", 11.66 )
    , _P(in, "10cm",      100.0 )
    , _P(in, "2in",       50.79 )
    , _P(in, "3in/8",     9.52  )
    , _P(in, "(3/8)in",   9.52  )
//  , _P(in, "3/8in",     9.52  ) // FIXME: This should allow "3/8in" to be the same as above
    , _P(in, "3/8in",     0.375,  "in")
    , _P(in, "50.79mm",   2.0,    "in")
    , _P(in, "4cm + 2in", 90.79 )
    , _P(in, "(2cm * 2) + (1in * 5)", 167 )
    , _P(in, "1:50",      0.02 )
    , _P(in, "2:100",     0.02 )
    , _P(in, "50:1",      50 )
    , _P(in, "50:2",      25 )
));


} // namespace

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: expandtab:shiftwidth=4:tabstop=8:softtabstop=4 :
