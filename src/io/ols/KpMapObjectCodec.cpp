/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KpMapObjectCodec.h"

#include "KpArchiveReader.h"
#include "KpImporter.h"

#include <cmath>
#include <limits>

namespace ols {

namespace {
QString typeFromKpKind(uint32_t kind, int x, int y)
{
    // kind 1 = eHexDump: WinOLS's whole-binary "Hexdump" pseudo-map, not a
    // calibration map. Classified so it can be excluded from the map list.
    if (kind == 1) return QStringLiteral("HEXDUMP");
    if (kind == 2) return QStringLiteral("VALUE");
    if (kind == 5 && x > 1 && y > 1) return QStringLiteral("MAP_INVERSE");
    if (x <= 1 && y <= 1) return QStringLiteral("VALUE");
    if (kind == 3) return QStringLiteral("CURVE");
    if (y <= 1) return QStringLiteral("CURVE");
    return QStringLiteral("MAP");
}

// The map header's second enum (wire +8) is the OLS cell data-type code
// (1/8/9 = u8, 2 = u16 BE, 3 = u16 LE, 4 = u32 BE, 5 = u32 LE, 6/7 = float
// BE/LE, 10..13 = 64-bit).  Project it onto MapInfo::cellDataType so the
// editor honours the pack's byte order instead of the project default; only
// accept codes whose width agrees with the record's element size.
void applyKpCellDataType(MapInfo *map, uint32_t code, int32_t elementSize)
{
    int width = 0;
    switch (code) {
    case 1: case 8: case 9: width = 1; break;
    case 2: case 3: width = 2; break;
    case 4: case 5: case 6: case 7: width = 4; break;
    case 10: case 11: case 12: case 13: width = 8; break;
    default: return;
    }
    if (width != elementSize) return;
    map->cellDataType = code;
    map->cellBigEndian = (code == 2 || code == 4 || code == 6 || code == 10 || code == 12);
}

bool isKpBigEndianDataType(uint32_t code)
{
    return code == 2 || code == 4 || code == 6 || code == 10 || code == 12;
}

bool normalizeKpAddress(uint32_t raw, uint32_t end, uint32_t universalBase,
                        uint32_t projectBase, uint32_t romSize,
                        uint32_t *fileOffset)
{
    if (raw < 0x80 || end <= raw || universalBase == 0
        || universalBase == 0xFFFFFFFF)
        return false;

    const uint64_t dataBytes = uint64_t(end) - uint64_t(raw);
    if (dataBytes == 0 || dataBytes > 64ull * 1024ull * 1024ull)
        return false;

    if (romSize > 0) {
        if (raw < romSize && end <= romSize) {
            *fileOffset = raw;
            return true;
        }
        if (projectBase != 0
            && raw >= projectBase
            && end <= projectBase + uint64_t(romSize)) {
            *fileOffset = raw - projectBase;
            return true;
        }
        if (universalBase == romSize && raw < romSize && end <= romSize) {
            *fileOffset = raw;
            return true;
        }
        if (projectBase != 0
            && universalBase == projectBase + romSize
            && raw >= projectBase
            && end <= universalBase) {
            *fileOffset = raw - projectBase;
            return true;
        }
        // Windowed/universal pack (doc 11): a raw address at or above the
        // declared base with a segment selector in the high byte is a windowed
        // CPU address; its file offset is the low 24 bits when that lands inside
        // the declared window. Reached only after the normal checks failed.
        if (raw >= universalBase && raw >= 0x1000000u) {
            const uint32_t windowed = raw & 0x00FFFFFFu;
            const uint32_t windowedEnd = windowed + (end - raw);
            if (windowed < universalBase && windowedEnd <= universalBase) {
                *fileOffset = windowed;
                return true;
            }
        }
        return false;
    }

    // Debug/import without a ROM loaded: KP files often carry the ROM size as
    // universalBase and store addresses as file offsets.
    if (raw < universalBase && end <= universalBase) {
        *fileOffset = raw;
        return true;
    }
    if (projectBase != 0 && raw >= projectBase && end <= universalBase) {
        *fileOffset = raw - projectBase;
        return true;
    }
    if (raw >= universalBase && raw >= 0x1000000u) {
        const uint32_t windowed = raw & 0x00FFFFFFu;
        const uint32_t windowedEnd = windowed + (end - raw);
        if (windowed < universalBase && windowedEnd <= universalBase) {
            *fileOffset = windowed;
            return true;
        }
    }
    return false;
}

// Axis records use the same address convention as their parent map, but do
// not carry an end/base triplet.  Normalise them directly instead of deriving
// an offset from MapInfo::rawAddress: that field is presentation-oriented and
// may include the project's ECU base even when the KP stores file offsets.
bool normalizeKpAxisAddress(uint32_t raw, int count, int dataSize,
                            uint32_t projectBase, uint32_t romSize,
                            uint32_t *fileOffset)
{
    if (raw == 0 || count <= 0 || dataSize <= 0)
        return false;
    const uint64_t end = uint64_t(raw) + uint64_t(count) * uint64_t(dataSize);
    if (end > 0x100000000ull)
        return false;

    if (romSize == 0) {
        *fileOffset = raw >= projectBase && projectBase != 0
            ? raw - projectBase : raw;
        return true;
    }
    if (end <= romSize) {
        *fileOffset = raw;
        return true;
    }
    if (projectBase != 0 && raw >= projectBase
        && end <= uint64_t(projectBase) + romSize) {
        *fileOffset = raw - projectBase;
        return true;
    }
    return false;
}

// ── Schema-750 axis sub-blocks ────────────────────────────────────────────
// After the main address triplet, kind-3 records carry one axis sub-block
// (X) and kind-4/5 records carry two (X = columns first, then Y = rows).
// Each sub-block is, in order:
//   [u32 len][axis name]            (NOT NUL-terminated in all files)
//   ... padding/flags ...
//   [u32 len][unit]                 (optional; absent on some axes)
//   [double factor][double offset]  (offset pair only when offset != 0)
//   [u32 0|1][u32 axisAddr][u32 1|3][u32 dataSize][u32 0x0A]   <- anchor
//   ... [u32 len][axis id slug][NUL]
// Validated against the issue-#32 TunerPro XDF: 61/61 axis addresses and
// element sizes, 79/79 scale factors once the factor/offset pair rule is
// applied.
struct Kp750Axis {
    uint32_t rawAddr = 0;
    uint32_t dataType = 0;
    int      dataSize = 2;
    int32_t  wireRecordType = 10;
    int32_t  nativeRecordType = 10;
    int      precision = -1;
    QString  name;
    QString  unit;
    double   factor = 0.0;
    double   offset = 0.0;
    // Native +0x58, serialized under gate 264 (doc 12).
    double   preOffset = 0.0;
    // Native +0x7c holds the axis display radix (2/10/16), not a record type
    // (doc 12). Stored in `wireRecordType` below for wire compatibility.
    int      radix = 10;
    // Native +0x80/+0x81; only used by the schema-292 reader, which has no
    // separate block wrapper.
    bool     reverse = false;
    bool     reciprocal = false;
    bool     hasFactor = false;
    bool     pointsSigned = false;
    int      dataSrc = 1;          // +0x60 enum (gate 91)
    QStringList stringValues;      // gate 372 structured-string vector
};
} // namespace

namespace {

// Schema 750 selects every KpAxisDescriptorCodec gate through 750.  This is a
// strictly ordered stream of structured/simple strings, scalar fields, a byte
// vector, and a vector of structured strings; it is not a tagged record.
struct Kp750AxisBlock {
    Kp750Axis descriptor;
    Kp750SerializedString identifier;
    uint32_t structuredNameCount = 0;
    QByteArray byteVector;
    bool flag80 = false;
    bool flag81 = false;
    qsizetype nextAxis = 0;
};

bool parseSchema750AxisBlock(const QByteArray &data, qsizetype start,
                             qsizetype limit, Kp750AxisBlock *out,
                             uint32_t schemaVersion = 750)
{
    if (!out || start < 0 || limit > data.size())
        return false;

    Kp750SerializedString name, unit, identifier;
    qsizetype cursor = 0;
    if (!readKpStructuredStringForVersion(data, start, limit, schemaVersion, &name, &cursor))
        return false;
    if (!readKpStringForVersion(data, cursor, limit, schemaVersion, &unit))
        return false;

    const qsizetype factorPos = unit.end;
    cursor = factorPos + 16;
    if (cursor + 20 + 2 + 8 + 12 + 1 + 4 > limit)
        return false;
    // Native members +0x64/+0x70/+0x74/+0x78/+0x7c.  Only the latter
    // three are projected below; the first and +0x7c are retained in the
    // serialized record rather than restricted to fixture-observed enums.
    const uint32_t address = peekU32(data, cursor + 4);
    const uint32_t type = peekU32(data, cursor + 8);
    const int32_t size = peekI32(data, cursor + 12);
    // Native +0x7c is the axis display radix (2/10/16), not a record type
    // (analysis/winols-audit/12-wire-field-alignment.md).
    const int32_t wireRecordType = peekI32(data, cursor + 16);
    cursor += 20;
    const bool flag80 = data.at(int(cursor)) != 0;     // bool +0x80 (reverse)
    const bool flag81 = data.at(int(cursor + 1)) != 0; // bool +0x81 (reciprocal)
    cursor += 2;
    double axisPreOffset = 0.0;
    if (schemaVersion >= 264) {
        if (cursor + 8 > limit) return false;
        axisPreOffset = peekF64(data, cursor); // raw64 +0x58 (preOffset)
        cursor += 8; // raw64 +0x58
    }
    int32_t precision = -1;
    if (schemaVersion >= 241) {
        if (cursor + 4 > limit) return false;
        precision = peekI32(data, cursor); // +0x68
        cursor += 4;
    }
    // Schema 834 adds +0x8c before the older +0x90 member.
    if (schemaVersion >= 834) {
        if (cursor + 4 > limit) return false;
        cursor += 4; // int +0x8c
    }
    // +0x90 starts at schema 8.
    if (schemaVersion >= 8) {
        if (cursor + 4 > limit) return false;
        cursor += 4;
    }
    bool pointsSigned = false;
    if (schemaVersion >= 12) {
        if (cursor + 1 > limit) return false;
        pointsSigned = data.at(int(cursor)) != 0; // bool +0x82
        ++cursor;
    }
    QByteArray byteVector;
    QStringList stringLabels;
    int dataSrc = 1;
    if (schemaVersion >= 73) {
        if (cursor + 4 > limit) return false;
        const int32_t byteCount = peekI32(data, cursor);
        cursor += 4;
        if (byteCount < 0 || qsizetype(byteCount) > limit - cursor)
            return false;
        byteVector = data.mid(int(cursor), byteCount);
        cursor += byteCount;
    }
    if (schemaVersion >= 77) {
        if (cursor + 4 > limit) return false;
        cursor += 4; // int +0x6c
    }
    if (schemaVersion >= 91) {
        if (cursor + 4 > limit) return false;
        dataSrc = peekI32(data, cursor);   // +0x60 DataSrc
        cursor += 4;
    }
    // Member +0x40 was introduced at serializer gate 354.  Earlier axis
    // descriptors end the fixed part at +0x60 and must not consume an
    // imaginary empty string before the subsequent gated fields.
    if (schemaVersion >= 354) {
        if (!readKpStringForVersion(data, cursor, limit, schemaVersion, &identifier))
            return false;
        cursor = identifier.end;
    } else {
        identifier.start = cursor;
        identifier.end = cursor;
    }
    uint32_t structuredNameCount = 0;
    if (schemaVersion >= 372) {
        if (cursor + 4 > limit) return false;
        const int32_t count = peekI32(data, cursor);
        cursor += 4;
        if (count < 0 || qsizetype(count) > (limit - cursor) / 5) return false;
        for (int32_t index = 0; index < count; ++index) {
            Kp750SerializedString entry;
            if (!readKpStructuredStringForVersion(data, cursor, limit, schemaVersion,
                                                   &entry, &cursor))
                return false;
            stringLabels.append(entry.text);
        }
        structuredNameCount = uint32_t(count);
    }
    if (schemaVersion >= 440) {
        if (cursor + 4 > limit) return false;
        cursor += 4; // +0x88 enum
    }
    if (schemaVersion >= 834) {
        if (cursor + 8 > limit) return false;
        cursor += 8; // int +0x94, int +0x98

        const int32_t wordCount = peekI32(data, cursor);
        cursor += 4;
        if (wordCount < 0 || qsizetype(wordCount) > (limit - cursor) / 4)
            return false;
        cursor += qsizetype(wordCount) * 4; // int vector +0xa0

        const int32_t stringCount = peekI32(data, cursor);
        cursor += 4;
        if (stringCount < 0 || qsizetype(stringCount) > (limit - cursor) / 4)
            return false;
        for (int32_t index = 0; index < stringCount; ++index) {
            Kp750SerializedString entry;
            if (!readKpStringForVersion(data, cursor, limit, schemaVersion, &entry))
                return false;
            cursor = entry.end; // object-pointer vector +0xc8
        }
    }

    Kp750AxisBlock block;
    block.descriptor.rawAddr = address;
    block.descriptor.dataType = type;
    block.descriptor.dataSize = size;
    block.descriptor.wireRecordType = wireRecordType;
    block.descriptor.nativeRecordType = wireRecordType;
    block.descriptor.radix = (wireRecordType == 2 || wireRecordType == 10
                              || wireRecordType == 16) ? wireRecordType : 10;
    block.descriptor.name = name.text;
    block.descriptor.unit = unit.text;
    block.descriptor.factor = peekF64(data, factorPos);
    block.descriptor.offset = peekF64(data, factorPos + 8);
    block.descriptor.preOffset = axisPreOffset;
    block.descriptor.hasFactor = true;
    block.descriptor.precision = precision;
    block.descriptor.pointsSigned = pointsSigned;
    block.descriptor.dataSrc = dataSrc;
    block.descriptor.stringValues = stringLabels;
    block.identifier = identifier;
    block.structuredNameCount = structuredNameCount;
    block.byteVector = byteVector;
    block.flag80 = flag80;
    block.flag81 = flag81;
    block.nextAxis = cursor;
    *out = block;
    return true;
}

} // namespace

// Field-complete ledger for KpMapObjectCodec at effective serializer version
// 750.  This follows the same call order as the native routine; the separate
// MapInfo projection below deliberately stays small, while this record keeps
// every field required to reproduce later WinOLS import decisions.
bool readMapObjectRecord(const QByteArray &data, qsizetype start, qsizetype limit,
                        KpSchema750MapRecord *record, uint32_t schemaVersion)
{
    if (!record || start < 0 || start >= limit || limit > data.size())
        return false;
    record->streamOffset = start;
    record->fields.clear();
    KpArchiveReader reader(data, start, limit, &record->fields);
    const QString map = QStringLiteral("mapObject");
    auto axis = [&](const QString &path) -> bool {
        if (!reader.structuredString(kp750Path(path, 0))
            || !reader.string(kp750Path(path, 0x38))
            || !reader.raw(kp750Path(path, 0x48), 8)
            || !reader.raw(kp750Path(path, 0x50), 8)
            || !reader.uint32(kp750Path(path, 0x64), KpSchema750Field::Type::Enum32)
            || !reader.int32(kp750Path(path, 0x70))
            || !reader.uint32(kp750Path(path, 0x74), KpSchema750Field::Type::Enum32)
            || !reader.int32(kp750Path(path, 0x78))
            || !reader.int32(kp750Path(path, 0x7c))
            || !reader.boolean(kp750Path(path, 0x80))
            || !reader.boolean(kp750Path(path, 0x81))
            || !reader.raw(kp750Path(path, 0x58), 8)
            || !reader.int32(kp750Path(path, 0x68))
            // Schema 834 adds +0x8c before the (gate 8) +0x90 member.
            || (schemaVersion >= 834 && !reader.int32(kp750Path(path, 0x8c)))
            || !reader.int32(kp750Path(path, 0x90))
            || !reader.boolean(kp750Path(path, 0x82))
            || !readByteVector(reader, kp750Path(path, 0x168))
            || !reader.int32(kp750Path(path, 0x6c))
            || !reader.uint32(kp750Path(path, 0x60), KpSchema750Field::Type::Enum32)
            || !reader.string(kp750Path(path, 0x40)))
            return false;

        if (schemaVersion >= 372) {
            const QString vectorPath = kp750Path(path, 0x190);
            const int vector = reader.beginVector(vectorPath);
            int32_t count = 0;
            if (!reader.count(vectorPath + QStringLiteral(".count"), &count))
                return false;
            for (int32_t index = 0; index < count; ++index) {
                if (!reader.structuredString(vectorPath + QStringLiteral("[%1]").arg(index)))
                    return false;
            }
            reader.endVector(vector);
        }
        if (schemaVersion >= 440
            && !reader.uint32(kp750Path(path, 0x88), KpSchema750Field::Type::Enum32))
            return false;
        if (schemaVersion >= 834) {
            // Gate 834 axis tail: +0x94/+0x98 ints, +0xa0 int vector, +0xc8
            // object-pointer (string) vector.
            if (!reader.int32(kp750Path(path, 0x94))
                || !reader.int32(kp750Path(path, 0x98))
                || !readInt32Vector(reader, kp750Path(path, 0xa0)))
                return false;
            const QString objectVector = kp750Path(path, 0xc8);
            const int vector = reader.beginVector(objectVector);
            int32_t count = 0;
            if (!reader.count(objectVector + QStringLiteral(".count"), &count))
                return false;
            for (int32_t index = 0; index < count; ++index) {
                if (!reader.string(objectVector + QStringLiteral("[%1]").arg(index)))
                    return false;
            }
            reader.endVector(vector);
        }
        return true;
    };

    if (!reader.raw(kp750Path(map, 0x1a0), 1)
        || !reader.int32(kp750Path(map, 0x90))
        || !reader.structuredString(kp750Path(map, 0x208))
        || !reader.raw(kp750Path(map, 0), 1)
        || !reader.structuredString(kp750Path(map, 8))
        || !reader.uint32(kp750Path(map, 0x48), KpSchema750Field::Type::Enum32)
        || !reader.uint32(kp750Path(map, 0x94), KpSchema750Field::Type::Enum32)
        || !reader.uint32(kp750Path(map, 0x98), KpSchema750Field::Type::Enum32)
        || !reader.int32(kp750Path(map, 0xa0))
        || !reader.int32(kp750Path(map, 0xa4))
        || !reader.int32(kp750Path(map, 0x54))
        || !reader.string(kp750Path(map, 0x40))
        || (schemaVersion >= 298 && !reader.int32(kp750Path(map, 0x58)))
        || (schemaVersion >= 299 && !reader.int32(kp750Path(map, 0x11c)))
        || !reader.int32(kp750Path(map, 0x5c))
        || !reader.boolean(kp750Path(map, 0x50))
        || !reader.uint32(kp750Path(map, 0xc0)))
        return false;
    if (schemaVersion >= 300) {
        for (uint32_t offset = 0xd0; offset <= 0xf8; offset += 8) {
            if (!reader.raw(kp750Path(map, offset), 8)) return false;
        }
    }
    for (uint32_t index = 0; index < 6; ++index) {
        if (!reader.float64(map + QStringLiteral(".floatPlaceholder[%1]").arg(index)))
            return false;
    }
    if (!reader.boolean(kp750Path(map, 0x104))
        || !reader.boolean(kp750Path(map, 0x105))
        || !reader.boolean(kp750Path(map, 0x106))
        || !reader.boolean(kp750Path(map, 0x107))
        || !reader.int32(kp750Path(map, 0x114))
        || !reader.int32(kp750Path(map, 0x118))
        || !reader.raw(kp750Path(map, 0x18c), 8)
        || !reader.int32(kp750Path(map, 0x198)))
        return false;

    const QString properties = kp750Path(map, 0x240);
    if (!reader.string(kp750Path(properties, 0))
        || !reader.string(kp750Path(properties, 8))
        || !reader.raw(kp750Path(properties, 0x10), 8)
        || !reader.raw(kp750Path(properties, 0x18), 8)
        || !reader.int32(kp750Path(properties, 0x38))
        || !reader.int32(kp750Path(properties, 0x48))
        || !reader.int32(kp750Path(properties, 0x4c))
        || !reader.raw(kp750Path(properties, 0x20), 8)
        || !reader.int32(kp750Path(properties, 0x3c))
        || !reader.int32(kp750Path(properties, 0x28))
        || !reader.int32(kp750Path(properties, 0x2c))
        || !reader.int32(kp750Path(properties, 0x30))
        || !reader.uint32(kp750Path(properties, 0x34), KpSchema750Field::Type::Enum32)
        || !axis(kp750Path(map, 0x290))
        || !axis(kp750Path(map, 0x450)))
        return false;

    if (!reader.boolean(kp750Path(map, 0x109))
        || !reader.boolean(kp750Path(map, 0x184))
        || !reader.uint32(kp750Path(map, 0x188))
        || !reader.int32(kp750Path(map, 0x17c))
        || !reader.int32(kp750Path(map, 0x180))
        || !reader.int32(kp750Path(map, 0x4c))
        || !reader.boolean(kp750Path(map, 0x120))
        || !reader.boolean(kp750Path(map, 0x121))
        || !reader.raw(kp750Path(map, 0x128), 8)
        || !reader.raw(kp750Path(map, 0x130), 8)
        || !reader.int32(kp750Path(map, 0x138))
        || !reader.boolean(kp750Path(map, 0x13c))
        || !reader.raw(kp750Path(map, 0x140), 8)
        || !reader.raw(kp750Path(map, 0x148), 8)
        || !reader.raw(kp750Path(map, 0x150), 8)
        || !reader.int32(kp750Path(map, 0x160))
        || !reader.raw(kp750Path(map, 0x158), 8)
        || !reader.boolean(kp750Path(map, 0x164))
        || !reader.boolean(kp750Path(map, 0x165))
        || !reader.boolean(kp750Path(map, 0x166))
        || !reader.int32(kp750Path(map, 0x194))
        || !reader.uint32(kp750Path(map, 0x168), KpSchema750Field::Type::Enum32)
        || !reader.raw(kp750Path(map, 0x16c), 16)
        || !reader.int32(kp750Path(map, 0xa8))
        || !reader.uint32(kp750Path(map, 0xc4))
        || !reader.uint32(kp750Path(map, 200))
        || !reader.int32(kp750Path(map, 0xac))
        || (schemaVersion >= 476 && !reader.int32(kp750Path(map, 0x1ac))))
        return false;
    if (schemaVersion >= 476) {
        if (!readInt32Vector(reader, kp750Path(map, 0x1b8)))
            return false;
        const QString objectVector = kp750Path(map, 0x1e0);
        const int vector = reader.beginVector(objectVector);
        int32_t count = 0;
        if (!reader.count(objectVector + QStringLiteral(".count"), &count)) return false;
        for (int32_t index = 0; index < count; ++index) {
            if (!reader.string(objectVector + QStringLiteral("[%1]").arg(index))) return false;
        }
        reader.endVector(vector);
    }
    if (schemaVersion >= 834 && !reader.int32(kp750Path(map, 0x1b0)))
        return false;
    if (schemaVersion >= 503
        && (!reader.uint32(kp750Path(map, 0xb0))
            || !reader.raw(kp750Path(map, 0xb8), 8)))
        return false;
    if (schemaVersion >= 596 && !reader.uint32(kp750Path(map, 0x100)))
        return false;
    if (!reader.good())
        return false;

    record->streamEnd = reader.position();
    record->serialized = data.mid(int(start), int(record->streamEnd - start));
    return true;
}

// ── Native schema-750 map-object walk ──────────────────────────────────────
// The `intern` payload starts with KpInternMapObjectArray +0xA5 (bool) and a
// count.  Each following item is the cumulative KpMapObjectCodec stream.  Do
// not use the former zero-prefix/fixed-tail framer here: those bytes happened
// to align on the original corpus but are ordinary version-gated fields.
QVector<MapInfo> parseMapObjects(
    const QByteArray &payload, uint32_t baseAddress, uint32_t romSize,
    const QHash<uint32_t, QString> &folderPaths,
    QVector<KpSchema750MapRecord> *mapRecords, QStringList *warnings,
    uint32_t schemaVersion, bool requireExact, qsizetype *consumedOut)
{
    QVector<MapInfo> maps;
    if (consumedOut) *consumedOut = -1;
    if (mapRecords) mapRecords->clear();
    const qsizetype sz = payload.size();
    if (sz < 5 || payload.at(0) != '\0')
        return maps;
    const uint32_t mapCount = peekU32(payload, 1);
    if (mapCount == 0 || mapCount > uint32_t((sz - 5) / 5))
        return maps;

    auto fail = [&](uint32_t index, const QString &reason) {
        if (warnings) {
            warnings->append(KpImporter::tr(
                "schema-750 object %1: %2").arg(index).arg(reason));
        }
        maps.clear();
        if (mapRecords) mapRecords->clear();
    };

    qsizetype cursor = 5;
    maps.reserve(int(mapCount));
    for (uint32_t index = 0; index < mapCount; ++index) {
        const qsizetype objectStart = cursor;
        auto skip = [&](qsizetype bytes, const QString &what) -> bool {
            if (bytes < 0 || cursor + bytes > sz) {
                fail(index, QStringLiteral("truncated %1").arg(what));
                return false;
            }
            cursor += bytes;
            return true;
        };
        auto readWordVector = [&](const QString &what, uint32_t *countOut,
                                  QVector<int32_t> *valuesOut = nullptr) -> bool {
            if (cursor + 4 > sz) {
                fail(index, QStringLiteral("truncated %1 count").arg(what));
                return false;
            }
            const uint32_t count = peekU32(payload, cursor);
            cursor += 4;
            if (count > uint32_t((sz - cursor) / 4)) {
                fail(index, QStringLiteral("invalid %1 count").arg(what));
                return false;
            }
            if (valuesOut) {
                valuesOut->reserve(int(count));
                for (uint32_t i = 0; i < count; ++i)
                    valuesOut->append(peekI32(payload, cursor + qsizetype(i) * 4));
            }
            cursor += qsizetype(count) * 4;
            if (countOut) *countOut = count;
            return true;
        };
        auto readObjectStringVector = [&](uint32_t *countOut,
                                           QStringList *valuesOut = nullptr) -> bool {
            if (cursor + 4 > sz) {
                fail(index, QStringLiteral("truncated object-string vector count"));
                return false;
            }
            const uint32_t count = peekU32(payload, cursor);
            cursor += 4;
            if (count > uint32_t((sz - cursor) / 4)) {
                fail(index, QStringLiteral("invalid object-string vector count"));
                return false;
            }
            for (uint32_t item = 0; item < count; ++item) {
                Kp750SerializedString value;
                if (!readSchema750String(payload, cursor, sz, &value)) {
                    fail(index, QStringLiteral("invalid object-string vector value"));
                    return false;
                }
                cursor = value.end;
                if (valuesOut) valuesOut->append(value.text);
            }
            if (countOut) *countOut = count;
            return true;
        };

        // Ghidra: KpMapObjectCodec::prefix fields introduced at serializer
        // gates 268 and 282.
        //   +0x1A0 = per-record `marker` byte (WinOLS SMP property "marker",
        //            analysis/winols-audit/01-map-property-codec.md §2.3).
        //   +0x90  = linked-map selector/operator: -1 = unlinked,
        //            0..mapCount-1 = linked map, 2xxxxxxx/1xxxxxxx = user X/Y
        //            axis operand (analysis/winols-audit/06 §2).
        uint8_t markerByte = 0;
        int32_t mapLink = -1;
        if (schemaVersion >= 268) {
            if (cursor + 1 > sz) {
                fail(index, QStringLiteral("truncated map marker"));
                return maps;
            }
            markerByte = uint8_t(payload.at(int(cursor)));
            cursor += 1;
        }
        if (schemaVersion >= 282) {
            if (cursor + 4 > sz) {
                fail(index, QStringLiteral("truncated map link operator"));
                return maps;
            }
            mapLink = peekI32(payload, cursor);
            cursor += 4;
        }
        Kp750SerializedString ignoredFirst;
        qsizetype structuredEnd = 0;
        if (schemaVersion >= 287) {
            if (!readKpStructuredStringForVersion(payload, cursor, sz, schemaVersion,
                                                  &ignoredFirst, &structuredEnd)) {
                fail(index, QStringLiteral("invalid first structured string"));
                return maps;
            }
            cursor = structuredEnd;
        }
        // Ghidra: gate 93 (native `byte bResizePriority` at +0x5D). Not
        // projected — consumed to keep cursor aligned.
        if (schemaVersion >= 93 && !skip(1, QStringLiteral("map raw byte")))
            return maps;
        Kp750SerializedString displayName;
        if (!readKpStructuredStringForVersion(payload, cursor, sz, schemaVersion,
                                              &displayName, &structuredEnd)) {
            fail(index, QStringLiteral("invalid display structured string"));
            return maps;
        }
        cursor = structuredEnd;
        // Non-gated 20-byte prefix: SerializeInt64FromAddress(+0x48) [4 bytes]
        // + Int32(+0x94) + Int32(+0x98) + Int32(+0xa0) + Int32(+0xa4).
        if (cursor + 20 > sz) {
            fail(index, QStringLiteral("truncated map member prefix"));
            return maps;
        }
        const uint32_t kind = peekU32(payload, cursor);
        const uint32_t constant2 = peekU32(payload, cursor + 4);
        const uint32_t subtype = peekU32(payload, cursor + 8);
        const int32_t elementSize = peekI32(payload, cursor + 12);
        const int32_t wireRecordType = peekI32(payload, cursor + 16);
        cursor += 20;
        // Gate 80 (0x50): Int32 +0x54 then the +0x40 string. Below 80 both are
        // absent (native sets +0x40 empty / +0x54 zero) — corpus-confirmed on
        // schemas 79/86/88.
        uint32_t folderId = 0;
        Kp750SerializedString technicalId;
        technicalId.start = cursor;
        technicalId.end = cursor;
        if (schemaVersion >= 80) {
            if (cursor + 4 > sz) {
                fail(index, QStringLiteral("truncated map +0x54"));
                return maps;
            }
            folderId = peekU32(payload, cursor); // +0x54
            cursor += 4;
            if (!readKpStringForVersion(payload, cursor, sz, schemaVersion, &technicalId)) {
                fail(index, QStringLiteral("invalid technical identifier"));
                return maps;
            }
            cursor = technicalId.end;
        }
        // Version-gated members: +0xC0 (gate 123), +0x5c (gate 94), +0x50
        // (gate 74), +0x58 (gate 298), +0x11c (gate 299).
        const qsizetype c0Bytes = (schemaVersion >= 123) ? 4 : 0;
        const qsizetype c5cBytes = (schemaVersion >= 94) ? 4 : 0;
        const qsizetype b50Bytes = (schemaVersion >= 74) ? 1 : 0;
        const qsizetype versionedPrefixBytes = c5cBytes + b50Bytes + c0Bytes
            + (schemaVersion >= 298 ? 4 : 0) + (schemaVersion >= 299 ? 4 : 0);
        if (cursor + versionedPrefixBytes > sz) {
            fail(index, QStringLiteral("truncated map versioned prefix"));
            return maps;
        }
        if (schemaVersion >= 298) cursor += 4; // +0x58
        // +0x11C (gate 299) has no confirmed semantics (doc 07 A7 marks the
        // old "precision" guess as unverified); consumed structurally only.
        if (schemaVersion >= 299) cursor += 4; // +0x11c
        cursor += c5cBytes; // +0x5c (gate 94)
        const bool boolAt50 = b50Bytes && payload.at(int(cursor)) != 0; // +50 (gate 74)
        cursor += b50Bytes; // +50
        cursor += c0Bytes; // +C0 (gate 123)
        // Native KpMapObjectCodec double-block shapes (IDA sub_426A90):
        //   >=300 : 6 raw64 (+0xD0..+0xF8) + 6 extra fields  -> 96 B
        //   67-299: 6 fields                                 -> 48 B
        //   66    : 2 fields                                 -> 16 B
        //   59-65 : no fields                                ->  0 B
        //   <59   : 2 int32                                  ->  8 B
        // The 67+ shapes are corpus-verified.  The older branches mirror the
        // native code path verbatim; they only activate below the observed
        // corpus range (oldest real file seen is schema 79), so they cannot be
        // validated against a WinOLS fixture yet.
        qsizetype doubleBlockBytes = 8;
        if (schemaVersion >= 300)     doubleBlockBytes = 96;
        else if (schemaVersion >= 67) doubleBlockBytes = 48;
        else if (schemaVersion >= 66) doubleBlockBytes = 16;
        else if (schemaVersion >= 59) doubleBlockBytes = 0;
        if (!skip(doubleBlockBytes, QStringLiteral("map double block"))
            || cursor + 24 > sz) {
            if (cursor <= sz) fail(index, QStringLiteral("truncated map core"));
            return maps;
        }
        // KpMapObjectCodec wire order confirmed in analysis/winols-audit/
        // 10-flag-wire-semantics.md: 4 consecutive bytes = bKehrwert,
        // bVorzeichen, bDelta, bProzent (map +0x104..+0x107).
        const bool reciprocal = payload.at(int(cursor)) != 0; // +104 / bKehrwert
        const bool viewDifference = payload.at(int(cursor + 2)) != 0; // +106 / bDelta
        const bool viewPercent = payload.at(int(cursor + 3)) != 0; // +107 / bProzent
        const bool dataSigned = payload.at(int(cursor + 1)) != 0; // +105 / bVorzeichen
        cursor += 4; // +104..+107
        const int32_t wireColumns = peekI32(payload, cursor);
        const int32_t rows = peekI32(payload, cursor + 4);
        // Native `Nachkommastellen` (decimal places) is +0x198 (doc 01
        // CONFIRMED); it follows +0x18C in the unconditional record core.
        const int32_t displayPrecision = peekI32(payload, cursor + 16);
        cursor += 8 + 8 + 4; // dimensions, raw +18C, +198
        // KpMapObjectCodec applies this sole dimension normalization after
        // deserializing both axis descriptors.  It does not impose the old
        // importer-specific 999 limit and it does not clamp the Y member.
        const int32_t columns = wireColumns > 0x4000 ? 0x4000 : wireColumns;

        Kp750SerializedString propertyName, unit;
        if (!readKpStringForVersion(payload, cursor, sz, schemaVersion, &propertyName)
            || !readKpStringForVersion(payload, propertyName.end, sz, schemaVersion, &unit)) {
            fail(index, QStringLiteral("invalid map properties strings"));
            return maps;
        }
        cursor = unit.end;
        const qsizetype propertyBytes = 16 + 12
            + (schemaVersion >= 264 ? 8 : 0)
            + (schemaVersion >= 61 ? 4 : 0)
            + (schemaVersion >= 105 ? 16 : 0);
        if (cursor + propertyBytes > sz) {
            fail(index, QStringLiteral("truncated map properties"));
            return maps;
        }
        const double factor = peekF64(payload, cursor);
        const double offset = peekF64(payload, cursor + 8);
        const uint32_t mapStart = peekU32(payload, cursor + 16);
        const uint32_t mapEnd = peekU32(payload, cursor + 20);
        const uint32_t mapBase = peekU32(payload, cursor + 24);
        // Native member +0x260: gate 264 raw64 — extra map-scaling double
        // compared by WinOLS duplicate detection alongside factor and offset.
        const double scaleExtra = schemaVersion >= 264
            ? peekF64(payload, cursor + 28) : 0.0;
        cursor += propertyBytes;
        Kp750AxisBlock axisX, axisY;
        if (!parseSchema750AxisBlock(payload, cursor, sz, &axisX, schemaVersion)
            || !parseSchema750AxisBlock(payload, axisX.nextAxis, sz, &axisY, schemaVersion)) {
            fail(index, QStringLiteral("invalid axis descriptor"));
            return maps;
        }
        const qsizetype tailStart = axisY.nextAxis;
        cursor = tailStart;
        // Ghidra: KpMapObjectCodec tail — fields after the axis descriptor
        // pair but before the word/string vectors.  Each gate was confirmed
        // by single-stepping the native serializer; their bytes are always
        // zero in schema-750 production files (reserved/forward-compat).
        // Consumed structurally to keep cursor aligned with native codec.
        // bOriginal is the first byte of the gate-58 blob (map +0x109, doc 12).
        const bool bOriginal = schemaVersion >= 58 && cursor < sz
            && payload.at(int(cursor)) != 0;
        // Post-axis gates are ordered 58(1), 68(1), 90(4), 9(8), 49(22)...
        const qsizetype postAxisStart = cursor;
        // +0x17C (gate 9) = bits per packed group for DataOrg 8/9 bit maps;
        // observed value 1.  It follows the gate-58/68/90 fields.
        qsizetype bitsPerRowAt = cursor;
        if (schemaVersion >= 58) bitsPerRowAt += 1;
        if (schemaVersion >= 68) bitsPerRowAt += 1;
        if (schemaVersion >= 90) bitsPerRowAt += 4;
        const int bitsPerRow = (schemaVersion >= 9 && bitsPerRowAt + 4 <= sz)
            ? qMax(1, peekI32(payload, bitsPerRowAt)) : 1;
        // Gate 49 block: +0x4C ViewMode is the first Int32 (after 58/68/90/9).
        const int viewModeWire = (schemaVersion >= 49 && postAxisStart + 18 <= sz)
            ? qMax(0, peekI32(payload, postAxisStart + 14)) : 0;
        const qsizetype postAxisBytes =
              (schemaVersion >= 58 ? 1 : 0)
            + (schemaVersion >= 68 ? 1 : 0)
            + (schemaVersion >= 90 ? 4 : 0)
            + (schemaVersion >= 9  ? 8 : 0)
            + (schemaVersion >= 49 ? 22 : 0)
            + (schemaVersion >= 51 ? 44 : 0);
        if (!skip(postAxisBytes,
                  QStringLiteral("post-axis v9-v90/v49/v51-v55")))
            return maps;
        // These calls occur in native source order rather than numeric gate
        // order.  Keeping the individual gates avoids shifting all later
        // records in schema 315/330/356/372 streams.
        if (schemaVersion >= 315 && !skip(4, QStringLiteral("post-axis v315")))
            return maps;
        if (schemaVersion >= 383 && !skip(20, QStringLiteral("post-axis v383")))
            return maps;
        int skipBytes = 0;
        if (schemaVersion >= 329) {
            skipBytes = peekI32(payload, cursor);      // +0xA8 SkipBytes
            if (!skip(4, QStringLiteral("post-axis v329")))
                return maps;
        }
        if (schemaVersion >= 346 && !skip(8, QStringLiteral("post-axis v346")))
            return maps;
        int lineSkipBytes = 0;
        if (schemaVersion >= 395) {
            lineSkipBytes = peekI32(payload, cursor);  // +0xAC LineSkipBytes
            if (!skip(4, QStringLiteral("post-axis v395")))
                return maps;
        }
        if (schemaVersion >= 476
            && !skip(4, QStringLiteral("post-axis v476 integer")))
            return maps;
        uint32_t wordVectorCount = 0;
        uint32_t stringVectorCount = 0;
        QVector<int32_t> wordValues;
        QStringList stringValues;
        if ((schemaVersion >= 476
                && (!readWordVector(QStringLiteral("post-axis word vector"),
                                    &wordVectorCount, &wordValues)
                    || !readObjectStringVector(&stringVectorCount, &stringValues)))
            || (schemaVersion >= 834
                && !skip(4, QStringLiteral("post-axis v834 integer")))
            || (schemaVersion >= 503
                && !skip(12, QStringLiteral("post-axis v503")))
            || (schemaVersion >= 596
                && !skip(4, QStringLiteral("post-axis v596"))))
            return maps;
        const qsizetype objectEnd = cursor;

        KpSchema750MapRecord nativeRecord;
        if (schemaVersion >= 439) {
            if (!readMapObjectRecord(payload, objectStart, sz, &nativeRecord, schemaVersion)) {
                fail(index, QStringLiteral("field ledger parse failed"));
                return maps;
            }
            if (nativeRecord.streamEnd != objectEnd) {
                fail(index, QStringLiteral("field ledger ends 0x%1, parser ends 0x%2")
                     .arg(nativeRecord.streamEnd, 0, 16).arg(objectEnd, 0, 16));
                return maps;
            }
        }

        const int dx = kind == 2 ? 1 : columns;
        const int dy = kind == 3 ? 1 : (kind == 2 ? 1 : rows);
        const bool validProjectionShape = dx > 0 && dy > 0 && elementSize >= 0;
        const uint64_t logicalLength = validProjectionShape
            ? uint64_t(dx) * uint64_t(dy) * uint64_t(elementSize) : 0;
        const bool positiveSpan = mapEnd > mapStart
            && validProjectionShape && uint64_t(mapEnd - mapStart) == logicalLength;
        const bool zeroSpan = mapStart != 0 && mapEnd == mapStart;
        // Keep the serialized value intact.  Coercing an unknown native type
        // to 10 makes an unsupported record look like a valid 64-bit record.
        const int32_t nativeRecordType = wireRecordType;

        MapInfo map;
        map.name = displayName.text;
        map.id = technicalId.text;
        map.markerPos = int(markerByte);   // WinOLS +0x1A0 `marker` byte
        map.mapLink = mapLink;             // WinOLS +0x90 linked-map selector
        map.ignoreScaling = bOriginal;     // WinOLS +0x109 identity scaling
        map.skipBytes = qMax(0, skipBytes);
        map.lineSkipBytes = qMax(0, lineSkipBytes);
        map.bitsPerRow = qMax(1, bitsPerRow);
        map.viewMode = viewModeWire;
        map.rightWindow = int(constant2);
        for (int i = 0; i < qMin(wordValues.size(), stringValues.size()); ++i)
            map.valueNames.append({qint64(wordValues[i]), stringValues[i]});
        map.description = !ignoredFirst.text.isEmpty() ? ignoredFirst.text
                          : ((propertyName.text != displayName.text) ? propertyName.text : QString());
        map.type = typeFromKpKind(kind, dx, dy);
        map.dataSize = elementSize;
        map.dimensions = { dx, dy };
        map.linkConfidence = 100;
        map.columnMajor = false;
        map.dataSigned = dataSigned;
        map.viewDifference = viewDifference;
        map.viewPercent = viewPercent;
        // Native +0xA4 (read as wireRecordType) is the display radix, not a
        // record type (doc 12); normalize to the accepted values.
        map.displayRadix = (wireRecordType == 2 || wireRecordType == 10
                            || wireRecordType == 16) ? wireRecordType : 10;
        map.olsUniversalBase = mapBase;
        map.setSideProp(QStringLiteral("kpMapOriginal"), bOriginal);
        map.length = positiveSpan && mapEnd - mapStart <= uint32_t(std::numeric_limits<int>::max())
            ? int(mapEnd - mapStart)
            : (logicalLength <= uint64_t(std::numeric_limits<int>::max())
                ? int(logicalLength) : 0);
        applyKpCellDataType(&map, subtype, elementSize);
        map.setSideProp(QStringLiteral("kpSchemaVersion"), schemaVersion);
        map.setSideProp(QStringLiteral("kpInternRecordStart"), objectStart);
        map.setSideProp(QStringLiteral("kpInternRecordEnd"), objectEnd);
        map.setSideProp(QStringLiteral("kpKind"), kind);
        map.setSideProp(QStringLiteral("kpSubtype"), subtype);
        map.setSideProp(QStringLiteral("kpRecordTypeWire"), wireRecordType);
        map.setSideProp(QStringLiteral("kpRecordType"), nativeRecordType);
        map.setSideProp(QStringLiteral("kpWireColumns"), wireColumns);
        map.setSideProp(QStringLiteral("kpNativeColumns"), columns);
        map.setSideProp(QStringLiteral("kpTechnicalId"), technicalId.text);
        map.setSideProp(QStringLiteral("kpMapIdentifier"), technicalId.text);
        map.setSideProp(QStringLiteral("kpMapFactor"), factor);
        map.setSideProp(QStringLiteral("kpMapOffset"), offset);
        map.setSideProp(QStringLiteral("kpMapScaleExtra"), scaleExtra);
        map.setSideProp(QStringLiteral("kpMapStart"), mapStart);
        map.setSideProp(QStringLiteral("kpMapEnd"), mapEnd);
        map.setSideProp(QStringLiteral("kpMapPrecisionRaw"), displayPrecision);
        map.setSideProp(QStringLiteral("kpMapBool50"), boolAt50);
        map.setSideProp(QStringLiteral("kpPostAxisWordVectorCount"), wordVectorCount);
        map.setSideProp(QStringLiteral("kpPostAxisStringVectorCount"), stringVectorCount);
        map.setSideProp(QStringLiteral("kpDescriptorRangeMatches"), positiveSpan || zeroSpan);
        map.setSideProp(QStringLiteral("kpSerializedTail"),
                        payload.mid(int(tailStart), int(objectEnd - tailStart)));
        map.setSideProp(QStringLiteral("kpSerializedRecord"),
                        payload.mid(int(objectStart), int(objectEnd - objectStart)));
        if (!technicalId.text.isEmpty())
            map.setSideProp(QStringLiteral("kpIdName"), technicalId.text);
        if (!folderPaths.isEmpty())
            map.folderPath = folderPaths.value(folderId);

        if (!positiveSpan && !zeroSpan && warnings) {
            warnings->append(KpImporter::tr(
                "schema-750 object %1: descriptor range is retained but does not match its "
                "decoded dimensions").arg(index));
        }
        if (!validProjectionShape && warnings) {
            warnings->append(KpImporter::tr(
                "schema-750 object %1: non-positive dimensions or element size cannot be "
                "projected into MapInfo").arg(index));
        }

        if (std::isfinite(factor) && std::isfinite(offset)) {
            const double pre = std::isfinite(scaleExtra) ? scaleExtra : 0.0;
            if (reciprocal) {
                // WinOLS reciprocal: physical = factor/(raw+preOffset) + offset.
                // `scaleExtra` is Feldwerte.PreOffset (map +0x260), see doc 10.
                // Store as A2L COEFFS with rfA==rfD==0, rfE==1.
                map.scaling.type = CompuMethod::Type::RationalFunction;
                map.scaling.rfA = 0.0;
                map.scaling.rfD = 0.0;
                map.scaling.rfE = 1.0;
                map.scaling.rfB = -pre;
                map.scaling.rfF = -offset;
                map.scaling.rfC = pre * offset + factor;
                map.hasScaling = true;
            } else {
                map.scaling.type = CompuMethod::Type::Linear;
                map.scaling.linA = factor;
                map.scaling.linB = offset;
                map.hasScaling = factor != 1.0 || offset != 0.0;
            }
            if (displayPrecision >= 0 && displayPrecision <= 9)
                map.scaling.format = QStringLiteral("1.%1f").arg(displayPrecision);
        }
        if (!unit.text.isEmpty())
            map.scaling.unit = unit.text;

        uint32_t fileOffset = 0;
        if (positiveSpan && normalizeKpAddress(mapStart, mapEnd, mapBase,
                                                baseAddress, romSize, &fileOffset)) {
            map.rawAddress = (baseAddress != 0 && fileOffset == mapStart)
                ? baseAddress + fileOffset : mapStart;
            map.address = fileOffset;
        } else if (zeroSpan && normalizeKpAxisAddress(mapStart, dx * dy,
                                                        int(elementSize), baseAddress,
                                                        romSize, &fileOffset)) {
            map.rawAddress = (baseAddress != 0 && fileOffset == mapStart)
                ? baseAddress + fileOffset : mapStart;
            map.address = fileOffset;
        } else if (validProjectionShape && mapStart != 0
                   && uint64_t(mapStart) + logicalLength <= 0xFFFFFFFFull) {
            // The serialized map "end" member is not start + size in real packs
            // (see analysis/winols-audit/09-schema750-address-defect.md), which
            // made the span check above fail and silently discarded the start
            // address. Derive the logical end from the decoded geometry instead
            // of leaving the map unmapped. Reached only when the span check
            // failed, so packs that already satisfy the invariant are unchanged.
            const uint32_t logicalEnd = uint32_t(mapStart + uint32_t(logicalLength));
            if (normalizeKpAddress(mapStart, logicalEnd, mapBase,
                                   baseAddress, romSize, &fileOffset)) {
                map.rawAddress = (baseAddress != 0 && fileOffset == mapStart)
                    ? baseAddress + fileOffset : mapStart;
                map.address = fileOffset;
            }
        }

        auto fillAxis = [&](AxisInfo &destination, const Kp750AxisBlock &source,
                            int pointCount, const QString &prefix) {
            const Kp750Axis &axis = source.descriptor;
            destination.inputName = axis.name.isEmpty() ? axis.unit
                : (axis.unit.isEmpty() ? axis.name
                                       : QStringLiteral("%1 [%2]").arg(axis.name, axis.unit));
            // Axis reciprocal (native +0x81) uses the same WinOLS form as the
            // map: physical = factor/(raw+preOffset) + offset (doc 12).
            if (source.flag81 && std::isfinite(axis.factor)
                && std::isfinite(axis.offset)) {
                const double pre = std::isfinite(axis.preOffset) ? axis.preOffset : 0.0;
                destination.scaling.type = CompuMethod::Type::RationalFunction;
                destination.scaling.rfA = 0.0;
                destination.scaling.rfD = 0.0;
                destination.scaling.rfE = 1.0;
                destination.scaling.rfB = -pre;
                destination.scaling.rfF = -axis.offset;
                destination.scaling.rfC = pre * axis.offset + axis.factor;
                destination.hasScaling = true;
            } else {
                destination.scaling.type = CompuMethod::Type::Linear;
                destination.scaling.linA = axis.factor;
                destination.scaling.linB = axis.offset;
                destination.hasScaling = std::isfinite(axis.factor)
                    && std::isfinite(axis.offset)
                    && (axis.factor != 1.0 || axis.offset != 0.0);
            }
            destination.ptsDataSize = axis.dataSize;
            destination.ptsDataType = axis.dataType;
            destination.ptsBigEndian = isKpBigEndianDataType(axis.dataType);
            destination.ptsSigned = axis.pointsSigned;
            destination.dataSrc = axis.dataSrc;
            destination.stringValues = axis.stringValues;
            destination.ptsCount = pointCount;
            destination.reverse = source.flag80;
            destination.radix = axis.radix;
            map.setSideProp(prefix + QStringLiteral("Identifier"), source.identifier.text);
            // Kept under the established property keys for project-file
            // compatibility.  Native evidence identifies this as member
            // +0x168's byte vector and +0x400's structured-string count,
            // not an array of fixed-size inline axis records.
            map.setSideProp(prefix + QStringLiteral("InlineData"), source.byteVector);
            map.setSideProp(prefix + QStringLiteral("InlineCount"), source.structuredNameCount);
            map.setSideProp(prefix + QStringLiteral("PrecisionRaw"), axis.precision);
            map.setSideProp(prefix + QStringLiteral("RawAddress"), axis.rawAddr);
            map.setSideProp(prefix + QStringLiteral("RecordTypeWire"), axis.wireRecordType);
            map.setSideProp(prefix + QStringLiteral("RecordType"), axis.nativeRecordType);
            map.setSideProp(prefix + QStringLiteral("AxisFlag80"), source.flag80);
            map.setSideProp(prefix + QStringLiteral("AxisFlag81"), source.flag81);
            uint32_t pointOffset = 0;
            if (axis.rawAddr != 0
                && normalizeKpAxisAddress(axis.rawAddr, pointCount, axis.dataSize,
                                          baseAddress, romSize, &pointOffset)) {
                destination.ptsAddress = pointOffset;
                destination.hasPtsAddress = true;
            }
        };
        if (kind != 2)
            fillAxis(map.xAxis, axisX, dx, QStringLiteral("kpXAxis"));
        if (kind == 4 || kind == 5)
            fillAxis(map.yAxis, axisY, dy, QStringLiteral("kpYAxis"));

        maps.append(map);
        if (mapRecords && schemaVersion >= 439) mapRecords->append(nativeRecord);
        cursor = objectEnd;
    }
    if (consumedOut) *consumedOut = cursor;
    if (requireExact && cursor != sz) {
        if (warnings) {
            warnings->append(KpImporter::tr(
                "schema-750 objects end at 0x%1, intern ends at 0x%2")
                    .arg(cursor, 0, 16).arg(sz, 0, 16));
        }
        maps.clear();
        if (mapRecords) mapRecords->clear();
    }
    return maps;
}

// Native KpMapObjectCodec branch for effective schema 292.  Unlike schema
// 750 it uses the pre-439 string wire form and stops before gates 315/329/…;
// this is a separate grammar, not a 750 parser with a shorter tail.
QVector<MapInfo> parseMapObjects292(
    const QByteArray &payload, uint32_t baseAddress, uint32_t romSize,
    const QHash<uint32_t, QString> &folderPaths, QStringList *warnings,
    bool requireExact, qsizetype *consumedOut)
{
    QVector<MapInfo> maps;
    if (consumedOut) *consumedOut = -1;
    const qsizetype size = payload.size();
    if (size < 5 || payload.at(0) != '\0') return maps;
    const uint32_t count = peekU32(payload, 1);
    if (count > uint32_t((size - 5) / 5)) return maps;
    qsizetype cursor = 5;
    auto warn = [&](uint32_t index, const QString &message) {
        if (warnings) warnings->append(KpImporter::tr("schema-292 object %1: %2")
                                       .arg(index).arg(message));
        maps.clear();
    };
    auto readAxis = [&](Kp750Axis *axis) -> bool {
        if (!axis) return false;
        Kp750SerializedString name, unit;
        if (!readLegacyKpString(payload, cursor, size, &name)) return false;
        cursor = name.end;
        if (!readLegacyKpString(payload, cursor, size, &unit)) return false;
        cursor = unit.end;
        if (cursor + 16 + 20 + 2 + 8 + 8 + 1 + 4 > size) return false;
        axis->name = name.text;
        axis->unit = unit.text;
        axis->factor = peekF64(payload, cursor);
        axis->offset = peekF64(payload, cursor + 8);
        axis->hasFactor = true;
        const uint32_t rawAddr = peekU32(payload, cursor + 20);
        const uint32_t dataType = peekU32(payload, cursor + 24);
        const int32_t dataSize = peekI32(payload, cursor + 28);
        const int32_t wireRecordType = peekI32(payload, cursor + 32);
        const bool axisReverse = payload.at(int(cursor + 36)) != 0;      // +0x80
        const bool axisReciprocal = payload.at(int(cursor + 37)) != 0;   // +0x81
        const double axisPreOffset = peekF64(payload, cursor + 38);      // +0x58
        cursor += 16 + 20 + 2 + 8;
        axis->precision = peekI32(payload, cursor);
        cursor += 8; // +0x68 and +0x90
        axis->pointsSigned = payload.at(int(cursor)) != 0;
        ++cursor;
        const int32_t byteCount = peekI32(payload, cursor);
        cursor += 4;
        if (byteCount < 0 || cursor + qsizetype(byteCount) > size) return false;
        cursor += byteCount;
        if (cursor + 8 > size) return false; // +0x6c, +0x60
        axis->dataSrc = peekI32(payload, cursor + 4);   // +0x60 DataSrc
        cursor += 8;
        axis->rawAddr = rawAddr;
        axis->dataType = dataType;
        axis->dataSize = dataSize;
        axis->wireRecordType = wireRecordType;
        axis->nativeRecordType = wireRecordType;
        axis->radix = (wireRecordType == 2 || wireRecordType == 10
                       || wireRecordType == 16) ? wireRecordType : 10;
        axis->reverse = axisReverse;
        axis->reciprocal = axisReciprocal;
        axis->preOffset = axisPreOffset;
        return true;
    };

    maps.reserve(int(count));
    for (uint32_t index = 0; index < count; ++index) {
        const qsizetype recordStart = cursor;
        auto need = [&](qsizetype bytes) { return bytes >= 0 && cursor + bytes <= size; };
        if (!need(5)) { warn(index, QStringLiteral("truncated prefix")); return maps; }
        // Gate 268 `marker` byte then gate 282 linked-map selector.
        const uint8_t markerByte292 = uint8_t(payload.at(int(cursor)));
        const int32_t mapLink292 = peekI32(payload, cursor + 1);
        cursor += 5;
        Kp750SerializedString ignored, displayName, technicalId, propertyName, unit;
        if (!readLegacyKpString(payload, cursor, size, &ignored)) {
            warn(index, QStringLiteral("invalid first string")); return maps;
        }
        cursor = ignored.end;
        if (!need(1)) { warn(index, QStringLiteral("truncated map byte")); return maps; }
        ++cursor;
        if (!readLegacyKpString(payload, cursor, size, &displayName)) {
            warn(index, QStringLiteral("invalid display name")); return maps;
        }
        cursor = displayName.end;
        if (!need(24)) { warn(index, QStringLiteral("truncated integer prefix")); return maps; }
        const uint32_t kind = peekU32(payload, cursor);
        const uint32_t subtype = peekU32(payload, cursor + 8);
        const int32_t elementSize = peekI32(payload, cursor + 12);
        const int32_t wireRecordType = peekI32(payload, cursor + 16);
        const uint32_t folderId = peekU32(payload, cursor + 20);
        cursor += 24;
        if (!readLegacyKpString(payload, cursor, size, &technicalId)) {
            warn(index, QStringLiteral("invalid technical identifier")); return maps;
        }
        cursor = technicalId.end;
        if (!need(4 + 1 + 4 + 48 + 4 + 8 + 4)) {
            warn(index, QStringLiteral("truncated map core")); return maps;
        }
        cursor += 4; // +0x5c
        const bool boolAt50 = payload.at(int(cursor)) != 0;
        cursor += 1 + 4; // +0x50, +0xc0
        cursor += 48; // schema-292: six Float64 fields
        // Same KpMapObjectCodec flag order as schema-750 (see doc 10).
        const bool reciprocal = payload.at(int(cursor)) != 0; // +104 / bKehrwert
        const bool viewDifference = payload.at(int(cursor + 2)) != 0; // +106 / bDelta
        const bool viewPercent = payload.at(int(cursor + 3)) != 0; // +107 / bProzent
        const bool dataSigned = payload.at(int(cursor + 1)) != 0; // +105 / bVorzeichen
        cursor += 4; // +0x104..+0x107
        const int32_t wireColumns = peekI32(payload, cursor);
        const int32_t rows = peekI32(payload, cursor + 4);
        const int32_t displayPrecision292 = peekI32(payload, cursor + 16); // +0x198
        cursor += 8 + 8 + 4; // dimensions, +0x18c, +0x198
        const int32_t columns = wireColumns > 0x4000 ? 0x4000 : wireColumns;

        if (!readLegacyKpString(payload, cursor, size, &propertyName)) {
            warn(index, QStringLiteral("invalid property name")); return maps;
        }
        cursor = propertyName.end;
        if (!readLegacyKpString(payload, cursor, size, &unit)) {
            warn(index, QStringLiteral("invalid property unit")); return maps;
        }
        cursor = unit.end;
        if (!need(16 + 8 + 12 + 4 + 16)) {
            warn(index, QStringLiteral("truncated map properties")); return maps;
        }
        const double factor = peekF64(payload, cursor);
        const double offset = peekF64(payload, cursor + 8);
        // Schema-292 KpMapPropertiesCodec after the factor/offset pair:
        //   +16 start, +20 end, +24 universal base (ROM size), +28/+32 zero,
        //   +36 start again, +40/+44 zero, +48 base again, +52 zero.
        // Verified against every schema-292 pack in testdata/KP (EDC15/EDC16
        // Bosch packs, community #58): end - start == cols * rows * cell size.
        const uint32_t mapStart = peekU32(payload, cursor + 16);
        const uint32_t mapEnd = peekU32(payload, cursor + 20);
        const uint32_t mapBase = peekU32(payload, cursor + 24);
        cursor += 56; // complete schema-292 KpMapPropertiesCodec

        Kp750Axis axisX, axisY;
        if (!readAxis(&axisX) || !readAxis(&axisY)) {
            warn(index, QStringLiteral("invalid axis descriptor")); return maps;
        }
        if (!need(14 + 22 + 44)) {
            warn(index, QStringLiteral("truncated post-axis fields")); return maps;
        }
        const bool bOriginal = payload.at(int(cursor)) != 0; // +0x109 (doc 12)
        const int bitsPerRow292 = qMax(1, peekI32(payload, cursor + 6)); // +0x17C
        const int viewMode292 = qMax(0, peekI32(payload, cursor + 14)); // gate 49 +0x4C
        cursor += 14 + 22 + 44; // gates 9..55; gate 315 is absent
        const qsizetype recordEnd = cursor;

        const int dx = kind == 2 ? 1 : columns;
        const int dy = kind == 3 ? 1 : (kind == 2 ? 1 : rows);
        const bool validShape = dx > 0 && dy > 0 && elementSize >= 0;
        const uint64_t logicalLength = validShape
            ? uint64_t(dx) * uint64_t(dy) * uint64_t(elementSize) : 0;
        const bool positiveSpan = mapEnd > mapStart && validShape
            && uint64_t(mapEnd - mapStart) == logicalLength;
        const bool zeroSpan = mapStart != 0 && mapEnd == mapStart;
        const int32_t nativeRecordType = wireRecordType;

        MapInfo map;
        map.name = displayName.text;
        map.id = technicalId.text;
        map.markerPos = int(markerByte292);  // WinOLS +0x1A0 `marker` byte
        map.mapLink = mapLink292;            // WinOLS +0x90 linked-map selector
        map.ignoreScaling = bOriginal;       // WinOLS +0x109 identity scaling
        map.bitsPerRow = bitsPerRow292;      // WinOLS +0x17C
        map.viewMode = viewMode292;          // WinOLS +0x4C
        map.description = !ignored.text.isEmpty() ? ignored.text
                          : ((propertyName.text != displayName.text) ? propertyName.text : QString());
        map.type = typeFromKpKind(kind, dx, dy);
        map.dataSize = elementSize;
        map.dimensions = {dx, dy};
        map.linkConfidence = 100;
        map.columnMajor = false;
        map.dataSigned = dataSigned;
        map.viewDifference = viewDifference;
        map.viewPercent = viewPercent;
        map.displayRadix = (wireRecordType == 2 || wireRecordType == 10
                            || wireRecordType == 16) ? wireRecordType : 10;
        map.olsUniversalBase = mapBase;
        map.setSideProp(QStringLiteral("kpMapOriginal"), bOriginal);
        map.length = positiveSpan && mapEnd - mapStart <= uint32_t(std::numeric_limits<int>::max())
            ? int(mapEnd - mapStart)
            : (logicalLength <= uint64_t(std::numeric_limits<int>::max())
                ? int(logicalLength) : 0);
        applyKpCellDataType(&map, subtype, elementSize);
        map.setSideProp(QStringLiteral("kpSchemaVersion"), 292);
        map.setSideProp(QStringLiteral("kpInternRecordStart"), recordStart);
        map.setSideProp(QStringLiteral("kpInternRecordEnd"), recordEnd);
        map.setSideProp(QStringLiteral("kpSerializedRecord"),
                        payload.mid(int(recordStart), int(recordEnd - recordStart)));
        map.setSideProp(QStringLiteral("kpKind"), kind);
        map.setSideProp(QStringLiteral("kpSubtype"), subtype);
        map.setSideProp(QStringLiteral("kpRecordTypeWire"), wireRecordType);
        map.setSideProp(QStringLiteral("kpRecordType"), nativeRecordType);
        map.setSideProp(QStringLiteral("kpTechnicalId"), technicalId.text);
        map.setSideProp(QStringLiteral("kpMapIdentifier"), technicalId.text);
        map.setSideProp(QStringLiteral("kpFolderId"), folderId);
        map.setSideProp(QStringLiteral("kpMapBool50"), boolAt50);
        map.setSideProp(QStringLiteral("kpMapFactor"), factor);
        map.setSideProp(QStringLiteral("kpMapOffset"), offset);
        map.setSideProp(QStringLiteral("kpWireColumns"), wireColumns);
        map.setSideProp(QStringLiteral("kpNativeColumns"), columns);
        map.setSideProp(QStringLiteral("kpDescriptorRangeMatches"), positiveSpan || zeroSpan);
        if (!folderPaths.isEmpty())
            map.folderPath = folderPaths.value(folderId);
        if (std::isfinite(factor) && std::isfinite(offset)) {
            if (reciprocal) {
                // WinOLS reciprocal: physical = factor/(raw+preOffset) + offset.
                // Schema-292's property block carries no preOffset (its +28/+32
                // slots are zero), so pre == 0 here.
                map.scaling.type = CompuMethod::Type::RationalFunction;
                map.scaling.rfA = 0.0;
                map.scaling.rfD = 0.0;
                map.scaling.rfE = 1.0;
                map.scaling.rfB = 0.0;
                map.scaling.rfF = -offset;
                map.scaling.rfC = factor;
                map.hasScaling = true;
            } else {
                map.scaling.type = CompuMethod::Type::Linear;
                map.scaling.linA = factor;
                map.scaling.linB = offset;
                map.hasScaling = factor != 1.0 || offset != 0.0;
            }
        }
        if (displayPrecision292 >= 0 && displayPrecision292 <= 9) {
            map.scaling.format = QStringLiteral("1.%1f").arg(displayPrecision292);
            map.setSideProp(QStringLiteral("kpMapPrecisionRaw"), displayPrecision292);
        }
        if (!unit.text.isEmpty())
            map.scaling.unit = unit.text;
        uint32_t fileOffset = 0;
        if (positiveSpan && normalizeKpAddress(mapStart, mapEnd, mapBase,
                                                baseAddress, romSize, &fileOffset)) {
            map.rawAddress = (baseAddress != 0 && fileOffset == mapStart)
                ? baseAddress + fileOffset : mapStart;
            map.address = fileOffset;
        }
        auto fillAxis = [&](AxisInfo &destination, const Kp750Axis &axis,
                            int points, const QString &prefix) {
            destination.inputName = axis.name.isEmpty() ? axis.unit
                : (axis.unit.isEmpty() ? axis.name
                                        : QStringLiteral("%1 [%2]").arg(axis.name, axis.unit));
            if (axis.reciprocal && std::isfinite(axis.factor)
                && std::isfinite(axis.offset)) {
                const double pre = std::isfinite(axis.preOffset) ? axis.preOffset : 0.0;
                destination.scaling.type = CompuMethod::Type::RationalFunction;
                destination.scaling.rfA = 0.0;
                destination.scaling.rfD = 0.0;
                destination.scaling.rfE = 1.0;
                destination.scaling.rfB = -pre;
                destination.scaling.rfF = -axis.offset;
                destination.scaling.rfC = pre * axis.offset + axis.factor;
                destination.hasScaling = true;
            } else {
                destination.scaling.type = CompuMethod::Type::Linear;
                destination.scaling.linA = axis.factor;
                destination.scaling.linB = axis.offset;
                destination.hasScaling = std::isfinite(axis.factor) && std::isfinite(axis.offset)
                    && (axis.factor != 1.0 || axis.offset != 0.0);
            }
            if (axis.precision >= 0 && axis.precision <= 6)
                destination.scaling.format = QStringLiteral("1.%1f").arg(axis.precision);
            destination.ptsDataSize = axis.dataSize;
            destination.ptsDataType = axis.dataType;
            destination.ptsSigned = axis.pointsSigned;
            destination.ptsBigEndian = isKpBigEndianDataType(axis.dataType);
            destination.reverse = axis.reverse;
            destination.radix = axis.radix;
            destination.ptsCount = points;
            map.setSideProp(prefix + QStringLiteral("RecordTypeWire"), axis.wireRecordType);
            map.setSideProp(prefix + QStringLiteral("RecordType"), axis.nativeRecordType);
            uint32_t pointOffset = 0;
            if (axis.rawAddr != 0 && normalizeKpAxisAddress(axis.rawAddr, points,
                                                             axis.dataSize, baseAddress,
                                                             romSize, &pointOffset)) {
                destination.ptsAddress = pointOffset;
                destination.hasPtsAddress = true;
            }
        };
        if (kind != 2) fillAxis(map.xAxis, axisX, dx, QStringLiteral("kpXAxis"));
        if (kind == 4 || kind == 5)
            fillAxis(map.yAxis, axisY, dy, QStringLiteral("kpYAxis"));
        if ((!positiveSpan && !zeroSpan) || !validShape) {
            if (warnings) warnings->append(KpImporter::tr(
                "schema-292 object %1: descriptor range or shape cannot be projected exactly")
                .arg(index));
        }
        maps.append(map);
    }
    if (consumedOut) *consumedOut = cursor;
    if (requireExact && cursor != size) {
        if (warnings) warnings->append(KpImporter::tr(
            "schema-292 objects end at 0x%1, intern ends at 0x%2")
            .arg(cursor, 0, 16).arg(size, 0, 16));
        maps.clear();
    }
    return maps;
}

QVector<MapInfo> kpParseObjects(const QByteArray &stream, uint32_t schemaVersion,
                                 uint32_t baseAddress, uint32_t romSize,
                                 const QHash<uint32_t, QString> &folderPaths,
                                 QVector<KpSchema750MapRecord> *records,
                                 QStringList *warnings, bool requireExact,
                                 qsizetype *consumedOut)
{
    QVector<MapInfo> maps =
        schemaVersion == 292
            ? parseMapObjects292(stream, baseAddress, romSize, folderPaths,
                                 warnings, requireExact, consumedOut)
            : parseMapObjects(stream, baseAddress, romSize, folderPaths, records,
                              warnings, schemaVersion, requireExact, consumedOut);

    // Linked maps (+0x90) are evaluated by MapLink/MapEditorView; the import
    // path only needs to preserve the selector (MapInfo::mapLink).
    return maps;
}

}
