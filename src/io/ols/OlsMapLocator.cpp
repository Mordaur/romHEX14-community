/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "OlsMapLocator.h"
#include "ImportModelCodec.h"
#include "KpArchiveReader.h"
#include "RootRecordCodec.h"

#include <QtEndian>

namespace ols {

namespace {

void setReason(QString *out, const QString &text)
{
    if (out) *out = text;
}

// Build the `[bool +0xa5][int32 count][objects…]` slice that starts at
// `mapStart` (immediately after the M2 sentinel). Bounds by the terminal
// sentinel 0x98728833 when present; the parser stops after the serialized count
// anyway, so an over-long slice is harmless.
bool buildStream(const QByteArray &fileData, qsizetype mapStart, int schema,
                 QByteArray *streamOut, QString *reasonOut)
{
    static const QByteArray kTerminal = QByteArray::fromHex("33887298"); // 0x98728833
    streamOut->clear();
    const qsizetype limit = fileData.size();
    if (mapStart >= limit) {
        setReason(reasonOut, QStringLiteral("map stream starts past end of file"));
        return false;
    }
    qsizetype mapEnd = fileData.indexOf(kTerminal, mapStart);
    if (mapEnd < 0) mapEnd = limit;

    const bool hasFlagByte = schema >= 242;
    const qsizetype countAt = mapStart + (hasFlagByte ? 1 : 0);
    if (countAt + 4 > mapEnd) {
        setReason(reasonOut, QStringLiteral("map stream truncated before its count"));
        return false;
    }
    const uint32_t count = peekU32(fileData, countAt);
    const qsizetype bytes = mapEnd - (countAt + 4);
    if (count == 0 || bytes <= 0 || qsizetype(count) > bytes / 5) {
        setReason(reasonOut,
                  QStringLiteral("implausible map count %1 for %2 remaining bytes")
                      .arg(count).arg(bytes));
        return false;
    }
    if (hasFlagByte) {
        *streamOut = fileData.mid(int(mapStart), int(mapEnd - mapStart));
    } else {
        streamOut->reserve(1 + int(mapEnd - mapStart));
        streamOut->append(char(0));   // synthetic +0xa5 flag for the pre-242 form
        streamOut->append(fileData.mid(int(mapStart), int(mapEnd - mapStart)));
    }
    return true;
}

// Exact walk mirroring LoadMapPackIntoImportModel:
//   metadata -> 3x Int32 -> M1 (0x42007899) -> root-record array -> M2
//   (0x11883377) -> [map-object array]
// The shared codec consumes the metadata and the root stream (the three Int32s,
// M1, the root-record array) and verifies each sentinel at its exact position.
bool positionalWalk(const QByteArray &fileData, int schema, QByteArray *streamOut,
                     QString *reasonOut, qsizetype *streamOffsetOut)
{
    static constexpr uint32_t kArchiveSentinel = 0x11883377u; // M2
    const qsizetype limit = fileData.size();
    // The loader reads the declared-file-size Int32 (header byte 0x14) only
    // from schema 0xf6 (246); below it the metadata stream begins immediately
    // after the 0x14-byte header.
    static constexpr int kDeclaredSizeGate = 0xf6;
    const qsizetype metadataStart = (schema >= kDeclaredSizeGate) ? 0x18 : 0x14;
    if (metadataStart >= limit) {
        setReason(reasonOut, QStringLiteral("file too small for header"));
        return false;
    }

    KpSchema750Metadata metadata;
    qsizetype metadataFailure = 0;
    QString metadataFailurePath;
    if (!readImportModelMetadata(fileData, metadataStart, limit,
                                 static_cast<uint32_t>(schema), &metadata,
                                 &metadataFailure, &metadataFailurePath)) {
        setReason(reasonOut,
                  QStringLiteral("metadata walk failed at %1 (0x%2)")
                      .arg(metadataFailurePath.isEmpty() ? QStringLiteral("<start>")
                                                         : metadataFailurePath)
                      .arg(metadataFailure, 0, 16, QLatin1Char('0')));
        return false;
    }

    KpSchema750Root root;
    qsizetype archiveSentinelAt = -1;
    qsizetype rootFailure = 0;
    QString rootFailurePath;
    if (!readRootRecords(fileData, metadata.streamEnd, limit,
                         static_cast<uint32_t>(schema),
                         /*expectedArchiveBytes=*/-1, &root, &rootFailure,
                         &rootFailurePath, &archiveSentinelAt)) {
        setReason(reasonOut,
                  QStringLiteral("root walk failed at %1 (0x%2)")
                      .arg(rootFailurePath.isEmpty() ? QStringLiteral("<start>")
                                                     : rootFailurePath)
                      .arg(rootFailure, 0, 16, QLatin1Char('0')));
        return false;
    }
    if (archiveSentinelAt < 0 || archiveSentinelAt + 4 > limit
        || peekU32(fileData, archiveSentinelAt) != kArchiveSentinel) {
        setReason(reasonOut, QStringLiteral("did not land on M2 0x%1")
                                 .arg(kArchiveSentinel, 0, 16, QLatin1Char('0')));
        return false;
    }
    if (streamOffsetOut) *streamOffsetOut = archiveSentinelAt + 4;
    return buildStream(fileData, archiveSentinelAt + 4, schema, streamOut, reasonOut);
}

// Bounded marker scan (the pre-oracle heuristic) used only when the positional
// walk rejects the file: try every M2 occurrence in the header/anchor window
// and accept the first slice whose count/length is plausible. Callers surface
// this path as a warning so the heuristic never masks a strict-walk failure.
bool markerScan(const QByteArray &fileData, int schema,
                QByteArray *streamOut, QString *reasonOut,
                qsizetype *streamOffsetOut)
{
    static const QByteArray kSentinel = QByteArray::fromHex("77883311"); // 0x11883377 (M2)
    const qsizetype windowEnd = qMin<qsizetype>(fileData.size(), 0x10000);
    for (qsizetype at = fileData.indexOf(kSentinel, 0x180);
         at >= 0;
         at = fileData.indexOf(kSentinel, at + 1)) {
        if (at + 4 > windowEnd)
            break;
        if (buildStream(fileData, at + 4, schema, streamOut, reasonOut)) {
            if (streamOffsetOut) *streamOffsetOut = at + 4;
            return true;
        }
    }
    setReason(reasonOut,
              QStringLiteral("no plausible M2 marker in the first 64 KiB"));
    return false;
}

} // namespace

bool OlsMapLocator::findMapStream(const QByteArray &fileData, int schema,
                                   QByteArray *streamOut, QString *reasonOut,
                                   qsizetype *streamOffsetOut)
{
    if (!streamOut) {
        setReason(reasonOut, QStringLiteral("no output buffer"));
        return false;
    }
    streamOut->clear();
    if (reasonOut) reasonOut->clear();
    if (streamOffsetOut) *streamOffsetOut = -1;

    // Positional, oracle-faithful walk first.
    QString strictReason;
    if (positionalWalk(fileData, schema, streamOut, &strictReason, streamOffsetOut))
        return true;

    // Bounded marker-scan fallback for schemas the walk does not yet cover.
    // On success `reasonOut` carries the warning (the importer appends it to
    // result.warnings); on failure the authoritative walk reason is reported.
    streamOut->clear();
    if (streamOffsetOut) *streamOffsetOut = -1;
    QString scanReason;
    if (markerScan(fileData, schema, streamOut, &scanReason, streamOffsetOut)) {
        setReason(reasonOut,
                  QStringLiteral("map stream located by marker scan; positional "
                                 "walk failed: %1").arg(strictReason));
        return true;
    }
    setReason(reasonOut,
              QStringLiteral("%1; marker scan failed: %2")
                  .arg(strictReason, scanReason));
    return false;
}

}
