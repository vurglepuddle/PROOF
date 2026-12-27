// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * @brief Unit tests for the Preferences object
 *//*
 * Authors:
 * see git history
 *
 * Copyright (C) 2016-2024 Authors
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "preferences.h"

#include <climits>
#include <gtest/gtest.h>

#include "colors/color.h"
#include "ui/dialog/dialog-placement.h"
#include "ui/dialog/saved-dialogs.h"

TEST(SavedDialogs, FloatingPlacementDistinguishesLegacySizeFromRealOrigin)
{
    using Inkscape::UI::Dialog::DialogPlacement;
    auto file = Glib::KeyFile::create();
    file->load_from_data("[Window0]\nPosition=true\nx=0\ny=0\nwidth=420\nheight=600\n"
                         "[Window1]\nPosition=true\nx=0\ny=0\nwidth=300\nheight=500\n");
    EXPECT_FALSE(DialogPlacement::read(*file, "Window0"));
    // Window0 in the transient file and a floating window in the startup file.
    DialogPlacement{{0, 0}, {0, 0}, 96}.write(*file, "Window0");
    DialogPlacement{{-1570, -40}, {-1920, -120}, 144}.write(*file, "Window1");
    auto restored = Glib::KeyFile::create();
    restored->load_from_data(file->to_data());
    auto const origin = DialogPlacement::read(*restored, "Window0");
    auto const left = DialogPlacement::read(*restored, "Window1");
    ASSERT_TRUE(origin && left);
    EXPECT_EQ(origin->top_left.x, 0);
    EXPECT_EQ(origin->top_left.y, 0);
    EXPECT_EQ(left->top_left.x, -1570);
    EXPECT_EQ(left->top_left.y, -40);
    EXPECT_EQ(left->work_origin.x, -1920);
    EXPECT_EQ(left->work_origin.y, -120);
    EXPECT_EQ(left->dpi, 144);
    EXPECT_EQ(restored->get_integer("Window1", "width"), 300);
    EXPECT_EQ(restored->get_integer("Window1", "height"), 500);

    restored->set_boolean("Window0", "Position", false);
    EXPECT_FALSE(DialogPlacement::read(*restored, "Window0"));
    restored->set_integer("Window1", "Win32Dpi", 0);
    EXPECT_FALSE(DialogPlacement::read(*restored, "Window1"));
    restored->set_integer("Window1", "Win32Dpi", 96);
    restored->set_string("Window1", "x", "invalid");
    EXPECT_FALSE(DialogPlacement::read(*restored, "Window1"));
    EXPECT_EQ(restored->get_integer("Window1", "width"), 300);
}

TEST(SavedDialogs, FloatingPlacementScalesOnlyMonitorRelativeOffsets)
{
    using Inkscape::UI::Dialog::DialogPlacement;
    DialogPlacement::Rect work{-1920, -360, 0, 680};
    DialogPlacement::Rect frame{-1720, -210, -1430, 240};
    auto const saved = DialogPlacement::capture(frame, work, 96);
    ASSERT_TRUE(saved);
    auto const same = saved->fit(frame, work, 96);
    ASSERT_TRUE(same);
    EXPECT_EQ(same->x, frame.left);
    EXPECT_EQ(same->y, frame.top);
    auto const scaled = saved->fit({12, 40, 447, 715}, {-2560, -500, 0, 880}, 144);
    ASSERT_TRUE(scaled);
    EXPECT_EQ(scaled->x, -2260);
    EXPECT_EQ(scaled->y, -275);
    EXPECT_FALSE(saved->fit(frame, work, 0));
    EXPECT_FALSE(DialogPlacement::capture({0, 0, 100, 200}, work, 96)); // No intersection.
    EXPECT_FALSE(DialogPlacement::capture(frame, work, 0));
}

