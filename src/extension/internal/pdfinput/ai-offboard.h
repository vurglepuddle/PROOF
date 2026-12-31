// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "document.h"
#include "extension/internal/ai/ai-native-reader.h"

namespace Inkscape::Extension::Internal::AiNative {

// A native open finishes before its window exists. The document owns a unique action
// group from construction. Private data on that GObject stays with this opening, out
// of the SVG, its undo history, imported copies and subsequent saves.
inline constexpr char offboard_notice_key[] = "proof-ai-offboard-notice";

inline void queue_offboard_notice(SPDocument &doc)
{
    g_object_set_data(G_OBJECT(doc.getActionGroup()->gobj()), offboard_notice_key, GINT_TO_POINTER(1));
}

inline bool take_offboard_notice(SPDocument &doc)
{
    return g_object_steal_data(G_OBJECT(doc.getActionGroup()->gobj()), offboard_notice_key) != nullptr;
}

// The variable names and their contents are intentionally absent.
inline constexpr char variable_notice_key[] = "proof-ai-variable-notice";

inline void queue_variable_notice(SPDocument &doc, VariableLibrary const &summary)
{
    if (!summary.needs_notice()) return;
    g_object_set_data_full(G_OBJECT(doc.getActionGroup()->gobj()), variable_notice_key,
                           new VariableLibrary(summary), [](gpointer p) { delete static_cast<VariableLibrary *>(p); });
}

inline VariableLibrary take_variable_notice(SPDocument &doc)
{
    auto data = g_object_steal_data(G_OBJECT(doc.getActionGroup()->gobj()), variable_notice_key);
    std::unique_ptr<VariableLibrary> values(static_cast<VariableLibrary *>(data));
    return values ? *values : VariableLibrary{};
}

} // namespace Inkscape::Extension::Internal::AiNative
