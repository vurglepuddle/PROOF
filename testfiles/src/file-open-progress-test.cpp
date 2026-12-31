// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#ifdef _WIN32
#undef NOGDI
#endif
#if defined(_WIN32) && defined(WITH_POPPLER) && defined(HAVE_POPPLER_CAIRO)
#include <atomic>
#include <giomm/file.h>
#include <glibmm/main.h>
#include <gtkmm/box.h>
#include <gtkmm/init.h>
#include <glib/gstdio.h>
#include "doc-per-case-test.h"
#include "extension/db.h"
#include "extension/internal/ai/ai-native-import.h"
#include "extension/internal/pdfinput/ai-offboard.h"
#include "extension/internal/pdfinput/pdf-input.h"
#include "inkscape.h"
#include "io/file.h"
#include "io/file-export-status.h"
#include "ui/dialog/ai-open-notice.h"
#include "ui/error-reporter.h"
#include "ui/widget/canvas-notice.h"
#include "ui/widget/gtk-registry.h"
#include "util/scope_exit.h"
#endif
#include <cstdlib>
#include <string_view>
#include <gtest/gtest.h>

#include "ui/startup-splash.h"

using Inkscape::UI::OpeningDocument;
using Inkscape::UI::StartupSplash;

TEST(FileOpenProgressTest, OnlyTheRequestedDocument)
{
    EXPECT_FALSE(OpeningDocument::requested("one.ai"));
    {
        OpeningDocument scope("one.ai");
        EXPECT_TRUE(OpeningDocument::requested("one.ai"));
        EXPECT_FALSE(OpeningDocument::requested("two.ai"));
        EXPECT_FALSE(OpeningDocument::requested(nullptr));
        {
            OpeningDocument quiet("");
            EXPECT_FALSE(OpeningDocument::requested("one.ai"));
            EXPECT_FALSE(OpeningDocument::requested(""));
        }
        EXPECT_TRUE(OpeningDocument::requested("one.ai"));
    }
    EXPECT_FALSE(OpeningDocument::requested("one.ai"));
}

#ifdef _WIN32
#undef NOGDI
#include <windows.h>
#include <cairo.h>
#include <chrono>
#include <thread>

namespace {

bool show_windows()
{
    auto flag = std::getenv("PROOF_SHOW_WINDOWS");
    return flag && std::string_view(flag) == "1";
}

HWND our_window(wchar_t const *name = L"PROOFDocumentProgress")
{
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, name, nullptr))) {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process == GetCurrentProcessId()) return window;
    }
    return nullptr;
}

