/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * OLS importer corpus harness
 * ===========================
 *
 * Imports every real `.ols` project found under a directory (recursively) with
 * ols::OlsImporter and reports how many parse cleanly, how many are empty, and
 * how many fail — plus the schema-version distribution and the most common
 * error/warning strings. This is the ground-truth harness for the WinOLS
 * parity work now that the `.ols` importer shares KpMapObjectCodec with the
 * `.kp` importer: it turns "the importer probably mishandles X" into a measured
 * rate over hundreds of genuine projects.
 *
 * Usage:
 *   test_ols_corpus [dir] [max_files]
 *   test_ols_corpus <file.ols>            # single-file dump mode
 *
 * Default dir: $OLS_CORPUS_DIR, else /mnt/storage/Tuning/Damos-Big-Archive/.
 * Set OLS_CORPUS_VERBOSE=1 to print one line per imported project.
 * Exit codes: 0 = ran, 2 = bad usage.
 */

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>

#include "../src/io/ols/OlsImporter.h"

namespace {

constexpr const char *kDefaultCorpusDir =
    "/mnt/storage/Tuning/Damos-Big-Archive/";

QString normError(QString e)
{
    // Collapse addresses/numbers so identical failures group together.
    static const QRegularExpression hex(QStringLiteral("0x[0-9a-fA-F]+"));
    static const QRegularExpression num(QStringLiteral("\\b\\d+\\b"));
    e.replace(hex, QStringLiteral("0xN"));
    e.replace(num, QStringLiteral("N"));
    return e;
}

QString normWarning(QString w)
{
    static const QRegularExpression num(QStringLiteral("\\b\\d+\\b"));
    w.replace(num, QStringLiteral("N"));
    return w;
}

// OlsImporter parses the map set once and replicates it into every ROM
// version (only the address translation differs), so the canonical parsed
// map set is the first version's. Counting all versions would multiply the
// metric by the number of ROM segments, which is unrelated to map parsing.
qsizetype mapCount(const ols::OlsImportResult &res)
{
    if (res.versions.isEmpty()) return 0;
    return res.versions.first().maps.size();
}

const MapInfo *firstMap(const ols::OlsImportResult &res)
{
    if (res.versions.isEmpty()) return nullptr;
    const QVector<MapInfo> &maps = res.versions.first().maps;
    return maps.isEmpty() ? nullptr : &maps.first();
}

void dumpOneFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        qCritical().noquote() << "cannot open" << path;
        return;
    }
    const QByteArray bytes = f.readAll();
    f.close();

    const ols::OlsImportResult res = ols::OlsImporter::importFromBytes(bytes);
    qInfo().noquote() << QStringLiteral("file      : %1").arg(path);
    qInfo().noquote() << QStringLiteral("size      : %1").arg(bytes.size());
    qInfo().noquote() << QStringLiteral("schema    : %1")
                             .arg(res.header.formatVersion);
    qInfo().noquote() << QStringLiteral("declared  : %1")
                             .arg(res.header.declaredFileSize);
    qInfo().noquote() << QStringLiteral("versions  : %1").arg(res.versions.size());
    qInfo().noquote() << QStringLiteral("maps      : %1").arg(mapCount(res));
    if (!res.error.isEmpty())
        qInfo().noquote() << QStringLiteral("error     : %1").arg(res.error);
    for (const QString &w : res.warnings)
        qInfo().noquote() << QStringLiteral("warning   : %1").arg(w);

    const MapInfo *first = firstMap(res);
    if (first)
        qInfo().noquote() << QStringLiteral("first id  : %1").arg(first->id);

    // A real OLS can contain tens of thousands of maps. Keep the diagnostic
    // mode bounded by default; use OLS_DUMP_CAP=0 for the full dump.
    const int configuredCap = qEnvironmentVariableIntValue("OLS_DUMP_CAP");
    const int printCap = qEnvironmentVariableIsSet("OLS_DUMP_CAP")
        ? configuredCap : 25;
    int printed = 0;
    int i = 0;
    if (!res.versions.isEmpty()) {
        for (const MapInfo &m : res.versions.first().maps) {
            if (printCap > 0 && printed >= printCap) { ++i; continue; }
            ++printed;
            qInfo().noquote()
                << QStringLiteral("[%1] %2 | id=%3 | %4 %5x%6 size=%7 len=%8 addr=0x%9")
                       .arg(i)
                       .arg(m.name, m.id, m.type)
                       .arg(m.dimensions.x).arg(m.dimensions.y)
                       .arg(m.dataSize).arg(m.length)
                       .arg(m.address, 0, 16);
            ++i;
        }
    }
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();

    if (args.size() > 1) {
        const QFileInfo fi(args.at(1));
        if (fi.exists() && fi.isFile()) {
            dumpOneFile(args.at(1));
            return 0;
        }
    }

    QString dir;
    if (args.size() > 1) dir = args.at(1);
    if (dir.isEmpty()) dir = qEnvironmentVariable("OLS_CORPUS_DIR");
    if (dir.isEmpty()) dir = QString::fromLatin1(kDefaultCorpusDir);

    int maxFiles = 0;
    if (args.size() > 2) {
        bool ok = false;
        maxFiles = args.at(2).toInt(&ok);
        if (!ok || maxFiles < 0) {
            qCritical() << "usage:" << args.value(0) << "[dir] [max_files]";
            return 2;
        }
    }

    const QDir root(dir);
    if (!root.exists()) {
        qWarning() << "corpus directory does not exist:" << dir;
        return 0;   // not a gate; missing corpus is not a failure
    }

    const bool verbose = qEnvironmentVariableIsSet("OLS_CORPUS_VERBOSE");

    QStringList files;
    {
        QDirIterator it(dir, QStringList{QStringLiteral("*.ols")},
                        QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            const QString name = QFileInfo(path).fileName();
            if (name.startsWith(QStringLiteral("._"))) continue; // macOS resource fork
            files.append(path);
        }
    }
    files.sort();
    if (maxFiles > 0 && files.size() > maxFiles) files = files.mid(0, maxFiles);

    qInfo().noquote() << QStringLiteral("OLS corpus: %1 files under %2")
                             .arg(files.size()).arg(dir);

    int ok = 0, empty = 0, failed = 0;
    qint64 totalMaps = 0, totalMs = 0;
    qint64 unmapped = 0;   // parsed maps with address == 0 after import
    qint64 markerSet = 0, linkedMaps = 0;
    QHash<uint32_t, int> schemaHist, schemaTotal, schemaUnmapped;
    QHash<int, int> versionHist;   // project versions inside one file
    int maxVersions = 0;
    QString maxVersionsFile;
    QHash<QString, int> errorHist;
    QHash<QString, int> warnHist;
    QStringList sampleFailures;
    QStringList sampleEmpty;

    QElapsedTimer timer;
    timer.start();

    for (const QString &path : files) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            ++failed;
            errorHist[QStringLiteral("open failed")]++;
            if (sampleFailures.size() < 20) sampleFailures << path;
            continue;
        }
        const QByteArray bytes = f.readAll();
        f.close();

        QElapsedTimer ftimer; ftimer.start();
        const ols::OlsImportResult res = ols::OlsImporter::importFromBytes(bytes);
        totalMs += ftimer.elapsed();

        for (const QString &w : res.warnings)
            warnHist[normWarning(w)]++;

        if (!res.error.isEmpty()) {
            ++failed;
            errorHist[normError(res.error)]++;
            if (sampleFailures.size() < 20)
                sampleFailures << QStringLiteral("%1  ->  %2").arg(path, res.error);
            if (verbose)
                qInfo().noquote() << "FAIL" << path << res.error;
            continue;
        }

        const uint32_t schema = res.header.formatVersion;
        const int versions = res.versions.size();
        versionHist[versions]++;
        if (versions > maxVersions) {
            maxVersions = versions;
            maxVersionsFile = path;
        }
        const qsizetype count = mapCount(res);
        schemaHist[schema]++;
        if (!res.versions.isEmpty()) {
            for (const MapInfo &mi : res.versions.first().maps) {
                schemaTotal[schema]++;
                if (mi.address == 0 && mi.rawAddress == 0) {
                    ++unmapped;
                    schemaUnmapped[schema]++;
                }
            }
        }
        // Linked-map / marker exposure is counted across all versions.
        for (const auto &version : res.versions) {
            for (const MapInfo &mi : version.maps) {
                if (mi.markerPos != 0) ++markerSet;
                if (mi.mapLink != -1) ++linkedMaps;
            }
        }
        if (count == 0) {
            ++empty;
            if (sampleEmpty.size() < 20) sampleEmpty << path;
        } else {
            ++ok;
        }
        totalMaps += count;

        if (verbose)
            qInfo().noquote() << "OK  " << count << "maps"
                              << "schema" << schema << path;
    }

    qInfo().noquote() << QStringLiteral(
        "\n=== OLS importer corpus results ===\n"
        "  files        : %1\n"
        "  parsed (maps): %2\n"
        "  parsed empty : %3\n"
        "  failed       : %4\n"
        "  total maps   : %5\n"
        "  unmapped     : %6 (parsed maps with address 0)\n"
        "  marker set   : %7 (all versions)\n"
        "  linked maps  : %8 (all versions)\n"
        "  total time   : %9 ms")
        .arg(files.size()).arg(ok).arg(empty).arg(failed)
        .arg(totalMaps).arg(unmapped).arg(markerSet).arg(linkedMaps).arg(totalMs);

    if (!schemaHist.isEmpty()) {
        qInfo().noquote() << "  format schema (files | maps | unmapped):";
        QList<uint32_t> keys = schemaHist.keys();
        std::sort(keys.begin(), keys.end());
        for (uint32_t k : keys)
            qInfo().noquote() << QStringLiteral("     schema %1 : %2 files | %3 maps | %4 unmapped")
                                     .arg(k).arg(schemaHist.value(k))
                                     .arg(schemaTotal.value(k)).arg(schemaUnmapped.value(k));
    }

    if (!versionHist.isEmpty()) {
        qInfo().noquote() << "  project versions per file (versions | files):";
        QList<int> vkeys = versionHist.keys();
        std::sort(vkeys.begin(), vkeys.end());
        for (int k : vkeys)
            qInfo().noquote() << QStringLiteral("     %1 version(s) : %2 file(s)")
                                     .arg(k).arg(versionHist.value(k));
        qInfo().noquote() << QStringLiteral("     max: %1 in %2")
                                 .arg(maxVersions).arg(maxVersionsFile);
    }

    auto dumpHist = [](const char *label, const QHash<QString, int> &h, int top) {
        if (h.isEmpty()) return;
        QList<QPair<int, QString>> v;
        for (auto it = h.begin(); it != h.end(); ++it) v.append({it.value(), it.key()});
        std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) {
            return a.first != b.first ? a.first > b.first : a.second < b.second;
        });
        qInfo().noquote() << QStringLiteral("  top %1:").arg(QLatin1String(label));
        for (int i = 0; i < v.size() && i < top; ++i)
            qInfo().noquote() << QStringLiteral("     %1x  %2").arg(v[i].first).arg(v[i].second);
    };
    dumpHist("errors", errorHist, 15);
    dumpHist("warnings", warnHist, 15);

    if (!sampleFailures.isEmpty()) {
        qInfo().noquote() << "  sample failures:";
        for (const QString &s : sampleFailures) qInfo().noquote() << "     " << s;
    }
    if (!sampleEmpty.isEmpty()) {
        qInfo().noquote() << "  sample empty (no maps):";
        for (const QString &s : sampleEmpty) qInfo().noquote() << "     " << s;
    }

    if (failed > 0) {
        // The reference corpus contains one known-unparseable file; allow that
        // single case by default and expose the threshold for strict runs.
        bool envOk = false;
        const int allowed =
            qEnvironmentVariableIntValue("OLS_CORPUS_ALLOWED_FAILURES", &envOk);
        const int tolerance = envOk ? allowed : 1;
        if (failed > tolerance) {
            qCritical().noquote()
                << QStringLiteral("OLS corpus GATE FAILED: %1 of %2 file(s) "
                                  "failed (allowed: %3)")
                       .arg(failed).arg(files.size()).arg(tolerance);
            return 1;
        }
    }
    return 0;
}
