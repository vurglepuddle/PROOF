// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "extension/internal/ai/ai-native-import.h"

class PDFDoc;

namespace Inkscape::Extension::Internal {

/// Read the page only when a linked file is missing. The lookup borrows pdf during build().
AiNative::PictureLookup linked_page_pictures(PDFDoc &pdf, AiNative::Document const &art);

} // namespace Inkscape::Extension::Internal
