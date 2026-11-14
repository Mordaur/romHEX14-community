/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "romdata.h"

#include <QByteArray>
#include <QVector>

// WinOLS map linking (+0x90) — value-side resolution.
//
// The selector is an index/operator (analysis/winols-audit/06 §2):
//   -1                       unlinked
//   0 .. mapCount-1          linked map cell,  offset += value
//   100000000 + i            linked map cell,  factor *= value
//   200000000 / 200000001    user X / Y axis value, offset += value
//   200000002 / 200000003    user X / Y axis value, factor *= value
//
// Linked cells are read through MapValueCodec::decode (i.e. as physical
// values) at the same logical cell index; the linked map's own selector is
// never applied, which reproduces the native recursion guard.
struct MapLinkAdjustment {
    double factor = 1.0;
    double offset = 0.0;
    bool   active = false;
};

namespace MapLink {

// `linkedCellIndex` is the storage-linear index of the cell being displayed.
// `columnIndex` / `rowIndex` are the visual grid indices used for the
// 2xxxxxxx axis-value operands (the caller passes the axis that labels its
// column/row, matching the on-screen headers).
MapLinkAdjustment resolve(const MapInfo &map, int linkedCellIndex,
                          int columnIndex, int rowIndex,
                          const QVector<MapInfo> &maps,
                          const QByteArray &data, ByteOrder projectByteOrder);

} // namespace MapLink
