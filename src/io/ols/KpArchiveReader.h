/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>
#include <cstdint>

namespace ols {

// A field as it appears on the schema-750 wire. `path` is derived directly
// from the WinOLS serializer's native member offset (and vector index for a
// repeated member); it deliberately does not assign a speculative semantic
// name. `serialized` retains the exact bytes read for future write support.
struct KpSchema750Field {
    enum class Type : uint8_t {
        String,
        Bool,
        Int32,
        UInt32,
        Enum32,
        Float64,
        RawBytes,
        Vector
    };

    QString path;
    Type type = Type::RawBytes;
    qsizetype streamOffset = -1;
    QByteArray serialized;
    QString text;
    int64_t signedValue = 0;
    uint64_t unsignedValue = 0;
    double floatValue = 0.0;
};

// Schema-750 uses a signed 32-bit string marker. Non-negative markers carry
// exactly that many CP-1252 bytes; negative values are serialized references
// or absent values and carry no inline bytes. This is the native
// DecodeOrEncodeStringField contract, not a printable-text scan.
struct Kp750SerializedString {
    qsizetype start = 0;
    qsizetype end = 0;
    int32_t marker = 0;
    QString text;
};

// Minimal wire primitives shared with the KP importer's folder-table readers.
uint32_t peekU32(const QByteArray &data, qsizetype off);
int32_t peekI32(const QByteArray &data, qsizetype off);
double peekF64(const QByteArray &data, qsizetype off);
QString decodeKpText(const QByteArray &bytes);

// Version-gated string codecs shared across the archive readers.
bool readSchema750String(const QByteArray &data, qsizetype pos, qsizetype limit,
                         Kp750SerializedString *out);
bool readLegacyKpString(const QByteArray &data, qsizetype pos, qsizetype limit,
                        Kp750SerializedString *out);
bool readKpStringForVersion(const QByteArray &data, qsizetype pos, qsizetype limit,
                            uint32_t schemaVersion, Kp750SerializedString *out);
bool readKpStructuredStringForVersion(const QByteArray &data, qsizetype start,
                                      qsizetype limit, uint32_t schemaVersion,
                                      Kp750SerializedString *primary, qsizetype *end);
bool readSchema750StructuredString(const QByteArray &data, qsizetype start,
                                   qsizetype limit, Kp750SerializedString *base,
                                   qsizetype *end);
bool readSchema750StructuredStringVector(const QByteArray &data, qsizetype start,
                                         qsizetype limit, uint32_t *countOut,
                                         qsizetype *end);

// Exact schema-750 wire reader for serializer calls whose only type
// information is the call-site/member offset in the WinOLS binary.  This is
// intentionally a sequential reader: callers may not search for a marker or
// recover after an invalid field, because that would hide a changed grammar.
class KpArchiveReader {
public:
    // `version` is the WinOLS effective-stream version used by the native
    // serializer; the string codec switches at 439 (legacy trailing-NUL form
    // below, plain length-prefixed form at/above). The default is a sentinel
    // large enough to keep the schema-750 callers unchanged.
    KpArchiveReader(const QByteArray &data, qsizetype start, qsizetype limit,
                    QVector<KpSchema750Field> *fields,
                    uint32_t version = 0xffffffffu)
        : m_data(data), m_pos(start), m_limit(limit), m_fields(fields),
          m_version(version) {}

    qsizetype position() const { return m_pos; }
    bool good() const { return m_good; }
    QString lastPath() const { return m_lastPath; }
    uint32_t version() const { return m_version; }

    bool string(const QString &path)
    {
        m_lastPath = path;
        const qsizetype start = m_pos;
        Kp750SerializedString value;
        if (!readKpStringForVersion(m_data, m_pos, m_limit, m_version, &value))
            return fail();
        m_pos = value.end;
        add(path, KpSchema750Field::Type::String, start, m_pos,
            value.text, value.marker, 0, 0.0);
        return true;
    }

    // DecodeOrEncodeVersionedStructuredString (schema >= 345): a primary
    // simple string, the native +0x0c/+0x08 integers, and a vector of
    // simple-string/int32 entries.  The primary text is returned solely for
    // the MapInfo projection; all nested bytes remain represented in fields.
    bool structuredString(const QString &path, QString *primaryText = nullptr)
    {
        const auto member = [&path](uint32_t offset) {
            return path + QStringLiteral("+0x") + QString::number(offset, 16);
        };
        const int object = beginVector(path);
        const qsizetype primaryIndex = m_fields ? m_fields->size() : -1;
        if (!string(member(4))
            || !int32(member(0xc))
            || !int32(member(8)))
            return false;
        if (primaryText && m_fields && primaryIndex >= 0)
            *primaryText = (*m_fields)[primaryIndex].text;

        const QString vectorPath = member(0x10);
        const int vector = beginVector(vectorPath);
        int32_t count = 0;
        if (!this->count(vectorPath + QStringLiteral(".count"), &count))
            return false;
        for (int32_t index = 0; index < count; ++index) {
            const QString entry = vectorPath + QStringLiteral("[%1]").arg(index);
            if (!string(entry + QStringLiteral("+0x0"))
                || !int32(entry + QStringLiteral("+0x8")))
                return false;
        }
        endVector(vector);
        endVector(object);
        return true;
    }

    bool boolean(const QString &path)
    {
        m_lastPath = path;
        const qsizetype start = m_pos;
        if (!need(1)) return false;
        const uint8_t value = uint8_t(m_data.at(int(m_pos++)));
        add(path, KpSchema750Field::Type::Bool, start, m_pos,
            {}, 0, value, 0.0);
        return true;
    }

    bool int32(const QString &path)
    {
        m_lastPath = path;
        const qsizetype start = m_pos;
        if (!need(4)) return false;
        const int32_t value = peekI32(m_data, m_pos);
        m_pos += 4;
        add(path, KpSchema750Field::Type::Int32, start, m_pos,
            {}, value, uint32_t(value), 0.0);
        return true;
    }

    bool uint32(const QString &path, KpSchema750Field::Type type = KpSchema750Field::Type::UInt32)
    {
        m_lastPath = path;
        const qsizetype start = m_pos;
        if (!need(4)) return false;
        const uint32_t value = peekU32(m_data, m_pos);
        m_pos += 4;
        add(path, type, start, m_pos, {}, int32_t(value), value, 0.0);
        return true;
    }

    bool literalU32(uint32_t expected, const QString &path)
    {
        m_lastPath = path;
        const qsizetype start = m_pos;
        if (!need(4) || peekU32(m_data, m_pos) != expected)
            return fail();
        m_pos += 4;
        add(path, KpSchema750Field::Type::UInt32, start, m_pos,
            {}, int32_t(expected), expected, 0.0);
        return true;
    }

    bool float64(const QString &path)
    {
        m_lastPath = path;
        const qsizetype start = m_pos;
        if (!need(8)) return false;
        const double value = peekF64(m_data, m_pos);
        m_pos += 8;
        add(path, KpSchema750Field::Type::Float64, start, m_pos,
            {}, 0, 0, value);
        return true;
    }

    bool raw(const QString &path, qsizetype length)
    {
        m_lastPath = path;
        const qsizetype start = m_pos;
        if (length < 0 || !need(length)) return false;
        m_pos += length;
        add(path, KpSchema750Field::Type::RawBytes, start, m_pos,
            {}, 0, 0, 0.0);
        return true;
    }

    bool sentinel(uint32_t expected, const QString &path)
    {
        return literalU32(expected, path);
    }

    // `count` is always a signed Int32 in the native vector helpers.  The
    // lower-bound check follows from the count field itself (each entry must
    // consume at least one byte); it is not a format heuristic.
    bool count(const QString &path, int32_t *out)
    {
        m_lastPath = path;
        const qsizetype start = m_pos;
        if (!need(4)) return false;
        const int32_t value = peekI32(m_data, m_pos);
        m_pos += 4;
        add(path, KpSchema750Field::Type::Int32, start, m_pos,
            {}, value, uint32_t(value), 0.0);
        if (value < 0 || qsizetype(value) > m_limit - m_pos)
            return fail();
        if (out) *out = value;
        return true;
    }

    int beginVector(const QString &path)
    {
        m_lastPath = path;
        if (!m_fields) return -1;
        KpSchema750Field field;
        field.path = path;
        field.type = KpSchema750Field::Type::Vector;
        field.streamOffset = m_pos;
        field.signedValue = m_pos;
        m_fields->append(field);
        return m_fields->size() - 1;
    }

    void endVector(int index)
    {
        if (!m_fields || index < 0 || index >= m_fields->size()) return;
        KpSchema750Field &field = (*m_fields)[index];
        const qsizetype start = qsizetype(field.signedValue);
        field.serialized = m_data.mid(int(start), int(m_pos - start));
        field.signedValue = 0;
    }

private:
    bool need(qsizetype length)
    {
        if (length < 0 || m_pos < 0 || m_pos + length > m_limit)
            return fail();
        return true;
    }

    bool fail() { m_good = false; return false; }

    void add(const QString &path, KpSchema750Field::Type type,
             qsizetype start, qsizetype end, const QString &text,
             int64_t signedValue, uint64_t unsignedValue, double floatValue)
    {
        if (!m_fields) return;
        KpSchema750Field field;
        field.path = path;
        field.type = type;
        field.streamOffset = start;
        field.serialized = m_data.mid(int(start), int(end - start));
        field.text = text;
        field.signedValue = signedValue;
        field.unsignedValue = unsignedValue;
        field.floatValue = floatValue;
        m_fields->append(field);
    }

    const QByteArray &m_data;
    qsizetype m_pos = 0;
    qsizetype m_limit = 0;
    QVector<KpSchema750Field> *m_fields = nullptr;
    bool m_good = true;
    QString m_lastPath;
    uint32_t m_version = 0xffffffffu;
};

QString kp750Path(const QString &base, uint32_t offset);
bool readStringVector(KpArchiveReader &reader, const QString &path);
bool readInt32Vector(KpArchiveReader &reader, const QString &path);
bool readByteVector(KpArchiveReader &reader, const QString &path);

}