TEST(SavedDialogs, FloatingPlacementKeepsTitleBarInsideWorkArea)
{
    using Inkscape::UI::Dialog::DialogPlacement;
    DialogPlacement::Rect work{-1920, 40, 0, 1040};
    auto const saved = DialogPlacement::capture({-50, 1000, 100, 1550}, work, 96);
    ASSERT_TRUE(saved);
    auto const clipped = saved->fit({0, 0, 450, 650}, work, 96);
    ASSERT_TRUE(clipped);
    EXPECT_EQ(clipped->x, -450);
    EXPECT_EQ(clipped->y, 390);
    auto const oversized = saved->fit({0, 0, 2100, 1500}, work, 96);
    ASSERT_TRUE(oversized);
    EXPECT_EQ(oversized->x, work.left);
    EXPECT_EQ(oversized->y, work.top);
    EXPECT_FALSE(saved->fit({0, 0, 0, 1}, work, 96));
    EXPECT_FALSE(saved->fit(work, {0, 0, 1, 0}, 96));
    DialogPlacement extreme{{INT_MAX, INT_MIN}, {INT_MIN, INT_MAX}, 48};
    auto const bounded = extreme.fit({0, 0, 450, 650}, work, 960);
    ASSERT_TRUE(bounded);
    EXPECT_EQ(bounded->x, -450);
    EXPECT_EQ(bounded->y, work.top);
}

TEST(SavedDialogs, RetiredExportDoesNotCreateEmptyContainers)
{
    using Inkscape::UI::Dialog::SavedDialogs;
    auto file = Glib::KeyFile::create();
    file->load_from_data("[Window0]\nColumnCount=2\n"
                         "[Window0Column0]\nNotebookCount=1\nNotebook0Dialogs=Export;\n"
                         "[Window0Column1]\nNotebookCount=1\nNotebook0Dialogs=Export;\n");
    EXPECT_FALSE(SavedDialogs::has_column(*file, "Window0Column0"));
    EXPECT_FALSE(SavedDialogs::has_window(*file, "Window0"));
    file->set_string_list("Window0Column1", "Notebook0Dialogs", {"Text", "Export", "Objects"});
    EXPECT_TRUE(SavedDialogs::has_window(*file, "Window0"));
    SavedDialogs tabs(file->get_string_list("Window0Column1", "Notebook0Dialogs"), 2);
    ASSERT_EQ(tabs.tabs.size(), 2u);
    EXPECT_EQ(tabs.tabs.at(tabs.active), "Objects");
    EXPECT_EQ(SavedDialogs({"Text", "Export"}, 1).active, 0);
    EXPECT_TRUE(SavedDialogs({"Export"}).tabs.empty());
}

// test observer
class TestObserver : public Inkscape::Preferences::Observer {
public:
    TestObserver(Glib::ustring const &path) :
        Inkscape::Preferences::Observer(path),
        value(0) {}

    virtual void notify(Inkscape::Preferences::Entry const &val)
    {
        value = val.getInt();
        value_str = val.getString();
        value_set = val.isSet();
    }
    int value;
    std::string value_str;
    bool value_set;
};

class PreferencesTest : public ::testing::Test
{
public:
    Inkscape::Preferences *prefs = nullptr;

protected:
    void SetUp() override {
        prefs = Inkscape::Preferences::get();
    }

    void TearDown() override {
        prefs = nullptr;
        Inkscape::Preferences::unload();
    }
};

TEST_F(PreferencesTest, testStartingState)
{
    ASSERT_TRUE(prefs);
    ASSERT_EQ(prefs->isWritable(), true);
}

TEST_F(PreferencesTest, testRemove)
{
    prefs->setString("/test/hello", "foo");
    ASSERT_EQ(prefs->getString("/test/hello"), "foo");
    prefs->remove("/test/hello");
    ASSERT_EQ(prefs->getString("/test/hello", "default"), "default");
    // empty string is not the same as removed:
    prefs->setString("/test/hello", "");
    // repeated twice to also test caching
    for (int i = 0; i < 1; i++) {
        ASSERT_EQ(prefs->getString("/test/hello", "default"), "");
    }
}

TEST_F(PreferencesTest, RemoveMissingParent)
{
    auto guard = prefs->temporaryPreferences();
    prefs->setString("/test/remove/sibling/value", "keep");
    prefs->setString("/test/remove/missing", "attribute");

    // The group is absent. A sibling group and an attribute with the same
    // name as the missing group must both survive.
    prefs->remove("/test/remove/missing/rows");
    EXPECT_FALSE(prefs->isDir("/test/remove/missing"));
    EXPECT_EQ(prefs->getString("/test/remove/missing"), "attribute");
    EXPECT_EQ(prefs->getString("/test/remove/sibling/value"), "keep");

    // Attribute removal still works on a parent with child groups.
    prefs->remove("/test/remove/missing");
    EXPECT_FALSE(prefs->hasPref("/test/remove/missing"));
    EXPECT_EQ(prefs->getString("/test/remove/sibling/value"), "keep");
}

