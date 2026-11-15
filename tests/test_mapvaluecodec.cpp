/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// MapValueCodec behaviour that is not covered by the importer corpora:
// WinOLS bit cells (DataOrg 8/9), typed decode and the bit-write refusal.
#include <QCoreApplication>
#include <QDebug>
#include <QByteArray>

#include "../src/mapvaluecodec.h"
#include "../src/maplink.h"
#include "../src/romdata.h"

static int failures = 0, passes = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { qCritical() << "FAIL:" << msg; ++failures; } \
    else { qDebug() << "  OK:" << msg; ++passes; } \
} while (0)

static MapInfo makeMap(uint32_t type, int cols, int rows)
{
    MapInfo m;
    m.cellDataType = type;
    m.dataSize = 1;
    m.dimensions = {cols, rows};
    m.address = 0;
    m.mapDataOffset = 0;
    return m;
}

static void testBitCells()
{
    qDebug() << "\n=== WinOLS bit cells ===";

    // eBitLoHi (9): cell index i -> bit (i & 7), 8 cells per byte.
    {
        MapInfo m = makeMap(9, 3, 1);
        const QByteArray data("\x05", 1);   // bits 0 and 2 set
        CHECK(MapValueCodec::decode(data, 0, m, ByteOrder::BigEndian).physicalValue == 1.0,
              "LoHi cell 0 reads 1");
        CHECK(MapValueCodec::decode(data, 1, m, ByteOrder::BigEndian).physicalValue == 0.0,
              "LoHi cell 1 reads 0");
        CHECK(MapValueCodec::decode(data, 2, m, ByteOrder::BigEndian).physicalValue == 1.0,
              "LoHi cell 2 reads 1");
    }

    // eBitHiLo (8): cell index i -> bit (7 - (i & 7)).
    {
        MapInfo m = makeMap(8, 8, 1);
        const QByteArray data("\x81", 1);   // bit 7 and bit 0 set
        CHECK(MapValueCodec::decode(data, 0, m, ByteOrder::BigEndian).physicalValue == 1.0,
              "HiLo cell 0 reads MSB");
        CHECK(MapValueCodec::decode(data, 1, m, ByteOrder::BigEndian).physicalValue == 0.0,
              "HiLo cell 1 reads 0");
        CHECK(MapValueCodec::decode(data, 7, m, ByteOrder::BigEndian).physicalValue == 1.0,
              "HiLo cell 7 reads LSB");
    }

    // 1x1 maps: the factor is the bit selector (1 -> 0 ... 128 -> 7).
    {
        MapInfo m = makeMap(9, 1, 1);
        m.hasScaling = true;
        m.scaling.type = CompuMethod::Type::Linear;
        m.scaling.linA = 4.0;               // bit 2
        const QByteArray set("\x04", 1);
        const QByteArray clear("\x00", 1);
        CHECK(MapValueCodec::decode(set, 0, m, ByteOrder::BigEndian).physicalValue == 1.0,
              "1x1 LoHi factor 4 selects bit 2");
        CHECK(MapValueCodec::decode(clear, 0, m, ByteOrder::BigEndian).physicalValue == 0.0,
              "1x1 LoHi clear bit reads 0");
    }
    {
        MapInfo m = makeMap(8, 1, 1);
        m.hasScaling = true;
        m.scaling.type = CompuMethod::Type::Linear;
        m.scaling.linA = 1.0;               // selector index 0 -> MSB for HiLo
        const QByteArray set("\x80", 1);
        CHECK(MapValueCodec::decode(set, 0, m, ByteOrder::BigEndian).physicalValue == 1.0,
              "1x1 HiLo factor 1 selects bit 7");
    }
}

static void testTypedDecode()
{
    qDebug() << "\n=== typed decode ===";
    MapInfo m = makeMap(1, 1, 1);
    const QByteArray data("\x7f", 1);
    const CodecResult r = MapValueCodec::decode(data, 0, m, ByteOrder::BigEndian);
    CHECK(r.status == CodecStatus::Ok && r.rawValue == 127.0 && r.physicalValue == 127.0,
          "u8 0x7F decodes to 127");
}

