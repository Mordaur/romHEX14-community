/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "OlsProjectBuilder.h"
#include "OlsImporter.h"
#include "../../project.h"

#include <QDateTime>
#include <QFileInfo>

namespace ols {

static void capturePrimarySegments(const QVector<OlsSegment> &segments,
                                    QVector<OlsSegmentSnapshot> &out)
{
    for (const auto &seg : segments) {
        if (!seg.isPrimary) continue;
        OlsSegmentSnapshot snap;
        snap.flashBase = seg.flashBase;
        snap.preamble  = seg.preamble;
        snap.rawBytes  = seg.data;
        out.append(snap);
    }
}

// WinOLS version names are full paths ("folder1\Original"); split them so the
// version list can render real (recursive) version folders.
static void splitVersionName(const QString &raw, QString *folder, QString *leaf)
{
    QString s = raw;
    s.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const int slash = s.lastIndexOf(QLatin1Char('/'));
    if (slash >= 0) {
        *folder = s.left(slash);
        *leaf = s.mid(slash + 1);
    } else {
        folder->clear();
        *leaf = s;
    }
    if (leaf->isEmpty()) *leaf = QStringLiteral("Version");
}

QVector<Project *> buildProjectsFromOlsImport(const OlsImportResult &result,
                                              const QString &sourcePath,
                                              QObject *parent)
{
    QVector<Project *> out;
    if (result.versions.isEmpty())
        return out;

    auto *p = new Project(parent);

    QString name = QFileInfo(sourcePath).completeBaseName();
    if (name.isEmpty())
        name = QFileInfo(result.metadata.originalFileName).completeBaseName();
    if (name.isEmpty())
        name = QStringLiteral("Imported OLS");
    p->name      = name;
    p->romPath   = sourcePath;
    p->createdAt = QDateTime::currentDateTime();
    p->createdBy = qEnvironmentVariable("USERNAME",
                       qEnvironmentVariable("USER", QStringLiteral("Unknown")));

    const auto &md = result.metadata;
    p->brand        = md.make;
    p->model        = md.model;
    p->transmission = md.transmission;
    p->engineCode   = md.engineCode;
    p->ecuType      = md.ecuName;
    p->ecuProducer  = md.manufacturer;
    p->ecuNrEcu     = md.hwNumber;
    p->ecuSwNumber  = md.swNumber;
    p->ecuNrProd    = md.productionNo;
    bool yearOk = false;
    const int yearN = md.year.toInt(&yearOk);
    if (yearOk) p->year = yearN;

    if (!md.notes.isEmpty())              p->notes = md.notes;
    else if (!md.importComment.isEmpty()) p->notes = md.importComment;

    const auto &v0 = result.versions[0];
    p->byteOrder    = v0.byteOrder;
    p->baseAddress  = v0.baseAddress;
    p->currentData  = v0.romData;
    p->originalData = v0.romData;
    p->maps         = v0.maps;
    p->refreshMapLinkReferences();
    capturePrimarySegments(v0.segments, p->olsSegments);

    // Every OLS version is a first-class, editable version (version 0 is the
    // active one; WinOLS "Open version" switches between them).
    p->versions.clear();
    ProjectVersion pv0;
    splitVersionName(v0.name, &pv0.folderPath, &pv0.name);
    if (pv0.name.isEmpty()) pv0.name = QStringLiteral("Original");
    pv0.created = QDateTime::currentDateTime();
    pv0.data    = v0.romData;
    capturePrimarySegments(v0.segments, pv0.olsSegments);
    p->versions.append(pv0);
    p->activeVersion   = 0;
    p->originalVersion = 0;

    for (int i = 1; i < result.versions.size(); ++i) {
        const auto &v = result.versions[i];
        ProjectVersion pv;
        splitVersionName(v.name, &pv.folderPath, &pv.name);
        if (pv.name.isEmpty())
            pv.name = QStringLiteral("Version %1").arg(i);
        pv.created = QDateTime::currentDateTime();
        pv.data    = v.romData;
        capturePrimarySegments(v.segments, pv.olsSegments);
        p->versions.append(pv);
    }

    out.append(p);
    return out;
}

} // namespace ols
