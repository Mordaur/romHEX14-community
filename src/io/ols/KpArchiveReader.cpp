/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KpArchiveReader.h"

#include <QtEndian>
#include <QStringDecoder>
#include <cstring>
#include <limits>

namespace ols {

uint32_t peekU32(const QByteArray &data, qsizetype off)
{
    if (off < 0 || off + 4 > data.size()) return 0;
    return qFromLittleEndian<uint32_t>(
        reinterpret_cast<const uchar *>(data.constData() + off));
}

int32_t peekI32(const QByteArray &data, qsizetype off)
{
    return static_cast<int32_t>(peekU32(data, off));
}

double peekF64(const QByteArray &data, qsizetype off)
{
    if (off < 0 || off + 8 > data.size())
        return std::numeric_limits<double>::quiet_NaN();
    const uint64_t bits = qFromLittleEndian<uint64_t>(
        reinterpret_cast<const uchar *>(data.constData() + off));
    double v;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

QString decodeKpText(const QByteArray &bytes)
{
    const auto encoding = QStringConverter::encodingForName("Windows-1252");
    if (!encoding)
        return QString::fromLatin1(bytes).trimmed();
    QStringDecoder decoder(*encoding);
    return QString(decoder.decode(bytes)).trimmed();
}

bool readSchema750String(const QByteArray &data, qsizetype pos, qsizetype limit,
                         Kp750SerializedString *out)
{
    if (!out || pos < 0 || pos + 4 > limit || limit > data.size())
        return false;
    Kp750SerializedString value;
    value.start = pos;
    value.marker = peekI32(data, pos);
    value.end = pos + 4;
    if (value.marker >= 0) {
        // The native string codec uses the signed marker verbatim.  Bound it
        // only by the enclosing serialized object, not by a guessed text
        // length, so valid long labels and identifiers remain representable.
        if (value.end + qsizetype(value.marker) > limit)
            return false;
        value.text = decodeKpText(data.mid(int(value.end), value.marker));
        value.end += value.marker;
    }
    *out = value;
    return true;
}

// Before gate 439 a positive simple-string marker is followed by that many
// CP-1252 bytes *and* an encoded NUL.  The NUL is part of the wire grammar,
// not a delimiter the importer is allowed to search for.  Zero and negative
// markers retain their native no-inline-bytes behavior.
bool readLegacyKpString(const QByteArray &data, qsizetype pos, qsizetype limit,
                        Kp750SerializedString *out)
{
    if (!out || pos < 0 || pos + 4 > limit || limit > data.size())
        return false;
    Kp750SerializedString value;
    value.start = pos;
    value.marker = peekI32(data, pos);
    value.end = pos + 4;
    if (value.marker > 0) {
        if (value.end + qsizetype(value.marker) + 1 > limit
            || data.at(int(value.end + value.marker)) != '\0')
            return false;
        value.text = decodeKpText(data.mid(int(value.end), value.marker));
        value.end += value.marker + 1;
    }
    *out = value;
    return true;
}

bool readKpStringForVersion(const QByteArray &data, qsizetype pos, qsizetype limit,
                            uint32_t schemaVersion, Kp750SerializedString *out)
{
    return schemaVersion < 439
        ? readLegacyKpString(data, pos, limit, out)
        : readSchema750String(data, pos, limit, out);
}

bool readKpStructuredStringForVersion(const QByteArray &data, qsizetype start,
                                      qsizetype limit, uint32_t schemaVersion,
                                      Kp750SerializedString *primary, qsizetype *end)
{
    if (!primary || !end) return false;
    if (schemaVersion < 330) {
        if (!readKpStringForVersion(data, start, limit, schemaVersion, primary)) return false;
        *end = primary->end;
        return true;
    }
    qsizetype cursor = 0;
    if (!readKpStringForVersion(data, start, limit, schemaVersion, primary)) return false;
    cursor = primary->end;
    // CFolderRef's schema-330 branch adds only its count.  Schema 345 then
    // adds the two scalar members and materializes each string/int32 entry.
    if (schemaVersion >= 345) {
        if (cursor + 8 > limit) return false;
        cursor += 8;
    }
    if (cursor + 4 > limit) return false;
    const int32_t count = peekI32(data, cursor);
    cursor += 4;
    if (count < 0 || qsizetype(count) > (limit - cursor) / 5) return false;
    if (schemaVersion < 345) {
        *end = cursor;
        return true;
    }
    for (int32_t index = 0; index < count; ++index) {
        Kp750SerializedString entry;
        if (!readKpStringForVersion(data, cursor, limit, schemaVersion, &entry)
            || entry.end + 4 > limit)
            return false;
        cursor = entry.end + 4;
    }
    *end = cursor;
    return true;
}

QString kp750Path(const QString &base, uint32_t offset)
{
    return base + QStringLiteral("+0x") + QString::number(offset, 16);
}

bool readStringVector(KpArchiveReader &reader, const QString &path)
{
    const int vector = reader.beginVector(path);
    int32_t count = 0;
    if (!reader.count(path + QStringLiteral(".count"), &count)) return false;
    for (int32_t i = 0; i < count; ++i) {
        if (!reader.string(path + QStringLiteral("[%1]").arg(i))) return false;
    }
    reader.endVector(vector);
    return true;
}

bool readInt32Vector(KpArchiveReader &reader, const QString &path)
{
    const int vector = reader.beginVector(path);
    int32_t count = 0;
    if (!reader.count(path + QStringLiteral(".count"), &count)) return false;
    for (int32_t i = 0; i < count; ++i) {
        if (!reader.int32(path + QStringLiteral("[%1]").arg(i))) return false;
    }
    reader.endVector(vector);
    return true;
}

bool readByteVector(KpArchiveReader &reader, const QString &path)
{
    const int vector = reader.beginVector(path);
    int32_t count = 0;
    if (!reader.count(path + QStringLiteral(".count"), &count)
        || !reader.raw(path + QStringLiteral(".bytes"), count))
        return false;
    reader.endVector(vector);
    return true;
}

// FUN_21861d0: a simple string plus its schema-345 integer.  The enclosing
// structured string serializes a second integer and a vector of these entry
// records.  All bounds are derived from native count/length fields.
bool readSchema750StructuredString(const QByteArray &data, qsizetype start,
                                   qsizetype limit,
                                   Kp750SerializedString *base,
                                   qsizetype *end)
{
    if (!base || !end || !readSchema750String(data, start, limit, base))
        return false;
    qsizetype cursor = base->end;
    if (cursor + 12 > limit)
        return false;
    cursor += 8; // entry +0x08 and enclosing string +0x08
    const int32_t count = peekI32(data, cursor);
    cursor += 4;
    if (count < 0 || qsizetype(count) > (limit - cursor) / 8)
        return false;
    for (int32_t index = 0; index < count; ++index) {
        Kp750SerializedString entry;
        if (!readSchema750String(data, cursor, limit, &entry)
            || entry.end + 4 > limit)
            return false;
        cursor = entry.end + 4; // FUN_21861d0 entry +0x08
    }
    *end = cursor;
    return true;
}

bool readSchema750StructuredStringVector(const QByteArray &data, qsizetype start,
                                         qsizetype limit, uint32_t *countOut,
                                         qsizetype *end)
{
    if (!countOut || !end || start < 0 || start + 4 > limit)
        return false;
    const int32_t count = peekI32(data, start);
    qsizetype cursor = start + 4;
    if (count < 0 || qsizetype(count) > (limit - cursor) / 16)
        return false;
    for (int32_t index = 0; index < count; ++index) {
        Kp750SerializedString entry;
        if (!readSchema750StructuredString(data, cursor, limit, &entry, &cursor))
            return false;
    }
    *countOut = uint32_t(count);
    *end = cursor;
    return true;
}

}