static void testBitWriteRefused()
{
    qDebug() << "\n=== bit write guard ===";
    MapInfo m = makeMap(9, 8, 1);
    const CodecResult r = MapValueCodec::rawToBytes(1.0, m, ByteOrder::BigEndian);
    CHECK(r.status == CodecStatus::NonInvertible && !r.message.isEmpty(),
          "bit-cell writes are refused with a message");
}

static void testRomValueWidths()
{
    qDebug() << "\n=== shared ROM reader widths ===";
    const QByteArray be = QByteArray::fromHex("0000000100000002");
    const QByteArray le = QByteArray::fromHex("0200000001000000");
    const auto *beData = reinterpret_cast<const uint8_t *>(be.constData());
    const auto *leData = reinterpret_cast<const uint8_t *>(le.constData());
    CHECK(readRomValueAsDouble(beData, be.size(), 0, 8, ByteOrder::BigEndian, false)
              == 4294967298.0,
          "8-byte BE unsigned");
    CHECK(readRomValueAsDouble(leData, le.size(), 0, 8, ByteOrder::LittleEndian, false)
              == 4294967298.0,
          "8-byte LE unsigned");
    const QByteArray neg = QByteArray::fromHex("FFFFFFFFFFFFFFFE");
    CHECK(readRomValueAsDouble(reinterpret_cast<const uint8_t *>(neg.constData()),
                               neg.size(), 0, 8, ByteOrder::BigEndian, true) == -2.0,
          "8-byte BE signed -2");
    const QByteArray shortData("\x01", 1);
    CHECK(readRomValueAsDouble(reinterpret_cast<const uint8_t *>(shortData.constData()),
                               1, 0, 8, ByteOrder::BigEndian, false) == 0.0,
          "8-byte read beyond the buffer returns 0");
}

static void testIgnoreScaling()
{
    qDebug() << "\n=== WinOLS bOriginal (identity scaling) ===";
    MapInfo m = makeMap(1, 1, 1);
    m.hasScaling = true;
    m.scaling.type = CompuMethod::Type::Linear;
    m.scaling.linA = 2.0;
    m.scaling.linB = 5.0;
    m.ignoreScaling = true;
    const QByteArray data("\x03", 1);
    const CodecResult dec = MapValueCodec::decode(data, 0, m, ByteOrder::BigEndian);
    CHECK(dec.status == CodecStatus::Ok && dec.physicalValue == 3.0,
          "bOriginal shows the raw value (3, not 11)");
    const CodecResult enc = MapValueCodec::physicalToBytes(3.0, m, ByteOrder::BigEndian);
    CHECK(enc.status == CodecStatus::Ok && enc.rawBytes == QByteArray("\x03", 1),
          "bOriginal writes the raw value unchanged");

    // Reciprocal identity keeps preOffset: phys = 1/(raw + 4).
    MapInfo r = makeMap(1, 1, 1);
    r.hasScaling = true;
    r.ignoreScaling = true;
    r.scaling.type = CompuMethod::Type::RationalFunction;
    r.scaling.rfA = 0.0;
    r.scaling.rfD = 0.0;
    r.scaling.rfE = 1.0;
    r.scaling.rfB = -4.0;   // -preOffset
    r.scaling.rfC = 1.0;    // preOffset*offset + factor, factor 1 / offset 0
    r.scaling.rfF = 0.0;
    const QByteArray zero("\x00", 1);
    const CodecResult rdec = MapValueCodec::decode(zero, 0, r, ByteOrder::BigEndian);
    CHECK(rdec.status == CodecStatus::Ok && rdec.physicalValue == 0.25,
          "bOriginal reciprocal keeps preOffset (0 -> 1/4)");
    const CodecResult renc = MapValueCodec::physicalToBytes(0.25, r, ByteOrder::BigEndian);
    CHECK(renc.status == CodecStatus::Ok && renc.rawBytes == zero,
          "bOriginal reciprocal inverse maps 1/4 back to 0");
}

