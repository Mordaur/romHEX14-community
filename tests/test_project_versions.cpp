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
#include <utility>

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

static void testMapIdentityAndLinks()
{
    qDebug() << "\n=== stable map ids / link refs ===";
    Project p;
    p.currentData = rom('A');
    p.originalData = p.currentData;

    MapInfo a;
    a.name = "A";
    a.type = "VALUE";
    a.address = 0;
    a.dimensions = {1, 1};
    a.dataSize = 1;
    a.cellDataType = 1;
    MapInfo b = a; b.name = "B"; b.address = 1;
    MapInfo c = a; c.name = "C"; c.address = 2;

    a.mapLink = 100000001;   // factor link to B
    b.mapLink = 2;           // offset link to C
    p.maps = {a, b, c};
    p.refreshMapLinkReferences();

    CHECK(p.maps[0].uid != p.maps[1].uid && p.maps[1].uid != p.maps[2].uid,
          "maps receive unique stable UIDs");
    CHECK(p.maps[0].mapLinkUid == p.maps[1].uid && p.maps[0].mapLinkMultiply,
          "factor link resolves to target UID");
    CHECK(p.maps[1].mapLinkUid == p.maps[2].uid && !p.maps[1].mapLinkMultiply,
          "offset link resolves to target UID");
    CHECK(p.maps[0].mapLink == 100000001 && p.maps[1].mapLink == 2,
          "WinOLS indices remain in sync");

    // Delete the first map: B's link must follow C to its new index, not keep
    // pointing at the stale numeric slot.
    p.maps.removeAt(0);
    p.refreshMapLinkReferences();
    CHECK(p.maps.size() == 2, "map deleted");
    CHECK(p.maps[0].mapLinkUid == p.maps[1].uid && p.maps[0].mapLink == 1,
          "offset link follows target after deletion");
    CHECK(p.maps[0].mapLinkUid != a.uid, "link to deleted map is gone");

    Project reordered;
    reordered.maps = p.maps;
    std::swap(reordered.maps[0], reordered.maps[1]);
    reordered.refreshMapLinkReferences();
    CHECK(reordered.maps[1].mapLinkUid == reordered.maps[0].uid
              && reordered.maps[1].mapLink == 0,
          "link index follows a map reorder");

    LinkedRom lr;
    lr.label = "Linked";
    lr.mapOffsetsByUid["uid-linked"] = 0x300;
    lr.mapConfidenceByUid["uid-linked"] = 95;
    lr.mapOffsets["B"] = 0x400;              // legacy name key
    lr.mapConfidence["B"] = 80;              // legacy name key
    p.linkedRoms.append(lr);
    p.refreshMapLinkReferences();
    CHECK(p.linkedRoms[0].mapOffsetsByUid.value(p.maps[0].uid) == 0x400,
          "legacy name offset upgrades to map UID");
    CHECK(p.linkedRoms[0].mapConfidenceByUid.value(p.maps[0].uid) == 80,
          "legacy name confidence upgrades to map UID");

    QBuffer buf;
    buf.open(QIODevice::ReadWrite);
    QString err;
    CHECK(p.saveToStream(&buf, &err), "save stable map links");
    buf.seek(0);
    Project *loaded = Project::loadFromStream(&buf);
    CHECK(loaded && loaded->maps.size() == 2, "stable map links load");
    if (loaded && loaded->maps.size() == 2) {
        CHECK(loaded->maps[0].uid == p.maps[0].uid
                  && loaded->maps[1].uid == p.maps[1].uid,
              "map UIDs persisted");
        CHECK(loaded->maps[0].mapLinkUid == p.maps[1].uid
                  && loaded->maps[0].mapLink == 1,
              "stable link target persisted and re-indexed");
        CHECK(loaded->linkedRoms.size() == 1, "linked ROM loads");
        if (loaded->linkedRoms.size() == 1) {
            MapInfo uidMap = a; uidMap.uid = "uid-linked"; uidMap.name = "Same";
            const uint32_t *uidOff = loaded->linkedRoms[0].offsetFor(uidMap);
            CHECK(uidOff && *uidOff == 0x300,
                  "UID-keyed linked ROM offset persists");
            CHECK(loaded->linkedRoms[0].confidenceFor(uidMap) == 95,
                  "UID-keyed linked ROM confidence persists");
        }
    }
    delete loaded;

    lr.mapOffsets["Same"] = 0x100;
    MapInfo byName = a;  byName.uid = "uid-a"; byName.name = "Same";
    MapInfo byUid  = a;  byUid.uid  = "uid-b"; byUid.name  = "Same";
    lr.mapOffsetsByUid["uid-b"] = 0x200;
    const uint32_t *nameOff = lr.offsetFor(byName);
    const uint32_t *uidOff  = lr.offsetFor(byUid);
    CHECK(nameOff && *nameOff == 0x100, "legacy name offset still works");
    CHECK(uidOff && *uidOff == 0x200, "UID offset wins for duplicate names");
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
    testMapIdentityAndLinks();
    qDebug() << "\n" << passes << "passed," << failures << "failed";
    return failures ? 1 : 0;
}
