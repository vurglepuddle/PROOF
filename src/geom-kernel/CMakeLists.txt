# SPDX-License-Identifier: GPL-2.0-or-later
add_library(proof_gk STATIC interval.cpp dd.cpp det-math.cpp arc-decode.cpp
    api.cpp budget.cpp work-limits.cpp area.cpp
    bounds.cpp cones.cpp roots.cpp knots.cpp pieces.cpp spatial-index.cpp
    pair-detail.cpp pair-cover.cpp strict-pair.cpp
    correspondence.cpp gaps.cpp stretches.cpp
    events.cpp closure.cpp vertices.cpp bundles.cpp source-map.cpp
    emit.cpp arc-repair.cpp disks.cpp rotation.cpp strict-map.cpp
    arrangement.cpp faces.cpp rays.cpp winding.cpp orders.cpp validation.cpp
    extract.cpp simplify.cpp delta.cpp boolean.cpp serialization.cpp)
target_include_directories(proof_gk PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(proof_gk PUBLIC 2Geom::2geom)
target_compile_options(proof_gk PRIVATE -ffp-contract=off -fno-fast-math)