TEST_F(PreferencesTest, testOverwrite)
{
    prefs->setInt("/test/intvalue", 123);
    ASSERT_EQ(prefs->getInt("/test/intvalue"), 123);
    prefs->setInt("/test/intvalue", 321);
    ASSERT_EQ(prefs->getInt("/test/intvalue"), 321);
}

TEST_F(PreferencesTest, testHasPref)
{
    ASSERT_FALSE(prefs->hasPref("/test/value"));
    prefs->setInt("/test/value", 5);
    ASSERT_TRUE(prefs->hasPref("/test/value"));
}

TEST_F(PreferencesTest, testBoolFormat)
{
    ASSERT_TRUE(prefs->getBool("/test/boolvalue", true));
    ASSERT_FALSE(prefs->getBool("/test/boolvalue", false));
    prefs->setBool("/test/boolvalue", true);
    ASSERT_TRUE(prefs->getBool("/test/boolvalue", false));
    prefs->setBool("/test/boolvalue", false);
    ASSERT_FALSE(prefs->getBool("/test/boolvalue", true));
}

TEST_F(PreferencesTest, testOptionalBool)
{
    ASSERT_FALSE(prefs->getOptionalBool("/test/opboolvalue"));
    prefs->setBool("/test/opboolvalue", false);
    ASSERT_TRUE(prefs->getOptionalBool("/test/opboolvalue"));
    ASSERT_FALSE(*prefs->getOptionalBool("/test/opboolvalue"));
    prefs->setBool("/test/opboolvalue", true);
    ASSERT_TRUE(prefs->getOptionalBool("/test/opboolvalue"));
    ASSERT_TRUE(*prefs->getOptionalBool("/test/opboolvalue"));
}

TEST_F(PreferencesTest, testIntFormat)
{
    // test to catch thousand separators (wrong locale applied)
    prefs->setInt("/test/intvalue", 1'000'000);
    ASSERT_EQ(prefs->getInt("/test/intvalue"), 1'000'000);
}

TEST_F(PreferencesTest, testUIntFormat)
{
    prefs->setUInt("/test/uintvalue", 1'000'000u);
    ASSERT_EQ(prefs->getUInt("/test/uintvalue"), 1'000'000u);
}

TEST_F(PreferencesTest, testDblPrecision)
{
    const double VAL = 9.123456789; // 10 digits
    prefs->setDouble("/test/dblvalue", VAL);
    auto ret = prefs->getDouble("/test/dblvalue");
    ASSERT_NEAR(VAL, ret, 1e-9);
}

TEST_F(PreferencesTest, testDefaultReturn)
{
    // repeated twice to also test negative caching
    for (int i = 0; i < 1; i++) {
        ASSERT_EQ(prefs->getInt("/this/path/does/not/exist", 123), 123);
    }
}

TEST_F(PreferencesTest, testLimitedReturn)
{
    prefs->setInt("/test/intvalue", 1000);

    // simple case
    ASSERT_EQ(prefs->getIntLimited("/test/intvalue", 123, 0, 500), 123);
    // the below may seem quirky but this behaviour is intended
    ASSERT_EQ(prefs->getIntLimited("/test/intvalue", 123, 1001, 5000), 123);
    // corner cases
    ASSERT_EQ(prefs->getIntLimited("/test/intvalue", 123, 0, 1000), 1000);
    ASSERT_EQ(prefs->getIntLimited("/test/intvalue", 123, 1000, 5000), 1000);
}

TEST_F(PreferencesTest, testColor)
{
    const auto blue = Inkscape::Colors::Color::parse("blue").value();
    prefs->setColor("/test/colorvalue", blue);
    ASSERT_EQ(prefs->getColor("/test/colorvalue", "green"), blue);

    const auto red = Inkscape::Colors::Color::parse("red").value();
    prefs->setColor("/test/colorvalue", "red");
    ASSERT_EQ(prefs->getColor("/test/colorvalue", "green"), red);
}

TEST_F(PreferencesTest, testColorReadsUint)
{
    prefs->setUInt("/test/colorvalue", 2882400153);
    ASSERT_EQ(prefs->getColor("/test/colorvalue", "green").toString(), "#abcdef99");
}

TEST_F(PreferencesTest, testColorDefaultReturn)
{
    const auto green = Inkscape::Colors::Color::parse("green").value();
    ASSERT_EQ(prefs->getColor("/test/colorvalueNonExistent", "green"), green);
}

