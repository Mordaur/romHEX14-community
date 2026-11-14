/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QString>

namespace ols {

// Locates the inline map-object stream inside an OLS/KP container by walking the
// same byte fields as the WinOLS loader, not by searching for a marker.
//
// The loader's stream order is:
//   import-model metadata -> 3x Int32 -> 0x42007899 (M1)
//     -> root-record array -> 0x11883377 (M2) -> [map-object array...]
//
// The shared codec reads the metadata and the root stream (which contains the
// three Int32s, M1 and the root-record array) and verifies both sentinels at
// their exact stream positions. When that walk rejects the file, a bounded
// marker scan over the header/anchor window is tried as a last resort; a
// success through the fallback is reported through `reasonOut` so the caller
// can raise a visible warning instead of silently downgrading to a heuristic.
//
// The map-object stream itself is:
//   >= 242 : [bool +0xa5 hasZip=0][int32 count][objects...]
//   <  242 : [int32 count][objects...]        (no +0xa5 field)
//
// This class only finds the stream boundary. The object grammar itself lives
// in KpMapObjectCodec (kpParseObjects); nothing here re-implements it.
class OlsMapLocator {
public:
    // On success copies `[bool][int32 count][objects...]` into `streamOut` and
    // returns true. Returns false when neither the positional walk nor the
    // bounded marker scan can produce a plausible stream. When `reasonOut` is
    // non-null it receives a human-readable detail: on failure the positional
    // walk's reason, and on fallback success a warning describing why the walk
    // failed. For schemas below 242 a synthetic zero +0xa5 flag byte is
    // prepended so the shared parser's fixed prefix stays valid.
    static bool findMapStream(const QByteArray &fileData, int schema,
                              QByteArray *streamOut, QString *reasonOut = nullptr,
                               qsizetype *streamOffsetOut = nullptr);
};

}
