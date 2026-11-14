/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "io/ols/FolderCodec.h"

#include <QCoreApplication>
#include <QDebug>

#include <cstdio>

namespace {

void putU32(QByteArray &bytes, uint32_t value)
{
    bytes.append(char(value & 0xff));
    bytes.append(char((value >> 8) & 0xff));
    bytes.append(char((value >> 16) & 0xff));
    bytes.append(char((value >> 24) & 0xff));
}

void putString(QByteArray &bytes, const QByteArray &text, bool legacy)
{
    putU32(bytes, uint32_t(text.size()));
    bytes.append(text);
    if (legacy && !text.isEmpty())
        bytes.append(char(0));
}

void putFolder(QByteArray &bytes, uint32_t id, uint32_t parent,
               const QByteArray &name, uint32_t schema)
{
    putU32(bytes, id);
    putU32(bytes, parent);

    // CFolderRef structured string: primary string, two scalar members,
    // followed by an empty string/int32 entry vector.
    const bool legacyString = schema < 439;
    putString(bytes, name, legacyString);
    if (schema >= 476) {
        if (schema >= 345) {
            putU32(bytes, 0x11);
            putU32(bytes, 0x22);
        }
        putU32(bytes, 0);
    }

    // Folder record fields gated at 84, 131, 291, 302 and 750.
    bytes.append(char(0));             // flag before byte vector
    if (schema >= 84) {
        putU32(bytes, 0);              // byte vector length
    }
    if (schema >= 131) {
        bytes.append(char(0));         // v131 flag
        putU32(bytes, 1);              // v131 enum/value
        putU32(bytes, 2);              // v131 enum/value
        bytes.append(char(3));         // v131 byte
        putString(bytes, QByteArray(), schema < 439); // auxiliary string
    }
    if (schema >= 291)
        bytes.append(char(0));         // v291 flag
    if (schema >= 302) {
        bytes.append(char(0));         // v302 flag
        bytes.append(char(0));         // v302 flag
        bytes.append(char(0));         // v302 padding/alignment byte
        putU32(bytes, 4);              // v302 value
        putU32(bytes, 5);              // v302 value
    }
    if (schema >= 750)
        putU32(bytes, 6);              // v750 value
}

QByteArray makeTable(uint32_t schema)
{
    QByteArray bytes;
    putU32(bytes, 0x98638811u);
    putU32(bytes, 2);
    putFolder(bytes, 10, 10, "Engine", schema);
    putFolder(bytes, 11, 10, "Fuel", schema);
    return bytes;
}

bool check(bool condition, const char *message)
{
    if (!condition)
        std::fprintf(stderr, "%s\n", message);
    return condition;
}

bool testNestedFolders()
{
    const QByteArray fixture = makeTable(750);
    QVector<ols::KpFolderRecord> records;
    QStringList warnings;
    const QHash<uint32_t, ols::KpFolder> folders = ols::parseOlsFolderTable(
        fixture, 0, 750, &records, &warnings);
    const QHash<uint32_t, QString> paths = ols::resolveKpFolderPaths(folders);

    return check(warnings.isEmpty(), "valid folder table produced warnings")
        && check(folders.size() == 2, "two folders were not decoded")
        && check(records.size() == 2, "folder records were not retained")
        && check(paths.value(10).isEmpty(), "root folder path is wrong")
        && check(paths.value(11) == "Fuel", "nested folder path is wrong")
        && check(records.at(1).value750 == 6, "schema-750 field was not decoded");
}

bool testSchemaGates()
{
    const uint32_t schemas[] = {83, 84, 130, 131, 290, 291, 301, 302,
                                749, 750};
    for (const uint32_t schema : schemas) {
        QStringList warnings;
        const QHash<uint32_t, ols::KpFolder> folders = ols::parseOlsFolderTable(
            makeTable(schema), 0, schema, nullptr, &warnings);
        if (!check(warnings.isEmpty(), "schema gate fixture produced warnings")
            || !check(folders.size() == 2, "schema gate fixture lost folders"))
            return false;
    }
    return true;
}

bool testMalformedTable()
{
    QByteArray bytes = makeTable(750);
    bytes.chop(1);
    QStringList warnings;
    const QHash<uint32_t, ols::KpFolder> folders = ols::parseOlsFolderTable(
        bytes, 0, 750, nullptr, &warnings);
    return check(folders.isEmpty(), "truncated folder table was accepted")
        && check(!warnings.isEmpty(), "truncated folder table had no warning");
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const bool ok = testNestedFolders() && testSchemaGates() && testMalformedTable();
    qInfo().noquote() << (ok ? "OLS folder tests passed" : "OLS folder tests failed");
    return ok ? 0 : 1;
}
