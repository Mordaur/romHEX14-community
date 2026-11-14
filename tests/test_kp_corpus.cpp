/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * KP importer corpus harness
 * ==========================
 *
 * Imports every real `.kp` map pack found under a directory (recursively) with
 * ols::KpImporter and reports how many parse cleanly, how many are empty, and
 * how many fail — plus the schema-version distribution and the most common
 * error/warning strings. This is the ground-truth harness for the WinOLS
 * parity work: it turns "the importer probably mishandles X" into a measured
 * pass/fail rate over hundreds of genuine packs.
 *
 * Usage:
 *   test_kp_corpus [dir] [max_files]
 *
 * Default dir: $KP_CORPUS_DIR, else <repo>/testdata/kp.
 * Set KP_CORPUS_VERBOSE=1 to print one line per imported pack.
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

#include "../src/io/ols/KpImporter.h"

namespace {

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

void dumpOneFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        qCritical().noquote() << "cannot open" << path;
        return;
    }
    const QByteArray bytes = f.readAll();
    f.close();

    const ols::KpImportResult res = ols::KpImporter::importFromBytes(bytes);
    qInfo().noquote() << QStringLiteral("file      : %1").arg(path);
    qInfo().noquote() << QStringLiteral("size      : %1").arg(bytes.size());
    qInfo().noquote() << QStringLiteral("schema    : %1").arg(res.formatVersion);
    qInfo().noquote() << QStringLiteral("declared  : %1").arg(res.declaredFileSize);
    qInfo().noquote() << QStringLiteral("maps      : %1").arg(res.maps.size());
    if (!res.error.isEmpty())
        qInfo().noquote() << QStringLiteral("error     : %1").arg(res.error);
    for (const QString &w : res.warnings)
        qInfo().noquote() << QStringLiteral("warning   : %1").arg(w);

    const bool mismOnly = qEnvironmentVariableIsSet("KP_DUMP_MISMATCH_ONLY");
    const bool unmappedOnly = qEnvironmentVariableIsSet("KP_DUMP_UNMAPPED_ONLY");
    const int printCap = qEnvironmentVariableIntValue("KP_DUMP_CAP");
    int printed = 0;
    int mismatches = 0;
    int i = 0;
    for (const MapInfo &m : res.maps) {
        const uint32_t start = m.getSideProp(QStringLiteral("kpMapStart")).toUInt();
        const uint32_t end   = m.getSideProp(QStringLiteral("kpMapEnd")).toUInt();
        const uint32_t kind  = m.getSideProp(QStringLiteral("kpKind")).toUInt();
        const bool matches   = m.getSideProp(QStringLiteral("kpDescriptorRangeMatches")).toBool();
        const qint64 span    = qint64(end) - qint64(start);
        const qint64 logical = qint64(qMax(1, m.dimensions.x))
                             * qint64(qMax(1, m.dimensions.y))
                             * qint64(qMax(1, m.dataSize));
        if (!matches) ++mismatches;
        if (mismOnly && matches) { ++i; continue; }
        if (unmappedOnly && m.address != 0) { ++i; continue; }
        if (printCap > 0 && printed >= printCap) { ++i; continue; }
        ++printed;
        QString line;
        line += QStringLiteral("[") + QString::number(i) + QStringLiteral("] ")
              + m.name + QStringLiteral(" | id=") + m.id
              + QStringLiteral(" | ") + m.type
              + QStringLiteral(" ") + QString::number(m.dimensions.x)
              + QStringLiteral("x") + QString::number(m.dimensions.y)
              + QStringLiteral(" size=") + QString::number(m.dataSize)
              + QStringLiteral(" len=") + QString::number(m.length)
              + QStringLiteral(" addr=0x") + QString::number(m.address, 16);
        line += QStringLiteral("\n     kind=") + QString::number(kind)
              + QStringLiteral(" subtype=") + QString::number(m.getSideProp(QStringLiteral("kpSubtype")).toUInt())
              + QStringLiteral(" wireType=") + QString::number(m.getSideProp(QStringLiteral("kpRecordTypeWire")).toUInt())
              + QStringLiteral(" wireCols=") + QString::number(m.getSideProp(QStringLiteral("kpWireColumns")).toUInt())
              + QStringLiteral(" nativeCols=") + QString::number(m.getSideProp(QStringLiteral("kpNativeColumns")).toUInt())
              + QStringLiteral(" start=0x") + QString::number(start, 16)
              + QStringLiteral(" end=0x") + QString::number(end, 16)
              + QStringLiteral(" base=0x") + QString::number(m.olsUniversalBase, 16)
              + QStringLiteral(" rangeMatch=") + (matches ? QStringLiteral("yes") : QStringLiteral("NO"));
        line += QStringLiteral("\n     span=") + QString::number(span)
              + QStringLiteral(" logical=") + QString::number(logical)
              + QStringLiteral(" diff=") + QString::number(span - logical)
              + QStringLiteral(" cellSize=") + QString::number(m.dataSize)
              + QStringLiteral(" dimsCells=") + QString::number(qint64(qMax(1, m.dimensions.x)) * qMax(1, m.dimensions.y))
              + QStringLiteral(" signed=") + (m.dataSigned ? QStringLiteral("y") : QStringLiteral("n"))
              + QStringLiteral(" cellType=") + QString::number(m.cellDataType)
              + QStringLiteral(" ") + (m.cellBigEndian ? QStringLiteral("BE") : QStringLiteral("LE"));
        const QByteArray rec = m.getSideProp(QStringLiteral("kpSerializedRecord")).toByteArray();
        const QString recOut = qEnvironmentVariable("KP_DUMP_RECORD");
        if (!recOut.isEmpty() && !rec.isEmpty() && !QFileInfo::exists(recOut)) {
            QFile rf(recOut);
            if (rf.open(QIODevice::WriteOnly)) rf.write(rec);
        }
        if (!rec.isEmpty()) {
            line += QStringLiteral("\n     record[0x") + QString::number(m.getSideProp(QStringLiteral("kpInternRecordStart")).toLongLong(), 16)
                  + QStringLiteral("..0x") + QString::number(m.getSideProp(QStringLiteral("kpInternRecordEnd")).toLongLong(), 16)
                  + QStringLiteral("] ") + QString::fromLatin1(rec.left(320).toHex(' '));
        }
        qInfo().noquote() << line;
        ++i;
    }
    qInfo().noquote() << QStringLiteral("range mismatches: %1 / %2")
                             .arg(mismatches).arg(res.maps.size());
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
    if (dir.isEmpty()) dir = qEnvironmentVariable("KP_CORPUS_DIR");
    if (dir.isEmpty()) dir = QStringLiteral(TESTDATA_DIR "/kp");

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

    const bool verbose = qEnvironmentVariableIsSet("KP_CORPUS_VERBOSE");

    QStringList files;
    {
        QDirIterator it(dir, QStringList{QStringLiteral("*.kp")},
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

    qInfo().noquote() << QStringLiteral("KP corpus: %1 files under %2")
                             .arg(files.size()).arg(dir);

    int ok = 0, empty = 0, failed = 0;
    qint64 totalMaps = 0, totalMs = 0;
    qint64 unmapped = 0;   // parsed maps with address == 0 after import
    QHash<uint32_t, int> schemaTotal, schemaUnmapped;
    qint64 reciprocal = 0, signedMaps = 0, viewFlagged = 0;
    qint64 mapRadix = 0, axisRadix = 0, axisReciprocal = 0;
    qint64 bitCells = 0, bitAxes = 0, stridedMaps = 0;
    qint64 markerSet = 0, linkedMaps = 0;
    QHash<uint32_t, int> schemaHist;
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
        const ols::KpImportResult res = ols::KpImporter::importFromBytes(bytes);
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

        schemaHist[res.formatVersion]++;
        for (const MapInfo &mi : res.maps) {
            schemaTotal[res.formatVersion]++;
            if (mi.address == 0 && mi.rawAddress == 0) {
                ++unmapped;
                schemaUnmapped[res.formatVersion]++;
            }
            if (mi.scaling.type == CompuMethod::Type::RationalFunction) ++reciprocal;
            if (mi.dataSigned) ++signedMaps;
            if (mi.viewDifference || mi.viewPercent || mi.viewOriginalValues) ++viewFlagged;
            if (mi.displayRadix != 10) ++mapRadix;
            if (mi.xAxis.radix != 10 || mi.yAxis.radix != 10) ++axisRadix;
            if (mi.xAxis.scaling.type == CompuMethod::Type::RationalFunction
                || mi.yAxis.scaling.type == CompuMethod::Type::RationalFunction)
                ++axisReciprocal;
            if (mi.cellDataType == 8 || mi.cellDataType == 9) ++bitCells;
            if (mi.markerPos != 0) ++markerSet;
            if (mi.mapLink != -1) ++linkedMaps;
            if (mi.xAxis.ptsDataType == 8 || mi.xAxis.ptsDataType == 9
                || mi.yAxis.ptsDataType == 8 || mi.yAxis.ptsDataType == 9)
                ++bitAxes;
        }
        if (res.maps.isEmpty()) {
            ++empty;
            if (sampleEmpty.size() < 20) sampleEmpty << path;
        } else {
            ++ok;
        }
        totalMaps += res.maps.size();

        if (verbose)
            qInfo().noquote() << "OK  " << res.maps.size() << "maps"
                              << "schema" << res.formatVersion << path;
    }

    qInfo().noquote() << QStringLiteral(
        "\n=== KP importer corpus results ===\n"
        "  files        : %1\n"
        "  parsed (maps): %2\n"
        "  parsed empty : %3\n"
        "  failed       : %4\n"
        "  total maps   : %5\n"
        "  unmapped     : %6 (parsed maps with address 0)\n"
        "  signed maps  : %7\n"
        "  reciprocal   : %8\n"
        "  view-flagged : %9\n"
        "  map radix!=10: %10\n"
        "  axis radix   : %11\n"
        "  axis recipr. : %12\n"
        "  bit cells    : %13\n"
        "  bit axes     : %14\n"
        "  marker set   : %15\n"
        "  linked maps  : %16\n"
        "  total time   : %17 ms")
        .arg(files.size()).arg(ok).arg(empty).arg(failed)
        .arg(totalMaps).arg(unmapped).arg(signedMaps).arg(reciprocal)
        .arg(viewFlagged).arg(mapRadix).arg(axisRadix).arg(axisReciprocal)
        .arg(bitCells).arg(bitAxes).arg(markerSet).arg(linkedMaps).arg(totalMs);

    if (!schemaHist.isEmpty()) {
        qInfo().noquote() << "  schema versions (files | maps | unmapped):";
        QList<uint32_t> keys = schemaHist.keys();
        std::sort(keys.begin(), keys.end());
        for (uint32_t k : keys)
            qInfo().noquote() << QStringLiteral("     schema %1 : %2 files | %3 maps | %4 unmapped")
                                     .arg(k).arg(schemaHist.value(k))
                                     .arg(schemaTotal.value(k)).arg(schemaUnmapped.value(k));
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
        qCritical().noquote()
            << QStringLiteral("KP corpus GATE FAILED: %1 of %2 file(s) did not parse")
                   .arg(failed).arg(files.size());
        return 1;
    }
    return 0;
}
