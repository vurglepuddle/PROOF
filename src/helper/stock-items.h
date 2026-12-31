// SPDX-License-Identifier: GPL-2.0-or-later
/** @file
 * TODO: insert short description here
 *//*
 * Authors:
 * see git history
 * John Cliff <simarilius@yahoo.com>
 *
 * Copyright (C) 2012 Authors
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */
#ifndef SEEN_INK_STOCK_ITEMS_H
#define SEEN_INK_STOCK_ITEMS_H

#include <deque>
#include <functional>
#include <string>
#include <memory>
#include <vector>
#include "libnrtype/font-factory.h"

class SPObject;
class SPDocument;

// Stock objects kept in documents with controlled life time
class StockPaintDocuments
    : public Inkscape::Util::EnableSingleton<StockPaintDocuments, Inkscape::Util::Depends<FontFactory>>
{
public:
    /// Read at most one library on the main thread. False once none are pending.
    bool preload_one();
    std::vector<SPDocument *> get_paint_documents(std::function<bool (SPDocument *)> const &filter);

private:
    StockPaintDocuments();
    friend class EnableSingleton;

    std::deque<std::string> pending;
    std::vector<std::unique_ptr<SPDocument>> documents;
};

// The picker can belong to a different window from the active desktop.
SPObject *get_stock_item(SPDocument *doc, char const *urn, bool stock = false, SPDocument *stock_doc = nullptr);

#endif // SEEN_INK_STOCK_ITEMS_H