static void testParsePhysicalText()
{
    qDebug() << "\n=== radix text parsing ===";
    double v = 0.0;
    CHECK(MapValueCodec::parsePhysicalText("1A", 16, &v) && v == 26.0,
          "hex 1A -> 26");
    CHECK(MapValueCodec::parsePhysicalText("-1a", 16, &v) && v == -26.0,
          "signed hex -1a -> -26");
    CHECK(MapValueCodec::parsePhysicalText("0x10", 16, &v) && v == 16.0,
          "0x prefix accepted");
    CHECK(MapValueCodec::parsePhysicalText("101", 2, &v) && v == 5.0,
          "binary 101 -> 5");
    CHECK(!MapValueCodec::parsePhysicalText("12", 2, &v),
          "invalid binary rejected");
}

static void testMapLinks()
{
    qDebug() << "\n=== WinOLS map links ===";
    QByteArray data(0x20, '\0');
    data[0x10] = char(3);

    MapInfo linked = makeMap(1, 1, 1);
    linked.address = 0x10;
    MapInfo host = makeMap(1, 1, 1);
    host.address = 0x00;
    const QVector<MapInfo> maps{linked, host};

    host.mapLink = 0;                     // offset += linked cell (3)
    MapLinkAdjustment adj = MapLink::resolve(host, 0, 0, 0, maps, data,
                                             ByteOrder::BigEndian);
    CHECK(adj.active && adj.factor == 1.0 && adj.offset == 3.0,
          "linked map cell adds to offset");

    host.mapLink = 100000000;             // factor *= linked cell (3)
    adj = MapLink::resolve(host, 0, 0, 0, maps, data, ByteOrder::BigEndian);
    CHECK(adj.active && adj.factor == 3.0, "linked map cell multiplies factor");

    host.mapLink = 200000000;             // offset += X axis value
    host.xAxis.fixedValues = {10.0, 20.0, 30.0};
    adj = MapLink::resolve(host, 0, 1, 0, maps, data, ByteOrder::BigEndian);
    CHECK(adj.active && adj.offset == 20.0, "column axis operand adds to offset");

    host.mapLink = 200000003;             // factor *= Y axis value
    host.yAxis.fixedValues = {2.0, 4.0};
    adj = MapLink::resolve(host, 0, 1, 1, maps, data, ByteOrder::BigEndian);
    CHECK(adj.active && adj.factor == 4.0, "row axis operand multiplies factor");

    host.mapLink = -1;
    adj = MapLink::resolve(host, 0, 0, 0, maps, data, ByteOrder::BigEndian);
    CHECK(!adj.active && adj.factor == 1.0 && adj.offset == 0.0,
          "unlinked map is neutral");

    // Stable UID target must win over a stale numeric index after reorder.
    MapInfo linkedUid = linked;
    linkedUid.uid = "target-uid";
    MapInfo hostUid = host;
    hostUid.uid = "host-uid";
    hostUid.mapLink = 0;                  // stale: points at host itself
    hostUid.mapLinkUid = "target-uid";
    hostUid.mapLinkMultiply = false;
    const QVector<MapInfo> reordered{hostUid, linkedUid};
    adj = MapLink::resolve(hostUid, 0, 0, 0, reordered, data,
                           ByteOrder::BigEndian);
    CHECK(adj.active && adj.offset == 3.0, "UID link survives map reorder");

    hostUid.mapLinkMultiply = true;
    adj = MapLink::resolve(hostUid, 0, 0, 0, reordered, data,
                           ByteOrder::BigEndian);
    CHECK(adj.active && adj.factor == 3.0,
          "UID factor link survives map reorder");
}

