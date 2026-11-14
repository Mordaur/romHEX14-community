/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "FolderCodec.h"

#include "KpArchiveReader.h"
#include "KpImporter.h"

#include <QHash>

namespace ols {

// ── Folder table (schema-750) ─────────────────────────────────────────────
// WinOLS stores the project's folder tree in the trailing metadata after the
// embedded ZIP, not in the `intern` stream. Each schema-750 map record carries
// a folder id at metadata +0x1F; resolving it against this table lets maps that
// share a display name land in their own (sub)folder instead of collapsing
// into an ambiguous flat list. Its grammar is the exact schema-750 branch of
// SerializeMapPackFolderRecord (0x7ff6e248d428), including the specialised
// string/vector field at native member +0x04. There is no record re-sync or
// inferred suffix length: every field advances the stream exactly once.

QHash<uint32_t, KpFolder> parseKpFolderTable(const QByteArray &fileData,
                                             qsizetype archiveEnd,
                                             uint32_t formatVersion,
                                             QVector<KpFolderRecord> *records,
                                             QStringList *warnings)
{
    QHash<uint32_t, KpFolder> folders;
    // Native folder records add their final field at schema 750; no later
    // folder gate exists through the current WinOLS ceiling (834).
    if (formatVersion < 750 || formatVersion > 834
        || archiveEnd < 0 || archiveEnd + 16 > fileData.size())
        return folders;
    const uint32_t marker1 = peekU32(fileData, archiveEnd);
    const uint32_t reserved = peekU32(fileData, archiveEnd + 4);
    const uint32_t marker2 = peekU32(fileData, archiveEnd + 8);
    const uint32_t count = peekU32(fileData, archiveEnd + 12);
    // The schema-750 serializer emits at least 58 bytes for an empty folder:
    // id/parent, an empty name, its two int32 fields, empty name-entry vector,
    // boolean, empty byte vector, v131 fields, empty auxiliary string, v291/
    // v302 fields and the v750 int32. This is a native grammar minimum.
    if (marker1 != marker2 || reserved != 0
        || count > uint32_t((fileData.size() - (archiveEnd + 16)) / 58))
        return folders;

    qsizetype cursor = archiveEnd + 16;
    for (uint32_t index = 0; index < count; ++index) {
        const qsizetype recordStart = cursor;
        if (cursor + 8 > fileData.size()) {
            folders.clear();
            break;
        }
        const uint32_t id = peekU32(fileData, cursor);
        const uint32_t parent = peekU32(fileData, cursor + 4);
        cursor += 8;

        // FUN_7ff6e2186c24(+0x04), schema >= 345:
        // string +0x04, int32 +0x0c, int32 +0x08, then a count of
        // [string,int32] entries. The serializer subsequently writes its
        // local boolean before member +0x3e's byte vector.
        Kp750SerializedString nameField;
        if (!readSchema750String(fileData, cursor, fileData.size(), &nameField)) {
            folders.clear();
            break;
        }
        cursor = nameField.end;
        if (cursor + 12 > fileData.size()) {
            folders.clear();
            break;
        }
        const int32_t nameValueAt0c = peekI32(fileData, cursor);
        const int32_t valueAt08 = peekI32(fileData, cursor + 4);
        const int32_t entryCount = peekI32(fileData, cursor + 8);
        cursor += 12;
        if (entryCount < 0 || entryCount > (fileData.size() - cursor) / 8) {
            folders.clear();
            break;
        }
        QVector<KpFolderNameEntry> nameEntries;
        nameEntries.reserve(entryCount);
        for (int32_t entry = 0; entry < entryCount; ++entry) {
            Kp750SerializedString entryName;
            if (!readSchema750String(fileData, cursor, fileData.size(), &entryName)
                || entryName.end + 4 > fileData.size()) {
                folders.clear();
                break;
            }
            nameEntries.append({entryName.text, peekI32(fileData, entryName.end)});
            cursor = entryName.end + 4;
        }
        if (nameEntries.size() != entryCount || cursor + 5 > fileData.size()) {
            folders.clear();
            break;
        }
        const bool flagBeforeByteVector = fileData.at(int(cursor)) != 0;
        ++cursor;

        const int32_t variantLength = peekI32(fileData, cursor);
        cursor += 4;
        if (variantLength < 0 || cursor + qsizetype(variantLength) > fileData.size()) {
            folders.clear();
            break;
        }
        const QByteArray byteVector = fileData.mid(int(cursor), int(variantLength));
        cursor += variantLength;
        if (cursor + 14 > fileData.size()) {
            folders.clear();
            break;
        }
        const bool flag131 = fileData.at(int(cursor)) != 0;
        const uint32_t enum131a = peekU32(fileData, cursor + 1);
        const uint32_t enum131b = peekU32(fileData, cursor + 5);
        const uint8_t value131 = uint8_t(fileData.at(int(cursor + 9)));
        cursor += 10;
        Kp750SerializedString auxiliaryField;
        if (!readSchema750String(fileData, cursor, fileData.size(), &auxiliaryField)) {
            folders.clear();
            break;
        }
        cursor = auxiliaryField.end;
        if (cursor + 15 > fileData.size()) { // v291 bool + v302 fields + v750 u32
            folders.clear();
            break;
        }
        const bool flag291 = fileData.at(int(cursor)) != 0;
        const bool flag302a = fileData.at(int(cursor + 1)) != 0;
        const bool flag302b = fileData.at(int(cursor + 2)) != 0;
        const int32_t value302a = peekI32(fileData, cursor + 3);
        const int32_t value302b = peekI32(fileData, cursor + 7);
        const int32_t value750 = peekI32(fileData, cursor + 11);
        cursor += 15;
        folders.insert(id, { parent, nameField.text });
        if (records) {
            KpFolderRecord record;
            record.id = id;
            record.parentId = parent;
            record.name = nameField.text;
            record.nameValueAt0c = nameValueAt0c;
            record.valueAt08 = valueAt08;
            record.nameEntries = std::move(nameEntries);
            record.flagBeforeByteVector = flagBeforeByteVector;
            record.byteVector = byteVector;
            record.flag131 = flag131;
            record.enum131a = enum131a;
            record.enum131b = enum131b;
            record.value131 = value131;
            record.auxiliaryStringMarker = auxiliaryField.marker;
            record.auxiliaryString = auxiliaryField.text;
            record.flag291 = flag291;
            record.flag302a = flag302a;
            record.flag302b = flag302b;
            record.value302a = value302a;
            record.value302b = value302b;
            record.value750 = value750;
            record.serializedRecord = fileData.mid(int(recordStart),
                                                   int(cursor - recordStart));
            records->append(record);
        }
    }
    if (folders.size() != int(count) && warnings)
        warnings->append(KpImporter::tr("schema-750 folder table is incomplete"));
    if (folders.size() != int(count) && records)
        records->clear();
    return folders;
}

QHash<uint32_t, KpFolder> parseKpFolderTableLegacy(const QByteArray &fileData,
                                                    qsizetype archiveEnd,
                                                    uint32_t schemaVersion,
                                                    QVector<KpFolderRecord> *records,
                                                    QStringList *warnings)
{
    QHash<uint32_t, KpFolder> folders;
    constexpr uint32_t marker = 0x98638811u;
    qsizetype suffixBytes = schemaVersion < 292 ? 25
        : (schemaVersion < 315 ? 26 : (schemaVersion < 439 ? 36
           : (schemaVersion == 440 ? 35 : (schemaVersion == 479 ? 47 : 49))));
    const QByteArray suffixPrefix = schemaVersion < 439
        ? QByteArray::fromHex("00010100000001000000")
        : QByteArray::fromHex("010100000001000000");
    if (archiveEnd < 0 || archiveEnd + 20 > fileData.size()
        || peekU32(fileData, archiveEnd) != marker
        || peekU32(fileData, archiveEnd + 4) != 0
        || peekU32(fileData, archiveEnd + 8) != marker
        || peekU32(fileData, archiveEnd + 16) != 1)
        return folders;
    const uint32_t count = peekU32(fileData, archiveEnd + 12);
    // Schema 503 has two native folder-record profiles.  The outer schema is
    // identical; the serializer mode selects either the 49-byte suffix
    // (twelve leading zeroes) or the 47-byte suffix (fourteen).  Select from
    // their explicit first-record discriminator, never by re-synchronising.
    if (schemaVersion == 503 && count > 0) {
        const qsizetype first = archiveEnd + 20;
        if (first + 8 > fileData.size()) return folders;
        const uint32_t nameBytes = peekU32(fileData, first + 4);
        const qsizetype suffixStart = first + 8 + qsizetype(nameBytes);
        if (nameBytes > uint32_t(fileData.size() - (first + 8))
            || suffixStart + 49 > fileData.size())
            return folders;
        if (fileData.mid(int(suffixStart), 12) == QByteArray(12, '\0')
            && fileData.at(int(suffixStart + 12)) == '\x01') {
            suffixBytes = 49;
        } else if (fileData.mid(int(suffixStart), 14) == QByteArray(14, '\0')
                   && fileData.at(int(suffixStart + 14)) == '\x01') {
            suffixBytes = 47;
        } else {
            return folders;
        }
    }
    if (count > uint32_t((fileData.size() - (archiveEnd + 20)) / (8 + suffixBytes)))
        return folders;
    qsizetype cursor = archiveEnd + 20;
    for (uint32_t index = 0; index < count; ++index) {
        const qsizetype start = cursor;
        if (cursor + 8 > fileData.size()) { folders.clear(); break; }
        const uint32_t id = peekU32(fileData, cursor);
        const uint32_t nameBytes = peekU32(fileData, cursor + 4);
        cursor += 8;
        if (nameBytes > uint32_t(fileData.size() - cursor)
            || cursor + qsizetype(nameBytes) + suffixBytes > fileData.size()) {
            folders.clear();
            break;
        }
        const QString name = decodeKpText(fileData.mid(int(cursor), int(nameBytes)));
        cursor += nameBytes;
        const QByteArray suffix = fileData.mid(int(cursor), int(suffixBytes));
        const bool validPrefix = schemaVersion == 503 && suffixBytes == 47
            ? suffix.startsWith(QByteArray(14, '\0')) && suffix.at(14) == '\x01'
            : schemaVersion >= 479
            ? suffix.startsWith(QByteArray(12, '\0')) && suffix.at(12) == '\x01'
            : suffix.startsWith(suffixPrefix)
                && suffix.mid(suffixPrefix.size(), 12) == QByteArray(12, '\0');
        if (!validPrefix) {
            folders.clear();
            break;
        }
        cursor += suffixBytes;
        folders.insert(id, {0, name});
        if (records) {
            KpFolderRecord record;
            record.id = id;
            record.name = name;
            if (schemaVersion < 479) {
                const qsizetype valueOffset = suffixPrefix.size() + 12;
                record.value302a = int(uint8_t(suffix.at(int(valueOffset))))
                    | (int(uint8_t(suffix.at(int(valueOffset + 1)))) << 8)
                    | (int(uint8_t(suffix.at(int(valueOffset + 2)))) << 16);
                record.flag302a = suffixBytes > valueOffset + 3
                    && suffix.at(int(valueOffset + 3)) != 0;
            }
            record.serializedRecord = fileData.mid(int(start), int(cursor - start));
            records->append(record);
        }
    }
    if (folders.isEmpty() && count > 0 && warnings) {
        warnings->append(KpImporter::tr("legacy KP folder table is incomplete"));
    }
    return folders;
}

QHash<uint32_t, KpFolder> parseKpFolderTable597(const QByteArray &fileData,
                                                qsizetype archiveEnd,
                                                uint32_t schemaVersion,
                                                QVector<KpFolderRecord> *records,
                                                QStringList *warnings)
{
    QHash<uint32_t, KpFolder> folders;
    if (archiveEnd < 0 || archiveEnd + 16 > fileData.size()
        || peekU32(fileData, archiveEnd) != peekU32(fileData, archiveEnd + 8)
        || peekU32(fileData, archiveEnd + 4) != 0)
        return folders;
    const uint32_t count = peekU32(fileData, archiveEnd + 12);
    if (count > uint32_t((fileData.size() - (archiveEnd + 16)) / 44))
        return folders;
    qsizetype cursor = archiveEnd + 16;
    for (uint32_t index = 0; index < count; ++index) {
        const qsizetype start = cursor;
        if (cursor + 8 > fileData.size()) { folders.clear(); break; }
        const uint32_t id = peekU32(fileData, cursor);
        const uint32_t parent = peekU32(fileData, cursor + 4);
        cursor += 8;
        Kp750SerializedString name;
        if (!readKpStringForVersion(fileData, cursor, fileData.size(), schemaVersion, &name)) {
            folders.clear(); break;
        }
        cursor = name.end;
        if (cursor + 13 > fileData.size()
            || fileData.mid(int(cursor), 13) != QByteArray(13, '\0')) {
            folders.clear(); break;
        }
        cursor += 13;
        if (cursor + 4 > fileData.size()) { folders.clear(); break; }
        const int32_t variantLength = peekI32(fileData, cursor);
        cursor += 4;
        if (variantLength < 0 || cursor + qsizetype(variantLength) > fileData.size()) {
            folders.clear(); break;
        }
        const QByteArray byteVector = fileData.mid(int(cursor), variantLength);
        cursor += variantLength;
        if (cursor + 10 > fileData.size()) { folders.clear(); break; }
        const bool flag131 = fileData.at(int(cursor)) != 0;
        const uint32_t enum131a = peekU32(fileData, cursor + 1);
        const uint32_t enum131b = peekU32(fileData, cursor + 5);
        const uint8_t value131 = uint8_t(fileData.at(int(cursor + 9)));
        cursor += 10;
        Kp750SerializedString auxiliary;
        if (!readKpStringForVersion(fileData, cursor, fileData.size(), schemaVersion,
                                    &auxiliary)) {
            folders.clear(); break;
        }
        cursor = auxiliary.end;
        if (cursor + 11 > fileData.size()) { folders.clear(); break; }
        const bool flag291 = fileData.at(int(cursor)) != 0;
        const bool flag302a = fileData.at(int(cursor + 1)) != 0;
        const bool flag302b = fileData.at(int(cursor + 2)) != 0;
        const int32_t value302a = peekI32(fileData, cursor + 3);
        const int32_t value302b = peekI32(fileData, cursor + 7);
        cursor += 11;
        folders.insert(id, {parent, name.text});
        if (records) {
            KpFolderRecord record;
            record.id = id;
            record.parentId = parent;
            record.name = name.text;
            record.byteVector = byteVector;
            record.flag131 = flag131;
            record.enum131a = enum131a;
            record.enum131b = enum131b;
            record.value131 = value131;
            record.auxiliaryStringMarker = auxiliary.marker;
            record.auxiliaryString = auxiliary.text;
            record.flag291 = flag291;
            record.flag302a = flag302a;
            record.flag302b = flag302b;
            record.value302a = value302a;
            record.value302b = value302b;
            record.serializedRecord = fileData.mid(int(start), int(cursor - start));
            records->append(record);
        }
    }
    if (folders.isEmpty() && count > 0 && warnings)
        warnings->append(KpImporter::tr("schema-597 folder table is incomplete"));
    return folders;
}

QHash<uint32_t, KpFolder> parseOlsFolderTable(const QByteArray &fileData,
                                              qsizetype offset,
                                              uint32_t schemaVersion,
                                              QVector<KpFolderRecord> *records,
                                              QStringList *warnings)
{
    QHash<uint32_t, KpFolder> folders;
    if (records) records->clear();
    constexpr uint32_t kFolderSentinel = 0x98638811u;
    if (offset < 0 || offset + 8 > fileData.size()
        || peekU32(fileData, offset) != kFolderSentinel)
        return folders;

    qsizetype cursor = offset + 4;
    const int32_t count = peekI32(fileData, cursor);
    cursor += 4;
    if (count < 0) return folders;

    auto fail = [&]() {
        folders.clear();
        if (records) records->clear();
        if (warnings)
            warnings->append(KpImporter::tr("OLS folder table is invalid"));
    };
    auto readName = [&](Kp750SerializedString *out) {
        if (schemaVersion >= 476) {
            qsizetype end = 0;
            return readSchema750StructuredString(fileData, cursor, fileData.size(),
                                                 out, &end) && (cursor = end, true);
        }
        return readLegacyKpString(fileData, cursor, fileData.size(), out)
            && (cursor = out->end, true);
    };

    for (int32_t index = 0; index < count; ++index) {
        const qsizetype recordStart = cursor;
        if (cursor + 9 > fileData.size()) { fail(); return folders; }
        const uint32_t id = peekU32(fileData, cursor);
        const uint32_t parent = peekU32(fileData, cursor + 4);
        cursor += 8;

        Kp750SerializedString name;
        if (!readName(&name)) { fail(); return folders; }
        ++cursor; // dummy Bool

        QByteArray byteVector;
        if (schemaVersion >= 84) {
            if (cursor + 4 > fileData.size()) { fail(); return folders; }
            const int32_t length = peekI32(fileData, cursor);
            cursor += 4;
            if (length < 0 || cursor + qsizetype(length) > fileData.size()) {
                fail(); return folders;
            }
            byteVector = fileData.mid(int(cursor), length);
            cursor += length;
        }

        bool flag131 = false;
        uint32_t enum131a = 0, enum131b = 0;
        uint8_t value131 = 0;
        Kp750SerializedString auxiliary;
        if (schemaVersion >= 131) {
            if (cursor + 10 > fileData.size()) { fail(); return folders; }
            flag131 = fileData.at(int(cursor)) != 0;
            enum131a = peekU32(fileData, cursor + 1);
            enum131b = peekU32(fileData, cursor + 5);
            value131 = uint8_t(fileData.at(int(cursor + 9)));
            cursor += 10;
            if (!readKpStringForVersion(fileData, cursor, fileData.size(),
                                         schemaVersion, &auxiliary)) {
                fail(); return folders;
            }
            cursor = auxiliary.end;
        }

        bool flag291 = false;
        if (schemaVersion >= 291) {
            if (cursor + 1 > fileData.size()) { fail(); return folders; }
            flag291 = fileData.at(int(cursor++)) != 0;
        }

        bool flag302a = false, flag302b = false;
        int32_t value302a = 0, value302b = 0;
        if (schemaVersion >= 302) {
            if (cursor + 11 > fileData.size()) { fail(); return folders; }
            flag302a = fileData.at(int(cursor)) != 0;
            flag302b = fileData.at(int(cursor + 1)) != 0;
            value302a = peekI32(fileData, cursor + 3);
            value302b = peekI32(fileData, cursor + 7);
            cursor += 11;
        }

        int32_t value750 = 0;
        if (schemaVersion >= 750) {
            if (cursor + 4 > fileData.size()) { fail(); return folders; }
            value750 = peekI32(fileData, cursor);
            cursor += 4;
        }

        folders.insert(id, {parent, name.text});
        if (records) {
            KpFolderRecord record;
            record.id = id;
            record.parentId = parent;
            record.name = name.text;
            record.flagBeforeByteVector = true;
            record.byteVector = byteVector;
            record.flag131 = flag131;
            record.enum131a = enum131a;
            record.enum131b = enum131b;
            record.value131 = value131;
            record.auxiliaryStringMarker = auxiliary.marker;
            record.auxiliaryString = auxiliary.text;
            record.flag291 = flag291;
            record.flag302a = flag302a;
            record.flag302b = flag302b;
            record.value302a = value302a;
            record.value302b = value302b;
            record.value750 = value750;
            record.serializedRecord = fileData.mid(int(recordStart),
                                                   int(cursor - recordStart));
            records->append(record);
        }
    }
    return folders;
}

QHash<uint32_t, QString> resolveKpFolderPaths(
    const QHash<uint32_t, KpFolder> &folders)
{
    QHash<uint32_t, QString> paths;
    for (auto it = folders.cbegin(); it != folders.cend(); ++it) {
        QStringList parts;
        uint32_t cur = it.key();
        for (int depth = 0; depth < 64 && folders.contains(cur); ++depth) {
            const KpFolder &f = folders.value(cur);
            // A folder whose parent is not itself a folder is a WinOLS system
            // root ("My maps" / "Hexdump"); treat it as the tree root and don't
            // emit its name, so real folders sit at the top level.
            if (f.parentId == cur || !folders.contains(f.parentId)) break;
            if (!f.name.isEmpty()) parts.prepend(f.name);
            cur = f.parentId;
        }
        paths.insert(it.key(), parts.join(QLatin1Char('/')));
    }
    return paths;
}

}
