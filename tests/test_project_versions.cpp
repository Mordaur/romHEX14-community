/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// WinOLS-style version model: every version is editable, switching commits
// the active buffer, and As original / Swap follow the native semantics.
#include <QCoreApplication>
#include <QDebug>
#include <QBuffer>

#include "../src/project.h"
#include "../src/io/ols/OlsProjectImporter.h"
#include "../src/io/ols/OlsProjectBuilder.h"

static int failures = 0, passes = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { qCritical() << "FAIL:" << msg; ++failures; } \
    else { qDebug() << "  OK:" << msg; ++passes; } \
} while (0)

static QByteArray rom(char fill, int n = 16)
{
    return QByteArray(n, fill);
}

static void testMigration()
{
    qDebug() << "\n=== legacy migration ===";
    Project p;
    p.currentData  = rom('W');
    p.originalData = rom('O');
    p.finalizeVersionModel();
    CHECK(p.versions.size() == 2 && p.activeVersionIndex() == 1
              && p.originalVersionIndex() == 0,
          "working + original promoted into versions");
    CHECK(p.versions[0].data == rom('O') && p.versions[1].data == rom('W'),
          "promoted data preserved");

    Project q;
    q.currentData  = rom('X');
    q.originalData = rom('X');
    q.finalizeVersionModel();
    CHECK(q.versions.size() == 1 && q.activeVersionIndex() == 0,
          "identical original/working produces one version");
}

static void testSwitchCommits()
{
    qDebug() << "\n=== active version switching ===";
    Project p;
    p.currentData  = rom('O');
    p.originalData = rom('O');
    p.finalizeVersionModel();                 // one version (Original)
    p.snapshotVersion(QStringLiteral("Tune"));
    CHECK(p.versions.size() == 2 && p.activeVersionIndex() == 1,
          "duplicate activates the copy");

    p.currentData[0] = 'T';                   // edit the active (copy)
    p.setActiveVersion(0);
    CHECK(p.versionData(1) == QByteArray("T") + rom('O').mid(1),
          "edits committed to the version before switching");
    CHECK(p.currentData == rom('O'), "switching loads the other version");

    p.setActiveVersion(1);
    CHECK(p.currentData[0] == 'T', "switching back restores the edit");
}

static void testOperations()
{
    qDebug() << "\n=== duplicate / delete / swap / as-original ===";
    Project p;
    p.currentData  = rom('A');
    p.originalData = rom('A');
    p.finalizeVersionModel();
    p.duplicateVersion(0, QStringLiteral("B"));
    p.duplicateVersion(0, QStringLiteral("C"));
    CHECK(p.versions.size() == 3, "duplicates appended");

    const int before = p.versions.size();
    CHECK(p.deleteVersion(1) && p.versions.size() == before - 1,
          "delete removes a version");
    CHECK(p.activeVersionIndex() >= 0
              && p.activeVersionIndex() < p.versions.size(),
          "active index stays valid after delete");

    Project s;
    s.currentData = rom('1'); s.originalData = rom('1');
    s.finalizeVersionModel();
    s.duplicateVersion(0, QStringLiteral("2"));
    const QByteArray d0 = s.versionData(0), d1 = s.versionData(1);
    CHECK(s.swapVersions(0, 1) && s.versionData(0) == d1
              && s.versionData(1) == d0,
          "swap exchanges hexdump data");

    Project o;
    o.currentData = rom('O'); o.originalData = rom('O');
    o.finalizeVersionModel();
    o.duplicateVersion(0, QStringLiteral("Tune"));
    o.versionData(1);   // ensure committed on activation
    o.setActiveVersion(1);
    o.currentData[0] = 'T';
    o.setOriginalVersion(1);
    CHECK(o.versionData(0)[0] == 'T' && o.versionData(1)[0] == 'O',
          "As original swaps data with the original version");
    CHECK(o.originalVersionIndex() == 0,
          "As original keeps the version metadata in place");

    Project one;
    one.currentData = rom('X'); one.originalData = rom('X');
    one.finalizeVersionModel();
    CHECK(!one.deleteVersion(0), "last version cannot be deleted");
}

static void testOlsImportVersions()
{
    qDebug() << "\n=== OLS multi-version import ===";
    ols::OlsImportResult res;
    auto makeVersion = [](const QString &name, char fill) {
        ols::OlsVersion v;
        v.name = name;
        v.romData = rom(fill);
        return v;
    };
    res.versions.append(makeVersion(QStringLiteral("folder1\\Original"), 'A'));
    res.versions.append(makeVersion(QStringLiteral("folder1\\Tune"),     'B'));
    res.versions.append(makeVersion(QStringLiteral("folder2\\Tune2"),    'C'));

    const QVector<Project *> projects =
        ols::buildProjectsFromOlsImport(res, QStringLiteral("/tmp/x.ols"), nullptr);
    CHECK(projects.size() == 1, "one project per OLS file");
    if (projects.size() == 1) {
        Project *p = projects.first();
        CHECK(p->versions.size() == 3, "all OLS versions imported");
        CHECK(p->activeVersionIndex() == 0 && p->originalVersionIndex() == 0,
              "version 0 is active and original");
        CHECK(p->currentData == rom('A') && p->versionData(1) == rom('B')
                  && p->versionData(2) == rom('C'),
              "per-version ROM data mapped");
        delete p;
    }
}

