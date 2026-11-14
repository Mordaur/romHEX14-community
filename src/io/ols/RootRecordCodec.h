/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "KpArchiveReader.h"

#include <QByteArray>
#include <QString>
#include <QVector>
#include <cstdint>

namespace ols {

struct KpSchema750RootRecord {
    QByteArray serialized;
    QVector<KpSchema750Field> fields;
};

struct KpSchema750Root {
    qsizetype streamOffset = -1;
    qsizetype streamEnd = -1;
    QByteArray serialized;
    QVector<KpSchema750Field> fields;
    QVector<KpSchema750RootRecord> records;
};

// Reads the import-root stream: the three leading Int32s, the 0x42007899 root
// sentinel, the root-record array, then the 0x11883377 archive sentinel and the
// two fields that follow it. Pass expectedArchiveBytes >= 0 to require the
// field after the archive sentinel to equal it (the .kp ZIP length); pass a
// negative value to read it without validating, as the inline .ols container
// uses that slot for its map-object count instead. When archiveMarkerPos is
// non-null it receives the offset of the 0x11883377 sentinel, letting callers
// take the inline map-object stream that starts immediately after it.
bool readRootRecords(const QByteArray &data, qsizetype start, qsizetype limit,
                     uint32_t version, qsizetype expectedArchiveBytes,
                     KpSchema750Root *root, qsizetype *failedAt = nullptr,
                     QString *failedPath = nullptr,
                     qsizetype *archiveMarkerPos = nullptr);

}
