/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "KpArchiveReader.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>

namespace ols {

struct KpFolderNameEntry {
    QString text;
    int32_t value = 0;
};

struct KpFolderRecord {
    uint32_t id = 0;
    uint32_t parentId = 0;
    QString name;
    int32_t nameValueAt0c = 0;
    int32_t valueAt08 = 0;
    QVector<KpFolderNameEntry> nameEntries;
    bool flagBeforeByteVector = false;
    QByteArray byteVector;
    bool flag131 = false;
    uint32_t enum131a = 0;
    uint32_t enum131b = 0;
    uint8_t value131 = 0;
    int32_t auxiliaryStringMarker = 0;
    QString auxiliaryString;
    bool flag291 = false;
    bool flag302a = false;
    bool flag302b = false;
    int32_t value302a = 0;
    int32_t value302b = 0;
    int32_t value750 = 0;
    QByteArray serializedRecord;
};

struct KpFolder {
    uint32_t parentId = 0;
    QString  name;
};

QHash<uint32_t, KpFolder> parseKpFolderTable(const QByteArray &fileData,
                                             qsizetype archiveEnd,
                                             uint32_t formatVersion,
                                             QVector<KpFolderRecord> *records,
                                             QStringList *warnings);

QHash<uint32_t, KpFolder> parseKpFolderTableLegacy(const QByteArray &fileData,
                                                   qsizetype archiveEnd,
                                                   uint32_t schemaVersion,
                                                   QVector<KpFolderRecord> *records,
                                                   QStringList *warnings);

QHash<uint32_t, KpFolder> parseKpFolderTable597(const QByteArray &fileData,
                                                qsizetype archiveEnd,
                                                uint32_t schemaVersion,
                                                QVector<KpFolderRecord> *records,
                                                QStringList *warnings);

// Resolve each folder id to a "/"-delimited path (no leading slash), matching
// the convention MapInfo::folderPath uses for A2L groups and XDF categories.
QHash<uint32_t, QString> resolveKpFolderPaths(
    const QHash<uint32_t, KpFolder> &folders);

// Parse the OLS loader's folder array immediately following TAG_POSTZIP_HDR.
QHash<uint32_t, KpFolder> parseOlsFolderTable(const QByteArray &fileData,
                                              qsizetype offset,
                                              uint32_t schemaVersion,
                                              QVector<KpFolderRecord> *records,
                                              QStringList *warnings);

}
