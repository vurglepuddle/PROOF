# SPDX-License-Identifier: GPL-2.0-or-later

# Non-unit testable files
set(colors_SRC
	cms/system.cpp   # Needs preferences
	document-cms.cpp # Links to sp-object tree
	document-colors.cpp
	ink/ink-table.cpp
	ink/paint-resolver.cpp
	ink/plate-scene.cpp
	ink/plate-scene.h
	ink/ink-table.h
	ink/ink-source.h
	ink/paint-resolver.h
	dragndrop.cpp    # Uses xml-color
	color-set.cpp    # Uses unnlinkable sigc+
	xml-color.cpp    # sp-document and document-cms

	cms/screen-proof.h
	cms/system.h
	document-cms.h
	document-colors.h
	dragndrop.h
	color-set.h
	xml-color.h
)

include("${CMAKE_CURRENT_LIST_DIR}/CMakeUnit.txt")

target_sources(inkscape_base PRIVATE ${colors_unit_SRC} ${colors_SRC})
