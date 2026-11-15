/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// XDF import coverage added from the stageX format/OSS reference:
// lowercase baseoffset, decimalpl, outputtype, XDFFLAG masks, a/X+b
// equations, column-major flag and strict-reader export header.
#include <QCoreApplication>
#include <QDebug>
#include <QByteArray>
#include <QFile>

#include "../src/io/XdfIo.h"

static int failures = 0, passes = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { qCritical() << "FAIL:" << msg; ++failures; } \
    else { qDebug() << "  OK:" << msg; ++passes; } \
} while (0)

static const char *kXdf =
    "<XDFFORMAT version=\"1.60\">"
    "<XDFHEADER>"
    "<baseoffset offset=\"0x100\" subtract=\"0\"/>"
    "<DEFAULTS signed=\"0\" lsbfirst=\"0\" float=\"0\" datasizeinbits=\"8\" sigdigits=\"2\" outputtype=\"1\"/>"
    "<REGION size=\"0x1000\"/>"
    "<CATEGORY index=\"0\" name=\"Cat\"/>"
    "</XDFHEADER>"
    "<XDFCONSTANT uniqueid=\"0x1\">"
    "<title>Const</title>"
    "<EMBEDDEDDATA mmedaddress=\"0x10\" mmedelementsizebits=\"16\" mmedtypeflags=\"0x2\"/>"
    "<units>rpm</units>"
    "<MATH equation=\"X*0.5+10\"/>"
    "<decimalpl>2</decimalpl>"
    "<outputtype>1</outputtype>"
    "</XDFCONSTANT>"
    "<XDFTABLE uniqueid=\"0x2\">"
    "<title>Tab</title>"
    "<XDFAXIS id=\"x\">"
    "<indexcount>2</indexcount>"
    "<MATH equation=\"X*0.5+1\"/>"
    "<LABEL index=\"0\" value=\"100\"/>"
    "<LABEL index=\"1\" value=\"200\"/>"
    "</XDFAXIS>"
    "<XDFAXIS id=\"y\"><indexcount>1</indexcount></XDFAXIS>"
    "<XDFAXIS id=\"z\">"
    "<EMBEDDEDDATA mmedaddress=\"0x20\" mmedelementsizebits=\"8\" mmedrowcount=\"1\" mmedcolcount=\"2\" mmedtypeflags=\"0x4\"/>"
    "<MATH equation=\"320/X - 273\"/>"
    "<decimalpl>1</decimalpl>"
    "<outputtype>3</outputtype>"
    "</XDFAXIS>"
    "</XDFTABLE>"
    "<XDFFLAG uniqueid=\"0x3\">"
    "<title>Flag</title>"
    "<EMBEDDEDDATA mmedaddress=\"0x30\" mmedelementsizebits=\"8\"/>"
    "<mask>0x04</mask>"
    "</XDFFLAG>"
    "</XDFFORMAT>";

static const MapInfo *find(const QVector<MapInfo> &maps, const QString &name)
{
    for (const auto &m : maps)
        if (m.name == name) return &m;
    return nullptr;
}

