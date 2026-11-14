/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "KpArchiveReader.h"

#include "../../romdata.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>

namespace ols {

// One complete KpMapObjectCodec record from the decompressed `intern` entry.
// The native object has no tagged members: `fields` is consequently the
// authoritative, ordered decode ledger.  `serialized` keeps the corresponding
// bytes available to callers that need fields not projected into MapInfo.
struct KpSchema750MapRecord {
    qsizetype streamOffset = -1;
    qsizetype streamEnd = -1;
    QByteArray serialized;
    QVector<KpSchema750Field> fields;
};

// Parse the decompressed `intern` object stream into MapInfo records. `parseMapObjects`
// is the cumulative schema-750 grammar; `parseMapObjects292` is the separate
// schema-292 branch. `kpParseObjects` routes between them.
QVector<MapInfo> parseMapObjects(const QByteArray &payload, uint32_t baseAddress,
                                 uint32_t romSize,
                                 const QHash<uint32_t, QString> &folderPaths,
                                 QVector<KpSchema750MapRecord> *mapRecords,
                                 QStringList *warnings, uint32_t schemaVersion = 750,
                                 bool requireExact = true);
QVector<MapInfo> parseMapObjects292(const QByteArray &payload, uint32_t baseAddress,
                                    uint32_t romSize,
                                    const QHash<uint32_t, QString> &folderPaths,
                                    QStringList *warnings, bool requireExact = true);
bool readMapObjectRecord(const QByteArray &data, qsizetype start, qsizetype limit,
                         KpSchema750MapRecord *record, uint32_t schemaVersion = 750);

// Parse the decompressed `intern` object stream into MapInfo records. Routes to
// the schema-292 grammar for schema 292 and the cumulative schema-750 grammar
// otherwise, mirroring the importer's per-schema dispatch.
QVector<MapInfo> kpParseObjects(const QByteArray &stream, uint32_t schemaVersion = 750,
                                uint32_t baseAddress = 0, uint32_t romSize = 0,
                                const QHash<uint32_t, QString> &folderPaths = {},
                                QVector<KpSchema750MapRecord> *records = nullptr,
                                QStringList *warnings = nullptr, bool requireExact = true,
                                 qsizetype *consumedOut = nullptr);

}
