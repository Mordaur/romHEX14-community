/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// Header-only data-model checks: WinOLS KennTyp enum, mirror index math, and
// reciprocal scaling conversion. No linking against project serialization.
#include <QCoreApplication>
#include <QDebug>
#include <cmath>
#include "../src/romdata.h"

static int failures = 0, passes = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { qCritical() << "FAIL:" << msg; ++failures; } \
    else { qDebug() << "  OK:" << msg; ++passes; } \
} while(0)

static bool near(double a, double b, double eps = 1e-9) { return std::abs(a - b) < eps; }

static void testTypeEnum()
{
    qDebug() << "\n=== KennTyp enum ===";
    CHECK(mapTypeFromWinOlsEnum(2) == "VALUE", "'2' -> VALUE");
    CHECK(mapTypeFromWinOlsEnum(3) == "CURVE", "'3' -> CURVE");
    CHECK(mapTypeFromWinOlsEnum(4) == "MAP",   "'4' -> MAP");
    CHECK(mapTypeFromWinOlsEnum(5) == "MAP_INVERSE", "'5' -> MAP_INVERSE");
    CHECK(mapTypeFromWinOlsEnum(0) == "VALUE", "unknown -> VALUE");
    CHECK(mapTypeToWinOlsEnum("VALUE") == 2 && mapTypeToWinOlsEnum("CURVE") == 3
          && mapTypeToWinOlsEnum("MAP") == 4 && mapTypeToWinOlsEnum("MAP_INVERSE") == 5,
          "type <-> enum round-trip");
    // Pre-rename spelling still present in old .rx14proj files and JSON input.
    // Project load normalises it to MAP; this guard keeps direct lookups sane.
    CHECK(mapTypeToWinOlsEnum("2D Inverse") == 5,
          "legacy '2D Inverse' -> eZweiInv");
}

static void testReversedAxisIndex()
{
    qDebug() << "\n=== mirror/reverse index ===";
    CHECK(reversedAxisIndex(0, 5, false) == 0 && reversedAxisIndex(4, 5, false) == 4,
          "no reverse is identity");
    CHECK(reversedAxisIndex(0, 5, true) == 4 && reversedAxisIndex(4, 5, true) == 0
          && reversedAxisIndex(2, 5, true) == 2,
          "reverse maps i -> count-1-i");
    CHECK(reversedAxisIndex(0, 0, true) == 0, "empty axis is identity");
    CHECK(reversedAxisIndex(0, 1, true) == 0, "single-point axis is identity");
}

static void testReciprocalConversion()
{
    qDebug() << "\n=== WinOLS reciprocal conversion ===";
    CompuMethod cm;
    cm.type = CompuMethod::Type::RationalFunction;
    cm.rfA = 0.0; cm.rfD = 0.0; cm.rfE = 1.0;
    const double factor = 2.5, offset = 100.0, pre = 3.0;
    cm.rfB = -pre; cm.rfF = -offset; cm.rfC = pre * offset + factor;
    for (double raw : {0.0, 1.0, 4.0, 42.0}) {
        const double phys = factor / (raw + pre) + offset;
        CHECK(near(cm.toPhysical(raw), phys),
              QString("toPhysical(%1) = factor/(raw+pre)+offset").arg(raw));
        CHECK(near(cm.toRaw(phys), raw),
              QString("toRaw inverts at raw=%1").arg(raw));
    }
}

static void testDefaults()
{
    qDebug() << "\n=== model defaults ===";
    MapInfo m;
    CHECK(!m.viewDifference && !m.viewPercent && !m.viewOriginalValues,
          "view flags default off");
    CHECK(m.displayRadix == 10, "map radix defaults to 10");
    AxisInfo ax;
    CHECK(!ax.reverse && ax.radix == 10, "axis reverse off, radix 10");

    MapInfo inverse;
    inverse.type = QStringLiteral("MAP_INVERSE");
    inverse.xAxis.inputName = QStringLiteral("row-axis");
    inverse.yAxis.inputName = QStringLiteral("column-axis");
    CHECK(mapColumnAxis(inverse).inputName == "column-axis"
          && mapRowAxis(inverse).inputName == "row-axis",
          "MAP_INVERSE swaps effective axis roles without changing storage");
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testTypeEnum();
    testReversedAxisIndex();
    testReciprocalConversion();
    testDefaults();
    qDebug() << "\n" << passes << "passed," << failures << "failed";
    return failures ? 1 : 0;
}
