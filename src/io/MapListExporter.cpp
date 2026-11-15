/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "io/MapListExporter.h"
#include "mapvaluecodec.h"
#include "project.h"
#include "romdata.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <QtMath>
#include <algorithm>
#include <limits>

namespace {

QString csvEscape(const QString &s)
{
    if (s.isEmpty()) return s;
    bool needsQuotes = s.contains(',') || s.contains('"')
                       || s.contains('\n') || s.contains('\r');
    QString out = s;
    out.replace('"', "\"\"");
    return needsQuotes ? '"' + out + '"' : out;
}

struct Stats {
    double minVal  = 0.0;
    double maxVal  = 0.0;
    double meanVal = 0.0;
    int    cells   = 0;
    int    modCount = 0;
};

Stats statsForMap(const Project &p, const MapInfo &m)
{
    Stats st;
    const QByteArray &cur = p.currentData;
    const QByteArray &orig = p.originalData;
    if (cur.isEmpty() || m.length <= 0 || m.dataSize <= 0) return st;
    const auto bo = p.byteOrder;
    const bool haveOrig = orig.size() == cur.size();
    const int rows = qMax(1, m.dimensions.y);
    const int cols = qMax(1, m.dimensions.x);

    double mn = std::numeric_limits<double>::max();
    double mx = std::numeric_limits<double>::lowest();
    double sum = 0.0;
    int cells = 0;
    int mods  = 0;

    // Map-link selectors are not applied here: this exporter reports stored
    // cell values and has no per-cell link context.
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const uint32_t off = m.cellOffset(r, c);
            const CodecResult value = MapValueCodec::decode(cur, off, m, bo);
            if (!value.isUsable()) continue;
            const double phys = value.physicalValue;
            mn = std::min(mn, phys);
            mx = std::max(mx, phys);
            sum += phys;
            ++cells;
            if (haveOrig) {
                const CodecResult old = MapValueCodec::decode(orig, off, m, bo);
                if (old.status != CodecStatus::InvalidRange
                    && old.rawBits != value.rawBits) {
                    ++mods;
                }
            }
        }
    }
    if (cells > 0) {
        st.minVal  = mn;
        st.maxVal  = mx;
        st.meanVal = sum / cells;
        st.cells   = cells;
        st.modCount = mods;
    }
    return st;
}

QString byteOrderName(ByteOrder bo)
{
    return bo == ByteOrder::BigEndian ? QStringLiteral("BE") : QStringLiteral("LE");
}

}  // namespace

namespace MapListExporter {

bool toCsv(const Project &p, const QString &path, QString *err)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        if (err) *err = QStringLiteral("cannot open %1: %2").arg(path, f.errorString());
        return false;
    }
    QTextStream out(&f);
    out.setEncoding(QStringConverter::Utf8);
    out << "Name,Address,Size (bytes),Type,Cols,Rows,DataSize,Signed,ByteOrder,"
        << "X-axis,Y-axis,MinValue,MaxValue,MeanValue,ModifiedCells,UserNotes\n";
    for (const MapInfo &m : p.maps) {
        const Stats st = statsForMap(p, m);
        out << csvEscape(m.name) << ','
            << QString("0x%1").arg(m.address, 8, 16, QChar('0')).toUpper() << ','
            << m.length << ','
            << csvEscape(m.type) << ','
            << m.dimensions.x << ','
            << m.dimensions.y << ','
            << m.dataSize << ','
            << (m.dataSigned ? "yes" : "no") << ','
            << byteOrderName(p.byteOrder) << ','
            << csvEscape(m.xAxis.inputName) << ','
            << csvEscape(m.yAxis.inputName) << ','
            << QString::number(st.minVal,  'g', 8) << ','
            << QString::number(st.maxVal,  'g', 8) << ','
            << QString::number(st.meanVal, 'g', 8) << ','
            << st.modCount << ','
            << csvEscape(m.userNotes)
            << '\n';
    }
    return true;
}

bool toJson(const Project &p, const QString &path, QString *err)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (err) *err = QStringLiteral("cannot open %1: %2").arg(path, f.errorString());
        return false;
    }
    QJsonObject root;
    root.insert("project", p.displayName());
    root.insert("ecu",     p.ecuType);
    root.insert("brand",   p.brand);
    root.insert("model",   p.model);
    root.insert("byteOrder", byteOrderName(p.byteOrder));
    root.insert("baseAddress", static_cast<double>(p.baseAddress));
    root.insert("dataSize", p.currentData.size());

    QJsonArray maps;
    const QByteArray &cur = p.currentData;
    const auto bo = p.byteOrder;

    for (const MapInfo &m : p.maps) {
        QJsonObject mo;
        mo.insert("name",        m.name);
        mo.insert("description", m.description);
        mo.insert("type",        m.type);
        mo.insert("address",     QString("0x%1")
                                       .arg(m.address, 8, 16, QChar('0')).toUpper());
        mo.insert("addressDec",  static_cast<double>(m.address));
        mo.insert("length",      m.length);
        mo.insert("cols",        m.dimensions.x);
        mo.insert("rows",        m.dimensions.y);
        mo.insert("dataSize",    m.dataSize);
        mo.insert("signed",      m.dataSigned);

        // X and Y axis names + units (best-effort)
        QJsonObject xaxis;
        xaxis.insert("name", m.xAxis.inputName);
        xaxis.insert("unit", m.xAxis.scaling.unit);
        mo.insert("xAxis", xaxis);
        QJsonObject yaxis;
        yaxis.insert("name", m.yAxis.inputName);
        yaxis.insert("unit", m.yAxis.scaling.unit);
        mo.insert("yAxis", yaxis);

        // Cell array — physical values if the map has scaling, else raw.
        // Map links are not applied here (no per-cell link context).
        QJsonArray cells;
        if (m.length > 0 && m.dataSize > 0
            && m.address + m.length <= static_cast<uint32_t>(cur.size())) {
            const int rows = qMax(1, m.dimensions.y);
            const int cols = qMax(1, m.dimensions.x);
            bool complete = true;
            for (int r = 0; r < rows && complete; ++r) {
                for (int c = 0; c < cols; ++c) {
                    const CodecResult value = MapValueCodec::decode(
                        cur, m.cellOffset(r, c), m, bo);
                    if (value.status == CodecStatus::InvalidRange) {
                        complete = false;
                        cells = QJsonArray();
                        break;
                    }
                    cells.append(value.physicalValue);
                }
            }
        }
        mo.insert("cells", cells);

        const Stats st = statsForMap(p, m);
        mo.insert("min",  st.minVal);
        mo.insert("max",  st.maxVal);
        mo.insert("mean", st.meanVal);
        mo.insert("modifiedCells", st.modCount);

        if (!m.userNotes.isEmpty()) mo.insert("userNotes", m.userNotes);
        maps.append(mo);
    }
    root.insert("maps", maps);

    QJsonDocument doc(root);
    return f.write(doc.toJson(QJsonDocument::Indented)) > 0;
}

}  // namespace MapListExporter