static void testImport()
{
    qDebug() << "\n=== XDF import coverage ===";
    const auto res = xdf::importFromXml(QByteArray(kXdf));
    CHECK(res.error.isEmpty() && res.maps.size() == 3,
          QString("import ok (%1 maps, %2 warnings)").arg(res.maps.size()).arg(res.warnings.size()));

    const MapInfo *c = find(res.maps, "Const");
    CHECK(c && c->address == 0x110 && c->dataSize == 2 && !c->cellBigEndian,
          "lowercase baseoffset added + little-endian 16-bit");
    CHECK(c && c->scaling.format == "%.2f" && c->scaling.linA == 0.5 && c->scaling.linB == 10.0,
          "decimalpl + linear MATH");

    const MapInfo *t = find(res.maps, "Tab");
    CHECK(t && t->address == 0x120 && t->dimensions.x == 2 && t->dimensions.y == 1,
          "table address/dimensions");
    CHECK(t && t->columnMajor, "mmedtypeflags 0x04 -> column-major");
    CHECK(t && t->displayRadix == 16 && t->scaling.format == "%.1f",
          "outputtype 3 -> hex, decimalpl 1");
    CHECK(t && t->xAxis.fixedValuesArePhysical
              && t->xAxis.fixedValues.size() == 2
              && t->xAxis.fixedValues[0] == 100.0
              && t->xAxis.fixedValues[1] == 200.0,
          "LABEL axis values stay physical despite axis MATH");
    CHECK(t && t->hasScaling && t->scaling.type == CompuMethod::Type::RationalFunction,
          "a/X+b equation imported as rational scaling");
    if (t && t->hasScaling)
        CHECK(std::abs(t->scaling.toPhysical(320.0) - (-272.0)) < 1e-9,
              "phys(320) = 320/320 - 273");

    const MapInfo *f = find(res.maps, "Flag");
    CHECK(f && f->cellDataType == 9 && f->dimensions.x == 1 && f->dimensions.y == 1
              && f->hasScaling && f->scaling.linA == 4.0,
          "XDFFLAG mask 0x04 -> 1x1 eBitLoHi bit 2");
}

static void testExport()
{
    qDebug() << "\n=== XDF export compat ===";
    MapInfo flag;
    flag.name = "Switch";
    flag.type = "VALUE";
    flag.address = 0x30;
    flag.dataSize = 1;
    flag.dimensions = {1, 1};
    flag.cellDataType = 9;
    flag.hasScaling = true;
    flag.scaling.type = CompuMethod::Type::Linear;
    flag.scaling.linA = 8.0;   // bit 3

    xdf::ExportOptions opt;
    MapInfo reg;
    reg.name = "Reg";
    reg.type = "VALUE";
    reg.address = 0x40;
    reg.dataSize = 2;
    reg.dimensions = {1, 1};
    reg.hasScaling = true;
    reg.scaling.type = CompuMethod::Type::Linear;
    reg.scaling.linA = 0.5;
    reg.scaling.format = QStringLiteral("%.2f");

    const QByteArray xml = xdf::exportToXml({flag, reg}, opt);
    CHECK(xml.contains("<flags>0x1</flags>"), "header flags emitted");
    CHECK(xml.contains("<deftitle>"), "deftitle emitted");
    CHECK(xml.contains("XDFFLAG"), "bit map exported as XDFFLAG");
    CHECK(xml.contains("<mask>0x08</mask>"), "mask emitted from the bit selector");
    CHECK(xml.contains("<decimalpl>2</decimalpl>"), "decimalpl emitted for regular items");

    const auto back = xdf::importFromXml(xml);
    CHECK(back.error.isEmpty() && back.maps.size() == 2
              && back.maps[0].cellDataType == 9 && back.maps[0].scaling.linA == 8.0,
          "flag round-trips through export/import");
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc > 1) {
        QFile f(QString::fromLocal8Bit(argv[1]));
        if (!f.open(QIODevice::ReadOnly)) {
            qCritical() << "cannot open" << argv[1];
            return 2;
        }
        const auto r = xdf::importFromXml(f.readAll());
        qInfo().noquote() << QStringLiteral("maps=%1 warnings=%2 error=%3")
                                 .arg(r.maps.size()).arg(r.warnings.size())
                                 .arg(r.error.isEmpty() ? QStringLiteral("-") : r.error);
        for (int i = 0; i < qMin(5, int(r.warnings.size())); ++i)
            qInfo().noquote() << "  warning:" << r.warnings[i];
        return r.error.isEmpty() ? 0 : 1;
    }
    testImport();
    testExport();
    qDebug() << "\n" << passes << "passed," << failures << "failed";
    return failures ? 1 : 0;
}