void snapshot(HWND window, char const *name)
{
    auto dir = std::getenv("PROOF_OPEN_PROGRESS_SHOTS");
    if (!dir || !*dir) return;
    RECT rect{};
    ASSERT_TRUE(GetClientRect(window, &rect));
    auto dc = CreateCompatibleDC(nullptr);
    BITMAPINFO spec{};
    spec.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    spec.bmiHeader.biWidth = rect.right;
    spec.bmiHeader.biHeight = -rect.bottom;
    spec.bmiHeader.biPlanes = 1;
    spec.bmiHeader.biBitCount = 32;
    spec.bmiHeader.biCompression = BI_RGB;
    void *bytes = nullptr;
    auto bitmap = CreateDIBSection(dc, &spec, DIB_RGB_COLORS, &bytes, nullptr, 0);
    ASSERT_TRUE(bitmap && bytes);
    auto previous = SelectObject(dc, bitmap);
    SendMessageW(window, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_CHILDREN);
    GdiFlush();
    auto surface = cairo_image_surface_create_for_data(static_cast<unsigned char *>(bytes), CAIRO_FORMAT_RGB24,
                                                        rect.right, rect.bottom, rect.right * 4);
    auto path = std::string(dir) + "/" + name + ".png";
    EXPECT_EQ(cairo_surface_write_to_png(surface, path.c_str()), CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(surface);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

} // namespace

TEST(FileOpenProgressTest, FastOpenStaysHiddenAndCancelSurvivesClose)
{
    if (!show_windows()) GTEST_SKIP();
    StartupSplash::Opening const labels{"Opening Illustrator document", "Cancel", "Stopping after this step…"};
    {
        StartupSplash quick(labels);
        ASSERT_TRUE(our_window());
        EXPECT_FALSE(IsWindowVisible(our_window()));
        quick.finish();
        EXPECT_FALSE(quick.cancelled());
        EXPECT_FALSE(our_window());
    }
    {
        StartupSplash slow(labels);
        slow.set_message("Reading the file…");
        auto window = our_window();
        ASSERT_TRUE(window);
        for (int i = 0; i < 100 && !IsWindowVisible(window); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        ASSERT_TRUE(IsWindowVisible(window));
        auto button = GetDlgItem(window, IDCANCEL);
        ASSERT_TRUE(button && IsWindowVisible(button) && IsWindowEnabled(button));
        slow.set_message("Checking fine detail on artboard 12 of 24…");
        EXPECT_FALSE(slow.cancelled());
        snapshot(window, "checking");
        // Only invoke the button inside this test process. No desktop input.
        SendMessageW(button, BM_CLICK, 0, 0);
        EXPECT_TRUE(slow.cancelled());
        EXPECT_FALSE(IsWindowEnabled(button));
        slow.set_message("This should not replace the stopping message.");
        snapshot(window, "stopping");
        wchar_t caption[160]{};
        ASSERT_GT(GetWindowTextW(window, caption, 160), 0);
        EXPECT_NE(std::wstring_view(caption).find(L"Stopping after this step"), std::wstring_view::npos);
        slow.finish();
        EXPECT_TRUE(slow.cancelled());
        EXPECT_FALSE(our_window());
    }
    StartupSplash again(labels);
    EXPECT_FALSE(again.cancelled());
    auto window = our_window();
    ASSERT_TRUE(window);
    SendMessageW(window, WM_CLOSE, 0, 0);
    EXPECT_TRUE(again.cancelled());
}

TEST(FileOpenProgressTest, StartupStillClosesIndependently)
{
    if (!show_windows()) GTEST_SKIP();
    {
        StartupSplash startup("");
        EXPECT_TRUE(IsWindowVisible(our_window(L"PROOFStartupSplash")));
        EXPECT_FALSE(our_window());
        startup.set_message("Opening document…");
        EXPECT_FALSE(startup.cancelled());
    }
    EXPECT_FALSE(our_window(L"PROOFStartupSplash"));
}

#if defined(WITH_POPPLER) && defined(HAVE_POPPLER_CAIRO)
class FileOpenNoticeTest : public DocPerCaseTest {};

TEST_F(FileOpenNoticeTest, ANewCanvasWarningOutlivesThePreviousTimer)
{
    if (!show_windows()) GTEST_SKIP();
    gtk_init();
    Gtk::init_gtkmm_internals();
    Inkscape::UI::Widget::register_all();
    auto *notice = Inkscape::UI::Widget::CanvasNotice::create();
    ASSERT_TRUE(notice);
    Gtk::Box holder;
    holder.append(*notice);
    auto pump = [] {
        g_usleep(5000);
        auto context = Glib::MainContext::get_default();
        for (int i = 0; i < 100 && context->pending(); ++i) context->iteration(false);
    };
    notice->show("Temporary message", 1);
    pump();
    EXPECT_FALSE(notice->get_reveal_child());
    notice->show("Temporary message", 1);
    notice->show("The original document has data sets.\nSave a copy.");
    pump();
    EXPECT_TRUE(notice->get_reveal_child());
    notice->hide();
    EXPECT_FALSE(notice->get_reveal_child());
}

TEST_F(FileOpenNoticeTest, AppearanceChangesShareOneDocumentNotice)
{
    namespace AN = Inkscape::Extension::Internal::AiNative;
    using Inkscape::UI::Dialog::ai_open_notice;
    auto other = SPDocument::createNewDocFromMem(std::string_view("<svg xmlns='http://www.w3.org/2000/svg'/>"));
    ASSERT_TRUE(other);
    auto const modified = _doc->isModifiedSinceSave();
    AN::queue_appearance_notice(*_doc, {2, 1, "Tint & <yellow>"});
    EXPECT_FALSE(AN::take_appearance_notice(*other).needed());
    auto const notice = AN::take_appearance_notice(*_doc);
    EXPECT_FALSE(AN::take_appearance_notice(*_doc).needed());
    EXPECT_EQ(_doc->isModifiedSinceSave(), modified);
    auto const text = ai_open_notice({2, 1}, notice, true).raw();
    for (auto phrase : {"2 variables", "1 data set", "2 paths", "At 100% PROOF", "1 unused gradient stop.",
                        "Tint & <yellow>", "outside the artboards"}) {
        EXPECT_NE(text.find(phrase), std::string::npos) << text;
    }
    auto const reminder = text.find("Save a copy");
    EXPECT_NE(reminder, std::string::npos);
    EXPECT_EQ(reminder, text.rfind("Save a copy"));
    EXPECT_TRUE(ai_open_notice({}, {}, false).empty());
    auto const only = ai_open_notice({}, {1, 3, "untrusted\nlabel"}, false).raw();
    EXPECT_NE(only.find("1 path kept"), std::string::npos);
    EXPECT_NE(only.find("3 unused gradient stops"), std::string::npos);
    EXPECT_EQ(only.find("untrusted"), std::string::npos);
}

TEST_F(FileOpenNoticeTest, OneLibraryNoticeStaysWithTheOpenedDocument)
{
    namespace AN = Inkscape::Extension::Internal::AiNative;
    std::string error;
    auto art = AN::read("%!PS-Adobe-3.0\n%%BoundingBox: 0 0 200 100\n%AI3_Cropmarks: 0 0 200 100\n"
                        "%AI5_RulerUnits: 1\n%AI9_ColorModel: 1\n%%EndComments\n%%BeginSetup\n%%EndSetup\n"
                        "%AI5_BeginLayer\n1 1 1 1 0 0 0 0 79 128 255 0 50 0 Lb\n(Artwork) Ln\n0 A 0 Xw\n"
                        "0 g\n10 20 m 10 60 L 90 60 L 90 20 L h f\nLB\n%AI5_EndLayer--\n%%PageTrailer\nshowpage\n%%EOF\n",
                        error);
    ASSERT_TRUE(art) << error;
    for (auto const library : {AN::VariableLibrary{}, AN::VariableLibrary{2, 3}, AN::VariableLibrary{1, 0, true}}) {
        art->variable_library = library;
        auto opened = AN::build(*art, error);
        ASSERT_TRUE(opened && opened->document) << error;
        unsigned mentions = 0;
        for (auto const &note : opened->notes) {
            if (note.find("variable") == std::string::npos) continue;
            ++mentions;
            if (library.incomplete) {
                EXPECT_EQ(note.find("1 variable"), std::string::npos);
                EXPECT_NE(note.find("not imported"), std::string::npos);
            } else {
                EXPECT_NE(note.find("2 variables and 3 data sets"), std::string::npos);
            }
        }
        EXPECT_EQ(mentions, library.needs_notice() ? 1u : 0u);
        auto &document = *opened->document;
        auto const modified = document.isModifiedSinceSave();
        AN::queue_offboard_notice(document);
        EXPECT_FALSE(AN::take_variable_notice(*_doc).needs_notice());
        auto const notice = AN::take_variable_notice(document);
        EXPECT_EQ(notice.incomplete, library.incomplete);
        EXPECT_EQ(notice.variables, library.variables);
        EXPECT_EQ(notice.data_sets, library.data_sets);
        EXPECT_FALSE(AN::take_variable_notice(document).needs_notice());
        EXPECT_TRUE(AN::take_offboard_notice(document));
        EXPECT_EQ(document.isModifiedSinceSave(), modified);
    }
}

class FileOpenCancelTest : public DocPerCaseTest {};

TEST_F(FileOpenCancelTest, RecoveryIsDisabledOnlyForTheRequestedExportSource)
{
    using namespace Inkscape;
    std::string const input = "<svg xmlns='http://www.w3.org/2000/svg'><path d='M1 1L2 2'/>";
    std::string const other = input;
    auto dir = g_dir_make_tmp("proof-recovery-XXXXXX", nullptr);
    ASSERT_TRUE(dir);
    auto const path = std::string(dir) + G_DIR_SEPARATOR_S + "partial.svg";
    auto cleanup = scope_exit([&] {
        g_remove(path.c_str());
        g_rmdir(dir);
        g_free(dir);
    });
    ASSERT_TRUE(g_file_set_contents(path.c_str(), input.data(), input.size(), nullptr));
    ASSERT_TRUE(SPDocument::createNewDoc(path.c_str()));
    {
        IO::ExportInput file(path);
        EXPECT_FALSE(SPDocument::createNewDoc(path.c_str()));
        EXPECT_TRUE(SPDocument::createNewDocFromMem(input));
        {
            IO::ExportInput pipe({}, input.data());
            EXPECT_FALSE(SPDocument::createNewDocFromMem(input));
            EXPECT_TRUE(SPDocument::createNewDocFromMem(other));
            EXPECT_TRUE(SPDocument::createNewDoc(path.c_str()));
        }
        EXPECT_FALSE(SPDocument::createNewDoc(path.c_str()));
    }
    EXPECT_TRUE(SPDocument::createNewDoc(path.c_str()));
    EXPECT_TRUE(SPDocument::createNewDocFromMem(input));
}

TEST_F(FileOpenCancelTest, FailureNamesTheUnreadableArtWithoutClaimingAPdfFallback)
{
    using namespace Inkscape;
    if (!Extension::db.get("org.inkscape.input.ai")) Extension::Internal::PdfInput::init();
    auto dir = g_dir_make_tmp("proof-open-error-XXXXXX", nullptr);
    ASSERT_TRUE(dir);
    auto const path = std::string(dir) + G_DIR_SEPARATOR_S + "incomplete.ai";
    auto cleanup = scope_exit([&] {
        g_remove(path.c_str());
        g_rmdir(dir);
        g_free(dir);
    });
    // Only two of the three channels in an old RGB image, then a complete path.
    char const *records = "%!PS-Adobe-3.0\n%%BoundingBox: 0 0 200 100\n%AI5_FileFormat 3\n%AI3_Cropmarks: 0 0 200 100\n"
                          "%AI5_RulerUnits: 1\n%AI9_ColorModel: 1\n%%EndComments\n%%BeginSetup\n%%EndSetup\n"
                          "%AI5_BeginLayer\n1 1 1 1 0 0 0 0 79 128 255 0 50 0 Lb\n(Artwork) Ln\n0 A 0 Xw\n"
                          "%AI5_BeginRaster\n[1 0 0 1 10 20] 0 0 1 1 1 1 8 3 0 0 0 0 XI\n%FF00\n%AI5_EndRaster\nN\n"
                          "0 g\n10 20 m 10 60 L 90 60 L 90 20 L h f\nLB\n%AI5_EndLayer--\n%%PageTrailer\nshowpage\n%%EOF\n";
    ASSERT_TRUE(g_file_set_contents(path.c_str(), records, -1, nullptr));
    auto file = Gio::File::create_for_path(path);
    FileOpenFailure outer("outer.ai");
    FileOpenFailure::report("outer.ai", "Keep this message");
    {
        FileOpenFailure failure(file->get_path());
        FileOpenFailure::report("other.ai", "Wrong file");
        EXPECT_TRUE(failure.detail().empty());
        auto [document, cancelled] = ink_file_open(file);
        EXPECT_FALSE(cancelled);
        EXPECT_FALSE(document);
        EXPECT_NE(failure.detail().find("raster data"), std::string::npos) << failure.detail();
        EXPECT_EQ(failure.detail().find("opens from its PDF page"), std::string::npos);
    }
    EXPECT_EQ(outer.detail(), "Keep this message");
    FileOpenFailure next(file->get_path());
    EXPECT_TRUE(next.detail().empty());
}

TEST_F(FileOpenCancelTest, CancelStopsFileOpenBeforeAnyFallback)
{
    if (!show_windows()) GTEST_SKIP();
    using namespace Inkscape;
    if (!Extension::db.get("org.inkscape.input.ai")) Extension::Internal::PdfInput::init();
    auto dir = g_dir_make_tmp("proof-open-cancel-XXXXXX", nullptr);
    ASSERT_TRUE(dir);
    auto const path = std::string(dir) + G_DIR_SEPARATOR_S + "control.ai";
    auto const gui = INKSCAPE.use_gui();
    auto cleanup = scope_exit([&] {
        INKSCAPE.use_gui(gui);
        g_remove(path.c_str());
        g_rmdir(dir);
        g_free(dir);
    });
    // Generated Illustrator 8 records, with no PDF page to fall back to.
    std::string records = "%!PS-Adobe-3.0\n%%BoundingBox: 0 0 200 100\n%AI3_Cropmarks: 0 0 200 100\n"
                          "%AI5_RulerUnits: 1\n%AI9_ColorModel: 2\n%%EndComments\n%%BeginSetup\n%%EndSetup\n"
                          "%AI5_BeginLayer\n1 1 1 1 0 0 0 0 79 128 255 0 50 0 Lb\n(Artwork) Ln\n0 A 0 Xw\n";
    for (int i = 0; i < 512; ++i) records += "0 g\n10 20 m 10 60 L 90 60 L 90 20 L h f\n";
    records += "LB\n%AI5_EndLayer--\n%%PageTrailer\nshowpage\n%%EOF\n";
    ASSERT_TRUE(g_file_set_contents(path.c_str(), records.data(), records.size(), nullptr));
    auto file = Gio::File::create_for_path(path);
    ASSERT_TRUE(file);
    INKSCAPE.use_gui(true);
    {
        FileOpenFailure failure(file->get_path());
        OpeningDocument opening(file->get_path());
        std::atomic_bool requested = false;
        std::jthread cancel([&](std::stop_token stop) {
            while (!stop.stop_requested()) {
                if (auto window = our_window()) {
                    requested.store(PostMessageW(window, WM_CLOSE, 0, 0) != 0);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
        auto [document, cancelled] = ink_file_open(file);
        cancel.request_stop();
        cancel.join();
        EXPECT_TRUE(requested.load());
        EXPECT_TRUE(cancelled);
        EXPECT_TRUE(failure.detail().empty());
        EXPECT_FALSE(document);
        EXPECT_FALSE(our_window());
    }
    INKSCAPE.use_gui(false);
    auto [document, cancelled] = ink_file_open(file);
    EXPECT_FALSE(cancelled);
    EXPECT_TRUE(document);
    EXPECT_FALSE(our_window());
}
#endif
#endif
