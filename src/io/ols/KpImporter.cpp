/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KpImporter.h"

#include "FolderCodec.h"
#include "ImportModelCodec.h"
#include "KpArchiveReader.h"
#include "KpMapObjectCodec.h"
#include "RootRecordCodec.h"
#include "ZipDecompressor.h"

#include <QtEndian>
#include <QHash>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <zlib.h>

namespace ols {

namespace {



// Schema-750 stores its relocation byte stream after the 0x98728833 sentinel
// in the outer KP file. This is native code, not a discovered marker:
// LoadMapPackIntoImportModel at 0x7ff6e29401d2 calls
// CheckSerializedSentinelConstant(0x98728833) immediately before consuming
// the relocation vectors. Each map contributes its value bytes, followed by
// its X-axis bytes and then its Y-axis bytes for genuine two-dimensional
// maps. Preserve offsets on parsed maps so the caller can apply selected data
// without reconstructing these ranges from visible values.
bool attachKpCarriedData(const QByteArray &fileData, QVector<MapInfo> *maps,
                         QByteArray *carriedData, QStringList *warnings,
                         bool zeroRangeUsesCell, bool includeSingletonYAxis)
{
    if (!maps || !carriedData || maps->isEmpty()) return false;

    struct Span { int value = 0, x = 0, y = 0; };
    QVector<Span> spans;
    spans.reserve(maps->size());
    qsizetype total = 0;
    for (const MapInfo &map : *maps) {
        Span span;
        const uint32_t mapStart = map.getSideProp(QStringLiteral("kpMapStart")).toUInt();
        const uint32_t mapEnd = map.getSideProp(QStringLiteral("kpMapEnd")).toUInt();
        const uint32_t kind = map.getSideProp(QStringLiteral("kpKind")).toUInt();
        span.value = mapEnd >= mapStart
            && uint64_t(mapEnd - mapStart) <= uint64_t(std::numeric_limits<int>::max())
            ? int(mapEnd - mapStart) : 0;
        // Schema-750's scalar zero range still occupies one cell in the
        // relocation vector. Earlier schema-597 uses its serialized span.
        if (zeroRangeUsesCell && span.value == 0 && mapStart != 0)
            span.value = qMax(0, map.length);
        if (kind >= 3 && map.getSideProp(QStringLiteral("kpXAxisRawAddress")).toUInt() != 0)
            span.x = qMax(0, map.dimensions.x) * qMax(0, map.xAxis.ptsDataSize);
        if ((kind == 4 || kind == 5)
            && map.getSideProp(QStringLiteral("kpYAxisRawAddress")).toUInt() != 0
            && (includeSingletonYAxis || map.dimensions.y > 1))
            span.y = qMax(0, map.dimensions.y) * qMax(0, map.yAxis.ptsDataSize);
        total += qsizetype(span.value) + span.x + span.y;
        spans.append(span);
    }
    if (total <= 0 || total > fileData.size()) return false;

    static const QByteArray sentinel = QByteArray::fromHex("33887298");
    qsizetype payloadStart = -1;
    for (qsizetype at = fileData.indexOf(sentinel); at >= 0;
         at = fileData.indexOf(sentinel, at + 1)) {
        const qsizetype candidate = at + sentinel.size();
        // The validated schema-750 payload is the complete trailing block.
        // Require this exact boundary so an accidental sentinel never results
        // in writes to the target project.
        if (candidate + total == fileData.size()) {
            payloadStart = candidate;
            break;
        }
    }
    if (payloadStart < 0) {
        if (warnings) warnings->append(KpImporter::tr(
            "KP map-value payload was not found; importing structure only"));
        return false;
    }

    *carriedData = fileData.mid(payloadStart, total);
    auto chooseNativeAxisSignedness = [&](AxisInfo &axis, int count, qsizetype source) {
        if (!axis.hasPtsAddress || count < 2
            || (axis.ptsDataSize != 1 && axis.ptsDataSize != 2
                && axis.ptsDataSize != 4)
            || source < 0
            || source + qsizetype(count) * axis.ptsDataSize > carriedData->size())
            return;

        const auto *bytes = reinterpret_cast<const uchar *>(carriedData->constData());
        auto readValue = [&](int index, bool isSigned) -> double {
            const auto *p = bytes + source + index * axis.ptsDataSize;
            qint64 raw = 0;
            switch (axis.ptsDataSize) {
            case 1: raw = isSigned ? qint64(int8_t(p[0])) : qint64(uint8_t(p[0])); break;
            case 2: {
                const uint16_t v = qFromLittleEndian<uint16_t>(p);
                raw = isSigned ? qint64(int16_t(v)) : qint64(v);
                break;
            }
            case 4: {
                const uint32_t v = qFromLittleEndian<uint32_t>(p);
                raw = isSigned ? qint64(int32_t(v)) : qint64(v);
                break;
            }
            }
            return axis.hasScaling ? raw * axis.scaling.linA + axis.scaling.linB
                                   : double(raw);
        };

        // KpMapObjectCodec calls FUN_7ff6e2427d24 after deserialization. It
        // evaluates both interpretations, sums abs(int(delta)) across each
        // adjacent pair, and selects one only when its total is less than half
        // the other's. Preserve the serialized flag for a tie.
        qint64 variation[2] = {0, 0};
        for (int signedCandidate = 0; signedCandidate <= 1; ++signedCandidate) {
            for (int i = 0; i + 1 < count; ++i) {
                const double delta = readValue(i, signedCandidate)
                    - readValue(i + 1, signedCandidate);
                // Native code truncates the floating-point delta to a 32-bit
                // int before taking its absolute value.
                const int truncatedDelta = int(delta);
                variation[signedCandidate] += std::llabs(qint64(truncatedDelta));
            }
        }
        if (variation[0] * 2 < variation[1])
            axis.ptsSigned = false;
        else if (variation[1] * 2 < variation[0])
            axis.ptsSigned = true;
    };
    qsizetype offset = 0;
    for (int i = 0; i < maps->size(); ++i) {
        MapInfo &map = (*maps)[i];
        const Span &span = spans[i];
        map.setSideProp(QStringLiteral("kpValueOffset"), uint(offset));
        map.setSideProp(QStringLiteral("kpValueLength"), span.value);
        offset += span.value;
        map.setSideProp(QStringLiteral("kpXAxisOffset"), uint(offset));
        map.setSideProp(QStringLiteral("kpXAxisLength"), span.x);
        chooseNativeAxisSignedness(map.xAxis, map.dimensions.x, offset);
        offset += span.x;
        map.setSideProp(QStringLiteral("kpYAxisOffset"), uint(offset));
        map.setSideProp(QStringLiteral("kpYAxisLength"), span.y);
        chooseNativeAxisSignedness(map.yAxis, map.dimensions.y, offset);
        offset += span.y;
    }
    return true;
}

} // namespace

bool KpImporter::extractInternEntry(const QByteArray &fileData,
                                     QByteArray &compressed,
                                     uint32_t &uncompressedSize,
                                     uint16_t &method,
                                     uint32_t &expectedCrc,
                                     qsizetype &archiveStart,
                                     qsizetype &archiveEnd,
                                     QString &err)
{
    static const char pkSig[] = { 'P', 'K', '\x03', '\x04' };
    static const char eocdSig[] = { 'P', 'K', '\x05', '\x06' };
    for (qsizetype localHeader = 0; localHeader + 30 <= fileData.size(); ) {
        const int found = fileData.indexOf(QByteArray(pkSig, 4), localHeader);
        if (found < 0)
            break;
        localHeader = found;
        const auto *h = reinterpret_cast<const uchar *>(fileData.constData() + localHeader);
        const uint16_t entryMethod = qFromLittleEndian<uint16_t>(h + 8);
        const uint32_t entryCrc = qFromLittleEndian<uint32_t>(h + 14);
        const uint32_t csize = qFromLittleEndian<uint32_t>(h + 18);
        const uint32_t usize = qFromLittleEndian<uint32_t>(h + 22);
        const uint16_t fnLen = qFromLittleEndian<uint16_t>(h + 26);
        const uint16_t extraLen = qFromLittleEndian<uint16_t>(h + 28);
        const qsizetype fnStart = localHeader + 30;
        const qsizetype dataStart = fnStart + fnLen + extraLen;
        const qsizetype dataEnd = dataStart + qsizetype(csize);
        if (fnStart + fnLen > fileData.size() || dataEnd > fileData.size()) {
            ++localHeader;
            continue;
        }
        if (QString::fromLatin1(fileData.constData() + fnStart, fnLen)
            != QStringLiteral("intern")) {
            ++localHeader;
            continue;
        }

        // Validate the embedded ZIP through its EOCD and central-directory
        // relation. This identifies the folder-table boundary exactly instead
        // of finding a later sentinel that merely looks like one.
        for (qsizetype eocd = dataEnd; eocd + 22 <= fileData.size(); ) {
            const int eocdFound = fileData.indexOf(QByteArray(eocdSig, 4), eocd);
            if (eocdFound < 0)
                break;
            eocd = eocdFound;
            const uint16_t commentLength = qFromLittleEndian<uint16_t>(
                reinterpret_cast<const uchar *>(fileData.constData() + eocd + 20));
            const qsizetype end = eocd + 22 + commentLength;
            if (end <= fileData.size()) {
                const uint32_t directorySize = peekU32(fileData, eocd + 12);
                const uint32_t directoryOffset = peekU32(fileData, eocd + 16);
                if (localHeader + qsizetype(directoryOffset) + directorySize == eocd) {
                    compressed = fileData.mid(int(dataStart), int(csize));
                    uncompressedSize = usize;
                    method = entryMethod;
                    expectedCrc = entryCrc;
                    archiveStart = localHeader;
                    archiveEnd = end;
                    return true;
                }
            }
            ++eocd;
        }
        ++localHeader;
    }
    err = KpImporter::tr("No validated embedded ZIP entry named 'intern' found");
    return false;
}


// Pre-242 KP map packs (schema < 242) have no ZIP `intern` member: the
// ReadWriteKpInternMapObjectArray stream sits inline after the M2 sentinel
// 0x11883377 as `[int32 count][objects...]`, with NO leading +0xa5 bool (that
// field is introduced at gate 242). The parser always expects the bool, so a
// synthetic zero is prepended. Inline map arrays at schema >= 242 belong to the
// `.ols` path (OlsMapLocator); a `.kp` at >= 242 is ZIP-backed.
bool locateInlineIntern(const QByteArray &fileData, uint32_t schemaVersion,
                        QByteArray *internOut)
{
    if (!internOut || schemaVersion >= 242) return false;
    static const QByteArray kRootMarker = QByteArray::fromHex("99780042"); // 0x42007899
    static const QByteArray kMapMarker  = QByteArray::fromHex("77338811"); // 0x11883377
    static const QByteArray kTerminal   = QByteArray::fromHex("33887298"); // 0x98728833

    const qsizetype root = fileData.indexOf(kRootMarker);
    if (root < 0) return false;
    const qsizetype mapMarker = fileData.indexOf(kMapMarker, root + kRootMarker.size());
    if (mapMarker < 0) return false;
    const qsizetype mapStart = mapMarker + kMapMarker.size();
    if (mapStart + 4 > fileData.size()) return false;

    // Bound to the terminal sentinel when present; the parser stops after the
    // serialized count anyway, so an over-long slice is harmless.
    qsizetype mapEnd = fileData.indexOf(kTerminal, mapStart);
    if (mapEnd < 0) mapEnd = fileData.size();

    const uint32_t count = qFromLittleEndian<uint32_t>(
        reinterpret_cast<const uchar *>(fileData.constData() + mapStart));
    const qsizetype bytes = mapEnd - (mapStart + 4);
    if (count == 0 || bytes <= 0 || qsizetype(count) > bytes / 5) return false;

    QByteArray intern;
    intern.reserve(1 + int(mapEnd - mapStart));
    intern.append(char(0));   // synthetic +0xa5 flag for the pre-242 form
    intern.append(fileData.mid(int(mapStart), int(mapEnd - mapStart)));
    *internOut = intern;
    return true;
}

KpImportResult KpImporter::importFromBytes(const QByteArray &fileData,
                                            uint32_t baseAddress,
                                            uint32_t romSize)
{
    KpImportResult result;

    if (fileData.size() < 24) {
        result.error = KpImporter::tr("File too small for KP header (%1 bytes)")
                           .arg(fileData.size());
        return result;
    }

    static const char magic[] = "WinOLS File";
    uint32_t magicLen = qFromLittleEndian<uint32_t>(
        reinterpret_cast<const uchar *>(fileData.constData()));
    if (magicLen != 11
        || std::memcmp(fileData.constData() + 4, magic, 11) != 0) {
        result.error = KpImporter::tr("Invalid OLS magic header");
        return result;
    }

    result.formatVersion = qFromLittleEndian<uint32_t>(
        reinterpret_cast<const uchar *>(fileData.constData() + 16));
    result.declaredFileSize = qFromLittleEndian<uint32_t>(
        reinterpret_cast<const uchar *>(fileData.constData() + 20));

    if (result.declaredFileSize != static_cast<uint32_t>(fileData.size())) {
        result.warnings.append(
            KpImporter::tr("Header declares file size %1 but actual is %2")
                .arg(result.declaredFileSize)
                .arg(fileData.size()));
    }

    QByteArray compressed;
    uint32_t uncompressedSize = 0;
    uint16_t method = 0;
    uint32_t expectedCrc = 0;
    qsizetype archiveStart = 0;
    qsizetype archiveEnd = 0;
    QString extractErr;

    QByteArray intern;
    bool inlineMode = false;

    if (!extractInternEntry(fileData, compressed, uncompressedSize,
                            method, expectedCrc, archiveStart, archiveEnd, extractErr)) {
        // WinOLS gate 242 switched to the ZIP-backed `intern` member. Below it
        // the map array is stored inline with no ZIP and no +0xa5 flag; locate
        // it by its markers and feed the existing version-parameterised parser
        // (native ReadWriteKpInternMapObjectArray direct path).
        if (locateInlineIntern(fileData, result.formatVersion, &intern)) {
            inlineMode = true;
            result.outerEnvelope = fileData;
        } else if (result.formatVersion >= 6 && result.formatVersion < 242) {
            result.error = KpImporter::tr(
                "Schema-%1 KP file has no ZIP and its inline map array could not "
                "be located").arg(result.formatVersion);
            return result;
        } else {
            result.error = extractErr;
            return result;
        }
    }

    if (!inlineMode) {
        result.outerEnvelope = fileData.left(int(archiveStart));
        result.trailingMetadata = fileData.mid(int(archiveEnd));

        // The file header is exactly 0x18 bytes: after the validated literal,
        // schema version and declared file size, WinOLS invokes
        // ReadWriteKpImportModelMetadata(serializer, importModel + 0x08).
        // For schema 750 its version-gated stream must be completely consumed
        // before the embedded ZIP local header.  Keeping this boundary strict is
        // important: accepting an arbitrary pre-ZIP suffix would make a changed
        // import-model grammar look like a valid map pack.
        if (result.formatVersion == 750) {
            qsizetype metadataFailure = 0;
            QString metadataFailurePath;
            if (!readImportModelMetadata(fileData, 0x18, archiveStart,
                                              result.formatVersion,
                                              &result.metadata, &metadataFailure,
                                              &metadataFailurePath)) {
                result.error = KpImporter::tr(
                    "Schema-750 import-model metadata is invalid at %1 (offset 0x%2)")
                    .arg(metadataFailurePath)
                    .arg(metadataFailure, 0, 16, QLatin1Char('0'));
                return result;
            }
            qsizetype rootFailure = 0;
            QString rootFailurePath;
            if (!readRootRecords(fileData, result.metadata.streamEnd, archiveStart,
                               result.formatVersion, archiveEnd - archiveStart,
                               &result.root, &rootFailure, &rootFailurePath)) {
                result.error = KpImporter::tr(
                    "Schema-750 root stream is invalid at %1 (offset 0x%2)")
                    .arg(rootFailurePath)
                    .arg(rootFailure, 0, 16, QLatin1Char('0'));
                return result;
            }
            if (result.root.streamEnd != archiveStart) {
                result.error = KpImporter::tr(
                    "Schema-750 root stream ends at 0x%1, expected ZIP at 0x%2")
                    .arg(result.root.streamEnd, 0, 16, QLatin1Char('0'))
                    .arg(archiveStart, 0, 16, QLatin1Char('0'));
                return result;
            }
        }

        if (method == 8) {
            QString inflateErr;
            intern = ZipDecompressor::decompress(compressed,
                                                 static_cast<qsizetype>(uncompressedSize),
                                                 &inflateErr);
            if (intern.isEmpty()) {
                result.error = KpImporter::tr("Failed to inflate intern: %1")
                                   .arg(inflateErr);
                return result;
            }
        } else if (method == 0) {
            intern = compressed;
        } else {
            result.error = KpImporter::tr("Unsupported ZIP compression method %1")
                               .arg(method);
            return result;
        }

        if (static_cast<uint32_t>(intern.size()) != uncompressedSize) {
            result.error = KpImporter::tr("Decompressed intern size %1 != declared %2")
                               .arg(intern.size()).arg(uncompressedSize);
            return result;
        }
        const uint32_t actualCrc = ::crc32(
            0L, reinterpret_cast<const Bytef *>(intern.constData()), uInt(intern.size()));
        if (actualCrc != expectedCrc) {
            result.error = KpImporter::tr("Intern CRC-32 0x%1 != declared 0x%2")
                               .arg(actualCrc, 8, 16, QLatin1Char('0'))
                               .arg(expectedCrc, 8, 16, QLatin1Char('0'));
            return result;
        }
    }

    // Folder tree lives in the trailing metadata (after the ZIP), not in
    // `intern` — parse it so maps can be grouped like WinOLS shows them.
    // The pre-242 direct container has no trailing ZIP region, so it is skipped.
    QHash<uint32_t, KpFolder> folders;
    if (inlineMode) {
        // no folder table parsed for the direct container
    } else if (result.formatVersion < 597) {
        folders = parseKpFolderTableLegacy(fileData, archiveEnd, result.formatVersion,
                                           &result.folders, &result.warnings);
    } else if (result.formatVersion < 750) {
        folders = parseKpFolderTable597(fileData, archiveEnd, result.formatVersion,
                                        &result.folders, &result.warnings);
    } else {
        folders = parseKpFolderTable(fileData, archiveEnd, result.formatVersion,
                                     &result.folders, &result.warnings);
    }
    const QHash<uint32_t, QString> folderPaths = resolveKpFolderPaths(folders);

    // WinOLS's schema value is cumulative, not a format-family identifier:
    // each serializer call compares its effective version to its own gate.
    // The current native reader accepts 6 through 834; the portable walk
    // mirrors those gates and verifies that every map record is consumed.
    //
    // ReadWriteKpInternMapObjectArray gate 0xf3 (243): the nested intern
    // reader inherits the parent's effective version only when the outer
    // schema is at least 243.  Below that threshold the default file-reader
    // version (0) applies, so no object-codec gates are active.
    const uint32_t internMapCount = intern.size() >= 5 ? peekU32(intern, 1) : 0;
    const uint32_t effectiveMapVersion = (result.formatVersion < 243) ? 0 : result.formatVersion;

    // ── Schema dispatch: extensibility model ─────────────────────────────
    //
    // WinOLS schemas are CUMULATIVE — each new version adds gates on top of
    // the prior layout, never changes existing field positions.  This means:
    //
    //   • Known schemas (6–834) have tested case entries.
    //   • Unknown schemas (> 834) fall through to the `default` branch,
    //     which runs the cumulative parser with `effectiveMapVersion` clamped
    //     to the maximum known gate set.  New gates added by the unknown
    //     schema are consumed structurally (cursor alignment is maintained)
    //     but their bytes are not projected to romHEX14 fields.
    //
    //   • If a future WinOLS release BREAKS the cumulative model (reorders
    //     fields, changes the binary layout), a new codec branch is needed.
    //     But the cumulative model has held from schema 6 through 834, so
    //     this is considered unlikely.
    //
    //   • Each known schema maps to exactly one of three parsers:
    //       1. parseMapObjects292  — schemas 252–396
    //       2. parseMapObjects  — schemas 245–249, 397–834
    //       3. parseMapObjects  + legacy folder tables — 597+
    //
    //   • Adding support for a new known schema requires:
    //       a) A corpus of .kp files at that schema level
    //       b) Ghidra tracing of the native serializer for any new gates
    //       c) A `case N:` entry here (or let `default` handle it)
    switch (result.formatVersion) {
    case 292:
        result.maps = kpParseObjects(intern, 292, baseAddress, romSize, folderPaths,
                                     nullptr, &result.warnings);
        if (internMapCount > 0 && result.maps.size() != int(internMapCount)) {
            result.error = KpImporter::tr(
                "Schema-292 parser recognized %1 of %2 maps; refusing an "
                "incomplete import rather than guessing the remaining layout")
                .arg(result.maps.size()).arg(internMapCount);
            return result;
        }
        break;
    case 750:
        result.maps = kpParseObjects(intern, 750, baseAddress, romSize, folderPaths,
                                     &result.mapRecords, &result.warnings);
        if (internMapCount > 0 && result.maps.size() != int(internMapCount)) {
            result.error = KpImporter::tr(
                "Schema-750 parser recognized %1 of %2 maps; refusing an "
                "incomplete import rather than guessing the remaining layout")
                .arg(result.maps.size()).arg(internMapCount);
            return result;
        }
        attachKpCarriedData(fileData, &result.maps, &result.carriedData,
                            &result.warnings, true, false);
        break;
    case 597:
        // The map/axis codec reaches the same cumulative gate set as schema
        // 750 through member +0x100 (gate 596).  Its outer/root and folder
        // containers remain version-specific and are intentionally handled
        // outside this shared object walk.
        result.maps = kpParseObjects(intern, 597, baseAddress, romSize, folderPaths,
                                     &result.mapRecords, &result.warnings);
        if (internMapCount > 0 && result.maps.size() != int(internMapCount)) {
            result.error = KpImporter::tr(
                "Schema-597 parser recognized %1 of %2 maps; refusing an "
                "incomplete import rather than guessing the remaining layout")
                .arg(result.maps.size()).arg(internMapCount);
            return result;
        }
        attachKpCarriedData(fileData, &result.maps, &result.carriedData,
                            &result.warnings, false, true);
        break;
    case 503:
    case 479:
    case 440:
    case 397:
    case 396:
    case 372:
    case 356:
    case 330:
    case 315:
    case 290:
    case 288:
    case 264:
    case 252:
    case 249:
    case 245:
        result.maps = kpParseObjects(intern, result.formatVersion, baseAddress, romSize,
                                     folderPaths, &result.mapRecords, &result.warnings);
        if (internMapCount > 0 && result.maps.size() != int(internMapCount)) {
            result.error = KpImporter::tr(
                "Schema-%1 parser recognized %2 of %3 maps; refusing an incomplete import "
                "rather than guessing the remaining layout")
                .arg(result.formatVersion).arg(result.maps.size()).arg(internMapCount);
            return result;
        }
        // These versions predate schema-750's scalar/singleton relocation
        // exceptions; retain their serialized span policy.
        attachKpCarriedData(fileData, &result.maps, &result.carriedData,
                            &result.warnings, false, true);
        break;
    default:
        if (result.formatVersion < 6 || result.formatVersion > 834) {
            result.error = KpImporter::tr(
                "Unsupported KP schema %1: the OLS format accepts schemas 6 through 834")
                .arg(result.formatVersion);
            return result;
        }
        // ReadWriteKpInternMapObjectArray gate 0xf2 (242): schemas below 242 use
        // the direct (non-ZIP) container. The inline stream is `[count][objects]`
        // and is not exact-terminated (trailing folder/metadata follow), so the
        // object walk is run with exact-consumption relaxed.
        if (result.formatVersion < 242) {
            // The nested reader's effective version is not settled by native
            // gate 0xf3 alone, so try the file version and the default (0) and
            // keep whichever decodes the inline array.
            QVector<KpSchema750MapRecord> recs;
            QVector<MapInfo> byFile, byZero;
            QStringList warnFile, warnZero;
            byFile = kpParseObjects(intern, result.formatVersion, baseAddress, romSize,
                                    folderPaths, &recs, &warnFile, false);
            if (byFile.isEmpty())
                byZero = kpParseObjects(intern, 0, baseAddress, romSize,
                                        folderPaths, &recs, &warnZero, false);
            if (!byFile.isEmpty()) {
                result.maps = byFile;
                result.warnings += warnFile;
            } else if (!byZero.isEmpty()) {
                result.maps = byZero;
                result.warnings += warnZero;
            } else {
                result.warnings += warnFile;
                result.warnings += warnZero;
                result.error = KpImporter::tr(
                    "Schema-%1 KP file: inline map array located, but the pre-245 "
                    "object grammar is not yet decoded").arg(result.formatVersion);
                return result;
            }
            result.mapRecords = recs;
            break;
        }
        // An inline (no-ZIP) intern slice may include trailing folder/metadata,
        // so exact consumption cannot be required for it.
        result.maps = kpParseObjects(intern, effectiveMapVersion, baseAddress, romSize,
                                     folderPaths, &result.mapRecords, &result.warnings,
                                     !inlineMode);
        if (internMapCount > 0 && result.maps.size() != int(internMapCount)) {
            result.error = KpImporter::tr(
                "Schema-%1 parser recognized %2 of %3 maps; refusing an incomplete import "
                "rather than guessing the remaining layout")
                .arg(result.formatVersion).arg(result.maps.size()).arg(internMapCount);
            return result;
        }
        attachKpCarriedData(fileData, &result.maps, &result.carriedData,
                            &result.warnings, result.formatVersion >= 750,
                            result.formatVersion < 750);
        break;
    }
    // WinOLS does not list the eHexDump whole-binary placeholder as a map, so
    // drop it here to keep the imported map list at parity with the UI.
    if (!result.maps.isEmpty()) {
        QVector<MapInfo> filtered;
        filtered.reserve(result.maps.size());
        for (const MapInfo &m : result.maps) {
            if (m.type != QStringLiteral("HEXDUMP"))
                filtered.append(m);
        }
        if (filtered.size() != result.maps.size())
            result.maps = filtered;
    }
    result.mapCount = static_cast<uint32_t>(result.maps.size());

    return result;
}

}