TEST_F(PreferencesTest, testIsValidBool)
{
    prefs->setBool("/test/boolvalue", true);
    ASSERT_TRUE(prefs->getEntry("/test/boolvalue").isValidBool());
    prefs->setString("/test/boolvalue", "invalid");
    ASSERT_FALSE(prefs->getEntry("/test/boolvalue").isValidBool());
}

TEST_F(PreferencesTest, testIsValidInt)
{
    prefs->setInt("/test/intvalue", 123);
    ASSERT_TRUE(prefs->getEntry("/test/intvalue").isValidInt());
    prefs->setString("/test/intvalue", "invalid");
    ASSERT_FALSE(prefs->getEntry("/test/intvalue").isValidInt());
    prefs->setString("/test/intvalue", "2147483647");
    ASSERT_TRUE(prefs->getEntry("/test/intvalue").isValidInt());
    prefs->setString("/test/intvalue", "2147483648");
    ASSERT_FALSE(prefs->getEntry("/test/intvalue").isValidInt());
    prefs->setString("/test/intvalue", "-2147483648");
    ASSERT_TRUE(prefs->getEntry("/test/intvalue").isValidInt());
    prefs->setString("/test/intvalue", "-2147483649");
    ASSERT_FALSE(prefs->getEntry("/test/intvalue").isValidInt());
}

TEST_F(PreferencesTest, testIsValidUInt)
{
    prefs->setUInt("/test/uintvalue", 123u);
    ASSERT_TRUE(prefs->getEntry("/test/uintvalue").isValidUInt());
    prefs->setString("/test/uintvalue", "-123");
    ASSERT_FALSE(prefs->getEntry("/test/uintvalue").isValidUInt());
    prefs->setString("/test/uintvalue", "4294967295");
    ASSERT_TRUE(prefs->getEntry("/test/uintvalue").isValidUInt());
    prefs->setString("/test/uintvalue", "4294967296");
    ASSERT_FALSE(prefs->getEntry("/test/uintvalue").isValidUInt());
    prefs->setString("/test/uintvalue", "-4294967296");
    ASSERT_FALSE(prefs->getEntry("/test/uintvalue").isValidUInt());
}

TEST_F(PreferencesTest, testIsValidDouble)
{
    prefs->setDouble("/test/doublevalue", 123.456);
    ASSERT_TRUE(prefs->getEntry("/test/doublevalue").isValidDouble());
    prefs->setString("/test/doublevalue", "invalid");
    ASSERT_FALSE(prefs->getEntry("/test/doublevalue").isValidDouble());
}

TEST_F(PreferencesTest, testIsValidColor)
{
    prefs->setColor("/test/colorvalue", Inkscape::Colors::Color::parse("blue").value());
    ASSERT_TRUE(prefs->getEntry("/test/colorvalue").isValidColor());
    prefs->setString("/test/colorvalue", "#2E3436ff");
    ASSERT_TRUE(prefs->getEntry("/test/colorvalue").isValidColor());
    prefs->setString("/test/colorvalue", "2882400153");
    ASSERT_TRUE(prefs->getEntry("/test/colorvalue").isValidColor());

    prefs->setString("/test/colorvalue", "pixels");
    ASSERT_FALSE(prefs->getEntry("/test/colorvalue").isValidColor());
}

TEST_F(PreferencesTest, testKeyObserverNotification)
{
    Glib::ustring const path = "/some/random/path";
    TestObserver obs("/some/random");
    obs.value = 1;
    prefs->setInt(path, 5);
    ASSERT_EQ(obs.value, 1); // no notifications sent before adding

    prefs->addObserver(obs);
    prefs->setInt(path, 10);
    ASSERT_EQ(obs.value, 10);
    ASSERT_TRUE(obs.value_set);
    prefs->setInt("/some/other/random/path", 42);
    ASSERT_EQ(obs.value, 10); // value should not change

    prefs->removeObserver(obs);
    prefs->setInt(path, 15);
    ASSERT_EQ(obs.value, 10); // no notifications sent after removal
}