static void testSaveLoadRoundTrip()
{
    qDebug() << "\n=== .rx14proj version round-trip ===";
    Project p;
    p.filePath = QStringLiteral("/tmp/version-test.rx14proj");
    p.name = QStringLiteral("VersionTest");
    p.currentData  = rom('A');
    p.originalData = rom('A');
    p.finalizeVersionModel();
    p.duplicateVersion(0, QStringLiteral("Tune"));
    p.currentData[0] = 'T';
    p.commitActiveVersion();

    QBuffer buf;
    buf.open(QIODevice::ReadWrite);
    QString err;
    CHECK(p.saveToStream(&buf, &err), QString("saveToStream: %1").arg(err));

    buf.seek(0);
    Project *loaded = Project::loadFromStream(&buf);
    CHECK(loaded != nullptr, "loadFromStream succeeds");
    if (loaded) {
        CHECK(loaded->versions.size() == 2, "versions persisted");
        CHECK(loaded->activeVersionIndex() == 1
                  && loaded->originalVersionIndex() == 0,
              "active/original indices persisted");
        CHECK(loaded->currentData[0] == 'T' && loaded->originalData == rom('A'),
              "active buffer and original reference restored");
        delete loaded;
    }
}

static void testVersionMetadata()
{
    qDebug() << "\n=== version folders / properties ===";
    Project p;
    p.currentData  = rom('A');
    p.originalData = rom('A');
    p.finalizeVersionModel();
    p.duplicateVersion(0, QStringLiteral("Tune"));
    p.versions[1].folderPath  = QStringLiteral("Stage 1/High torque");
    p.versions[1].state       = QStringLiteral("autoimport");
    p.versions[1].description = QStringLiteral("map pack v2");
    p.versions[1].linkedFiles = {QStringLiteral("/tmp/dyno.csv")};

    QBuffer buf;
    buf.open(QIODevice::ReadWrite);
    QString err;
    CHECK(p.saveToStream(&buf, &err), "save with metadata");
    buf.seek(0);
    Project *loaded = Project::loadFromStream(&buf);
    CHECK(loaded && loaded->versions.size() == 2, "metadata file loads");
    if (loaded && loaded->versions.size() == 2) {
        const auto &v = loaded->versions[1];
        CHECK(v.folderPath == "Stage 1/High torque"
                  && v.state == "autoimport"
                  && v.description == "map pack v2"
                  && v.linkedFiles.size() == 1,
              "folder/state/description/linked files persisted");
    }
    delete loaded;
}

static void testChangedMaps()
{
    qDebug() << "\n=== changed maps per version ===";
    Project p;
    p.currentData  = rom('A');
    p.originalData = rom('A');
    p.finalizeVersionModel();

    MapInfo m;
    m.name = "Limit";
    m.address = 0;
    m.dimensions = {2, 1};
    m.dataSize = 1;
    m.length = 2;
    p.maps.append(m);

    p.duplicateVersion(0, QStringLiteral("Tune"));
    p.currentData[0] = 'B';
    p.commitActiveVersion();
    CHECK(p.changedMapsForVersion(0).isEmpty(), "original has no changed maps");
    CHECK(p.changedMapsForVersion(1) == QStringList{QStringLiteral("Limit")},
          "edited version reports the changed map");
}

static void testMapMetadata()
{
    qDebug() << "\n=== map metadata persistence ===";
    Project p;
    p.currentData = rom('A');
    p.originalData = rom('A');
    p.finalizeVersionModel();
    MapInfo m;
    m.name = "Switch";
    m.type = "VALUE";
    m.address = 0;
    m.dimensions = {1, 1};
    m.dataSize = 1;
    m.cellDataType = 1;
    m.viewMode = 2;
    m.rightWindow = 1;
    m.valueNames = {{1, QStringLiteral("On")}, {2, QStringLiteral("Off")}};
    p.maps.append(m);

    QBuffer buf;
    buf.open(QIODevice::ReadWrite);
    QString err;
    CHECK(p.saveToStream(&buf, &err), "save map metadata");
    buf.seek(0);
    Project *loaded = Project::loadFromStream(&buf);
    CHECK(loaded && loaded->maps.size() == 1, "map metadata loads");
    if (loaded && loaded->maps.size() == 1) {
        const MapInfo &lm = loaded->maps[0];
        CHECK(lm.viewMode == 2 && lm.rightWindow == 1,
              "viewMode/rightWindow persisted");
        CHECK(lm.valueNames.size() == 2 && lm.valueNames[0].second == "On",
              "value-name table persisted");
    }
    delete loaded;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testMigration();
    testSwitchCommits();
    testOperations();
    testOlsImportVersions();
    testSaveLoadRoundTrip();
    testVersionMetadata();
    testChangedMaps();
    testMapMetadata();
    qDebug() << "\n" << passes << "passed," << failures << "failed";
    return failures ? 1 : 0;
}