static void testWriteRounding()
{
    qDebug() << "\n=== WinOLS write quantisation ===";
    MapInfo m = makeMap(1, 1, 1);   // u8
    auto rawByte = [&](double raw) -> int {
        const CodecResult r = MapValueCodec::rawToBytes(raw, m, ByteOrder::BigEndian);
        return r.rawBytes.isEmpty() ? -1 : int(quint8(r.rawBytes.at(0)));
    };
    CHECK(rawByte(1.5) == 1, "1.5 truncates to 1 (not round-to-nearest)");
    CHECK(rawByte(1.99) == 2, "1.99 nudges to 2");
    CHECK(rawByte(1.004) == 1, "1.004 stays 1");
    CHECK(rawByte(0.5) == 0, "0.5 truncates to 0");

    MapInfo s = makeMap(1, 1, 1);
    s.dataSigned = true;
    auto signedByte = [&](double raw) -> int {
        const CodecResult r = MapValueCodec::rawToBytes(raw, s, ByteOrder::BigEndian);
        return r.rawBytes.isEmpty() ? 0 : int(qint8(r.rawBytes.at(0)));
    };
    CHECK(signedByte(-1.5) == -1, "-1.5 truncates to -1");
    CHECK(signedByte(-1.99) == -2, "-1.99 nudges to -2");
}

static void testStrideAddressing()
{
    qDebug() << "\n=== SkipBytes / LineSkipBytes addressing ===";
    MapInfo m = makeMap(1, 2, 2);
    m.dataSize = 1;
    m.skipBytes = 1;        // one filler byte per cell
    m.lineSkipBytes = 2;    // two filler bytes per row
    CHECK(m.cellStride() == 2 && m.rowStride() == 6, "strides derived from wire fields");
    CHECK(m.cellOffset(0, 0) == 0 && m.cellOffset(0, 1) == 2, "row 0 cells");
    CHECK(m.cellOffset(1, 0) == 6 && m.cellOffset(1, 1) == 8, "row 1 adds rowStride");
    QByteArray data(16, '\0');
    data[0] = char(11);
    data[2] = char(22);
    data[6] = char(33);
    data[8] = char(44);
    CHECK(MapValueCodec::decode(data, m.cellOffset(0, 1), m, ByteOrder::BigEndian)
              .physicalValue == 22.0, "decode honours the stride");
    CHECK(MapValueCodec::decode(data, m.cellOffset(1, 0), m, ByteOrder::BigEndian)
              .physicalValue == 33.0, "decode honours the row stride");
}

static void testValueNames()
{
    qDebug() << "\n=== WinOLS value-name tables ===";
    MapInfo m = makeMap(1, 1, 1);
    m.valueNames = {{1, QStringLiteral("On")},
                    {2, QStringLiteral("Off ##00FF00")}};
    QByteArray data("\x01", 1);
    const CodecResult r1 = MapValueCodec::decode(data, 0, m, ByteOrder::BigEndian);
    CHECK(MapValueCodec::formatPhysical(r1, m) == "On", "key 1 -> On");
    data[0] = '\x02';
    const CodecResult r2 = MapValueCodec::decode(data, 0, m, ByteOrder::BigEndian);
    CHECK(MapValueCodec::formatPhysical(r2, m) == "Off", "color suffix stripped");
    data[0] = '\x03';
    const CodecResult r3 = MapValueCodec::decode(data, 0, m, ByteOrder::BigEndian);
    CHECK(MapValueCodec::formatPhysical(r3, m) == "3", "unmatched key falls back");

    QString label;
    QColor color;
    CHECK(MapValueCodec::valueNameFor(m, 2.0, &label, &color)
              && label == "Off"
              && color.isValid() && color.green() == 0xFF,
          "value-name colour parsed from ##RRGGBB");
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testBitCells();
    testTypedDecode();
    testBitWriteRefused();
    testRomValueWidths();
    testIgnoreScaling();
    testParsePhysicalText();
    testMapLinks();
    testWriteRounding();
    testStrideAddressing();
    testValueNames();
    qDebug() << "\n" << passes << "passed," << failures << "failed";
    return failures ? 1 : 0;
}
