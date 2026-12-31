// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef INKSCAPE_DESKTOP_TEST_APPLICATION_H
#define INKSCAPE_DESKTOP_TEST_APPLICATION_H

#include <gtk/gtk.h>
#include <gtkmm/application.h>
#include <gtkmm/init.h>

#include "inkscape-application.h"
#include "inkscape.h"

namespace Inkscape {

// A desktop constructs tools that read shortcuts from both the default
// GTK application and InkscapeApplication. Keep one owner for the life
// of this test process. The tag skips discovery of running editors.
// Call only after the fixture's explicit GUI opt-in.
inline void init_desktop_test_application(char const *tag)
{
    if (InkscapeApplication::instance()) return;
    g_setenv("INKSCAPE_APP_ID_TAG", tag, true);
    // Match inkscape-main before the first Gtk::Application is created.
    Gtk::Application::wrap_in_search_entry2();
    if (!Application::exists()) Application::create(false);
    gtk_init();
    Gtk::init_gtkmm_internals();
    static InkscapeApplication application;
}

} // namespace Inkscape

#endif