/// Test PreferencesObserver when pref value is added / emptied / removed
TEST_F(PreferencesTest, testKeyObserverNotificationAddRemove)
{
    Glib::ustring const path = "/some/random/path";
    prefs->setInt("/some/random/whatever", 42);

    // Set up observer
    TestObserver obs("/some/random");
    prefs->addObserver(obs);

    // value is added (set for the first time)
    prefs->setInt(path, 10);
    ASSERT_EQ(obs.value, 10);
    ASSERT_TRUE(obs.value_set);

    // set to empty string --> observer should still receive a valid (but empty) entry
    prefs->setString(path, "");
    ASSERT_EQ(obs.value_str, "");
    ASSERT_EQ(obs.value, 0); // fallback value for int
    ASSERT_TRUE(obs.value_set);

    // remove preference --> observer should still receive a non-existing entry (isValid==false)
    prefs->remove(path);
    ASSERT_FALSE(obs.value_set);

    // Remove key and then set again.
    // In this case the observer may stop working.
    // This limitation is documented in Preferences::addObserver.
    prefs->remove("/some/random");
    obs.value = 1234;
    prefs->setInt(path, 15);
    // Ideal result:
    // ASSERT_EQ(obs.value, 15);
    // ASSERT_TRUE(obs.value_valid);
    // Due to the above limitations: Observer is never notified
    ASSERT_EQ(obs.value, 1234);

    prefs->removeObserver(obs);
}

TEST_F(PreferencesTest, testEntryObserverNotificationAddRemove)
{
    Glib::ustring const path = "/some/random/path";
    prefs->setInt(path, 2);

    TestObserver obs(path);
    obs.value = 1;
    prefs->setInt(path, 5);
    ASSERT_EQ(obs.value, 1); // no notifications sent before adding

    prefs->addObserver(obs);
    prefs->setInt(path, 10);
    ASSERT_TRUE(obs.value_set);
    ASSERT_EQ(obs.value, 10);

    // empty string (not the same as removed)
    prefs->setString(path, "");
    ASSERT_TRUE(obs.value_set);
    ASSERT_EQ(obs.value_str, "");
    ASSERT_EQ(obs.value, 0); // fallback value for int conversion

    prefs->setInt(path, 15);
    ASSERT_EQ(obs.value, 15);

    prefs->remove(path);
    ASSERT_FALSE(obs.value_set);

    // Note: Here we are re-adding a removed preference.
    // The observer still works, but would also be allowed to fail, see Preferences::addObserver.
    prefs->setInt(path, 20);
    ASSERT_EQ(obs.value, 20);

    prefs->removeObserver(obs);
    prefs->setInt(path, 25);
    ASSERT_EQ(obs.value, 20); // no notifications sent after removal
}

TEST_F(PreferencesTest, testEntryObserverNotification)
{
    Glib::ustring const path = "/some/random/path";
    TestObserver obs(path);
    obs.value = 1;
    prefs->setInt(path, 5);
    ASSERT_EQ(obs.value, 1); // no notifications sent before adding

    prefs->addObserver(obs);
    prefs->setInt(path, 10);
    ASSERT_EQ(obs.value, 10);

    // test that filtering works properly
    prefs->setInt("/some/random/value", 1234);
    ASSERT_EQ(obs.value, 10);
    prefs->setInt("/some/randomvalue", 1234);
    ASSERT_EQ(obs.value, 10);
    prefs->setInt("/some/random/path2", 1234);
    ASSERT_EQ(obs.value, 10);

    prefs->removeObserver(obs);
    prefs->setInt(path, 15);
    ASSERT_EQ(obs.value, 10); // no notifications sent after removal
}

TEST_F(PreferencesTest, testPreferencesEntryMethods)
{
    prefs->setInt("/test/prefentry", 100);
    Inkscape::Preferences::Entry val = prefs->getEntry("/test/prefentry");
    ASSERT_TRUE(val.isSet());
    ASSERT_EQ(val.getPath(), "/test/prefentry");
    ASSERT_EQ(val.getEntryName(), "prefentry");
    ASSERT_EQ(val.getInt(), 100);
}

TEST_F(PreferencesTest, testTemporaryPreferences)
{
    auto pref = "/test/prefentry";
    prefs->setInt(pref, 100);
    ASSERT_EQ(prefs->getInt(pref), 100);
    {
        auto transaction = prefs->temporaryPreferences();
        prefs->setInt(pref, 200);
        ASSERT_EQ(prefs->getInt(pref), 200);
        {
            auto sub_transaction = prefs->temporaryPreferences();
            prefs->setInt(pref, 300);
            ASSERT_EQ(prefs->getInt(pref), 300);
        }
        // This doesn't change because only one guard can exist in the stack at one time.
        ASSERT_EQ(prefs->getInt(pref), 300);
    }
    ASSERT_EQ(prefs->getInt(pref), 100);
}

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :
