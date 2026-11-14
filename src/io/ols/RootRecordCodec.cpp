/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "RootRecordCodec.h"

#include "KpArchiveReader.h"

namespace ols {

namespace {

bool atLeast(uint32_t version, uint32_t gate)
{
    return version >= gate;
}

// ReadWriteKpRootRecord: the version-gated root-record grammar. The two leading
// strings are unconditional; the sentinel 0x93bc9201 and every later field are
// gated exactly as the oracle emits them.
bool readRootRecord(KpArchiveReader &reader, const QString &path, uint32_t version)
{
    const int record = reader.beginVector(path);
    if (!reader.string(kp750Path(path, 0))
        || !reader.string(kp750Path(path, 8)))
        return false;

    if (atLeast(version, 0x58)) {
        if (!reader.literalU32(0x93bc9201u, kp750Path(path, 0x10))
            || !reader.uint32(kp750Path(path, 0x10 + 4), KpSchema750Field::Type::Enum32)
            || !reader.uint32(kp750Path(path, 0x18), KpSchema750Field::Type::Enum32))
            return false;
    }
    if (atLeast(version, 0x7f) && !readStringVector(reader, kp750Path(path, 0x28)))
        return false;
    if (atLeast(version, 0x180) && !reader.string(kp750Path(path, 0x20)))
        return false;

    if (atLeast(version, 0x18d)) {
        const int vector78 = reader.beginVector(kp750Path(path, 0x78));
        int32_t count = 0;
        if (!reader.count(kp750Path(path, 0x78) + QStringLiteral(".count"), &count))
            return false;
        for (int32_t index = 0; index < count; ++index) {
            const QString entry =
                kp750Path(path, 0x78) + QStringLiteral("[%1]").arg(index);
            const int element = reader.beginVector(entry);
            if (!reader.string(kp750Path(entry, 0))
                || !readByteVector(reader, kp750Path(entry, 8)))
                return false;
            reader.endVector(element);
        }
        reader.endVector(vector78);
    }

    if (atLeast(version, 0x1dd)) {
        if (!reader.string(kp750Path(path, 0xa0))
            || !reader.int32(kp750Path(path, 0xa8))
            || !reader.raw(kp750Path(path, 0xac), 1)
            || !reader.uint32(kp750Path(path, 0xb0), KpSchema750Field::Type::Enum32))
            return false;
    }
    if (atLeast(version, 0x1de)
        && (!reader.string(kp750Path(path, 0xd8))
            || !reader.string(kp750Path(path, 0xe0))))
        return false;
    if (atLeast(version, 0x1df)) {
        for (const uint32_t offset : {0xb4u, 0xb8u, 0xbcu}) {
            if (!reader.uint32(kp750Path(path, offset), KpSchema750Field::Type::Enum32))
                return false;
        }
        for (const uint32_t offset : {0xc0u, 0xc4u, 0xc8u, 0xccu, 0xd0u, 0xd4u}) {
            if (!reader.uint32(kp750Path(path, offset), KpSchema750Field::Type::Enum32))
                return false;
        }
    }
    if (atLeast(version, 0x254) && !reader.int32(kp750Path(path, 0xf0)))
        return false;
    if (atLeast(version, 0x255)
        && (!reader.boolean(kp750Path(path, 0xe8))
            || !reader.uint32(kp750Path(path, 0xec), KpSchema750Field::Type::Enum32)))
        return false;
    if (atLeast(version, 0x2ee)
        && (!reader.uint32(kp750Path(path, 0xf8), KpSchema750Field::Type::Enum32)
            || !reader.int32(kp750Path(path, 0xf4))))
        return false;

    reader.endVector(record);
    return true;
}
} // namespace

bool readRootRecords(const QByteArray &data, qsizetype start, qsizetype limit,
                   uint32_t version, qsizetype expectedArchiveBytes,
                   KpSchema750Root *root, qsizetype *failedAt,
                   QString *failedPath, qsizetype *archiveMarkerPos)
{
    if (!root || start < 0 || start >= limit || limit > data.size())
        return false;
    root->streamOffset = start;
    root->fields.clear();
    root->records.clear();
    KpArchiveReader reader(data, start, limit, &root->fields, version);
    struct FailurePosition {
        KpArchiveReader &reader;
        qsizetype *out;
        QString *path;
        ~FailurePosition()
        {
            if (out) *out = reader.position();
            if (path) *path = reader.lastPath();
        }
    } failurePosition { reader, failedAt, failedPath };

    const QString rootPath = QStringLiteral("importRoot");
    if (!reader.int32(kp750Path(rootPath, 0))
        || !reader.int32(kp750Path(rootPath, 0x4b8))
        || !reader.int32(kp750Path(rootPath, 0xbe0))
        || !reader.literalU32(0x42007899u, rootPath + QStringLiteral(".marker")))
        return false;

    const int vector = reader.beginVector(rootPath + QStringLiteral("+0x4c8"));
    int32_t count = 0;
    if (!reader.count(rootPath + QStringLiteral("+0x4c8.count"), &count))
        return false;
    for (int32_t index = 0; index < count; ++index) {
        const qsizetype recordStart = reader.position();
        const QString recordPath = rootPath + QStringLiteral("+0x4c8[%1]").arg(index);
        const int firstField = root->fields.size();
        if (!readRootRecord(reader, recordPath, version))
            return false;
        KpSchema750RootRecord record;
        record.serialized = data.mid(int(recordStart), int(reader.position() - recordStart));
        for (int field = firstField; field < root->fields.size(); ++field)
            record.fields.append(root->fields.at(field));
        root->records.append(record);
    }
    reader.endVector(vector);
    const qsizetype archiveMarker = reader.position();
    if (!reader.literalU32(0x11883377u,
                           rootPath + QStringLiteral(".archiveMarker"))
        || !reader.boolean(rootPath + QStringLiteral(".archiveFlag")))
        return false;
    if (archiveMarkerPos) *archiveMarkerPos = archiveMarker;
    const qsizetype archiveSizeField = reader.position();
    if (!reader.uint32(rootPath + QStringLiteral(".archiveByteCount")))
        return false;
    if (expectedArchiveBytes >= 0
        && peekU32(data, archiveSizeField) != uint32_t(expectedArchiveBytes))
        return false;
    if (!reader.good())
        return false;
    root->streamEnd = reader.position();
    root->serialized = data.mid(int(start), int(root->streamEnd - start));
    return true;
}

}
