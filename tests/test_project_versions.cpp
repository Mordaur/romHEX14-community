/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// WinOLS-style version model: every version is editable, switching commits
// the active buffer, and As original / Swap follow the native semantics.
#include <QCoreApplication>
#include <QDebug>

#include "../src/project.h"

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

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testMigration();
    testSwitchCommits();
    testOperations();
    qDebug() << "\n" << passes << "passed," << failures << "failed";
    return failures ? 1 : 0;
}
