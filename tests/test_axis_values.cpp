/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// axisRawValues(): WinOLS DataSrc decoding for axis breakpoints.
// Covers eRom, running sum/difference, user-defined, backwards and the
// value/index pair sources, plus short-buffer reads.
#include <QCoreApplication>
#include <QDebug>
#include <QByteArray>
#include <QVector>

#include <initializer_list>

#include "../src/romdata.h"

static int failures = 0, passes = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { qCritical() << "FAIL:" << msg; ++failures; } \
    else { qDebug() << "  OK:" << msg; ++passes; } \
} while (0)

static AxisInfo makeAxis(int dataSrc, int count, int dataSize = 2)
{
    AxisInfo ax;
    ax.dataSrc = dataSrc;
    ax.ptsCount = count;
    ax.ptsDataSize = dataSize;
    ax.ptsAddress = 0;
    ax.hasPtsAddress = true;
    ax.ptsDataType = 0;          // A2L-style: width from ptsDataSize
    ax.ptsSigned = false;
    ax.ptsBigEndian = true;
    return ax;
}

static bool same(const QVector<double> &got, std::initializer_list<double> expected)
{
    if (got.size() != int(expected.size()))
        return false;
    int i = 0;
    for (const double v : expected) {
        if (got.at(i++) != v)
            return false;
    }
    return true;
}

static void testRom()
{
    qDebug() << "\n=== DataSrc 1: eRom ===";
    const QByteArray data = QByteArray::fromHex("0001000200030004");   // 1,2,3,4 u16 BE
    const QVector<double> v = axisRawValues(makeAxis(1, 4), data, ByteOrder::BigEndian);
    CHECK((same(v, {1, 2, 3, 4})), "eRom reads the four points verbatim");
}

static void testRomAdd()
{
    qDebug() << "\n=== DataSrc 2: eRomAdd ===";
    const QByteArray data = QByteArray::fromHex("0001000200030004");   // 1,2,3,4 u16 BE
    const QVector<double> v = axisRawValues(makeAxis(2, 4), data, ByteOrder::BigEndian);
    CHECK((same(v, {1, 3, 6, 10})), "eRomAdd accumulates a running sum");
}

static void testRomSub()
{
    qDebug() << "\n=== DataSrc 3: eRomSub ===";
    const QByteArray wide = QByteArray::fromHex("0001000200030004");
    CHECK((same(axisRawValues(makeAxis(3, 4), wide, ByteOrder::BigEndian),
                {65535, 65533, 65530, 65526})),
          "eRomSub 2-byte seed 65536 decreases by each point");

    const QByteArray narrow = QByteArray::fromHex("01020304");
    CHECK((same(axisRawValues(makeAxis(3, 4, 1), narrow, ByteOrder::BigEndian),
                {255, 253, 250, 246})),
          "eRomSub 1-byte seed 256 decreases by each point");
}

static void testBackwards()
{
    qDebug() << "\n=== DataSrc 5: eRomBackwards ===";
    const QByteArray data = QByteArray::fromHex("0001000200030004");
    const QVector<double> v = axisRawValues(makeAxis(5, 4), data, ByteOrder::BigEndian);
    CHECK((same(v, {4, 3, 2, 1})), "eRomBackwards reverses the stored order");
}

static void testPairValueThenIndex()
{
    qDebug() << "\n=== DataSrc 6: value then index ===";
    // Pairs (value, dest): (10,1), (20,0).
    const QByteArray data = QByteArray::fromHex("0A011400");
    const QVector<double> v = axisRawValues(makeAxis(6, 2, 1), data, ByteOrder::BigEndian);
    CHECK((same(v, {20, 10})), "value+index pairs land at their destination slots");

    // Third pair (30,9): dest 9 is outside a 3-point axis and must be ignored.
    const QByteArray extra = QByteArray::fromHex("0A0114001E09");
    const QVector<double> w = axisRawValues(makeAxis(6, 3, 1), extra, ByteOrder::BigEndian);
    CHECK((same(w, {20, 10, 0})), "out-of-range destination index is ignored");
}

static void testPairIndexThenValue()
{
    qDebug() << "\n=== DataSrc 7: index then value ===";
    // Pairs (dest, value): (1,10), (0,20).
    const QByteArray data = QByteArray::fromHex("010A0014");
    const QVector<double> v = axisRawValues(makeAxis(7, 2, 1), data, ByteOrder::BigEndian);
    CHECK((same(v, {20, 10})), "index+value pairs land at their destination slots");
}

static void testUserDefined()
{
    qDebug() << "\n=== DataSrc 4: eUserdef ===";
    AxisInfo ax = makeAxis(4, 3);
    ax.hasPtsAddress = false;
    ax.fixedValues = {7.0, 8.0, 9.0};
    const QVector<double> v = axisRawValues(ax, QByteArray(), ByteOrder::BigEndian);
    CHECK((same(v, {7, 8, 9})), "user-defined axis returns fixedValues unchanged");
}

static void testEmpty()
{
    qDebug() << "\n=== empty axes ===";
    const QByteArray data = QByteArray::fromHex("0001000200030004");
    CHECK(axisRawValues(makeAxis(1, 0), data, ByteOrder::BigEndian).isEmpty(),
          "ptsCount 0 yields an empty vector");
}

static void testShortBuffer()
{
    qDebug() << "\n=== short buffer ===";
    // Only two of four 16-bit points are present.
    const QByteArray data = QByteArray::fromHex("00010002");
    const QVector<double> v = axisRawValues(makeAxis(1, 4), data, ByteOrder::BigEndian);
    CHECK((same(v, {1, 2, 0, 0})), "missing points read as 0");
}

static void testHeaderAndSkip()
{
    qDebug() << "\n=== DataHeader / SkipBytes ===";
    AxisInfo ax = makeAxis(1, 3, 1);
    ax.dataHeader = 2;
    ax.skipBytes = 1;
    QByteArray data(16, '\0');
    data[2] = char(11);
    data[4] = char(22);
    data[6] = char(33);
    CHECK(same(axisRawValues(ax, data, ByteOrder::BigEndian), {11.0, 22.0, 33.0}),
          "header offset + per-point stride honoured");
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testRom();
    testRomAdd();
    testRomSub();
    testBackwards();
    testPairValueThenIndex();
    testPairIndexThenValue();
    testUserDefined();
    testEmpty();
    testShortBuffer();
    testHeaderAndSkip();
    qDebug() << "\n" << passes << "passed," << failures << "failed";
    return failures ? 1 : 0;
}
