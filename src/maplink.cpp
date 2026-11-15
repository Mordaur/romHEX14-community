/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "maplink.h"
#include "mapvaluecodec.h"

namespace {

double axisValue(const AxisInfo &ax, const QByteArray &data,
                 ByteOrder projectByteOrder, int index)
{
    // DataSrc-aware raw sequence (ROM, running sum/sub, backwards, pairs).
    const QVector<double> values = axisRawValues(ax, data, projectByteOrder);
    const int count = !ax.fixedValues.isEmpty() ? ax.fixedValues.size()
                    : (!values.isEmpty() ? values.size()
                    : (ax.ptsCount > 0 ? ax.ptsCount : 0));
    const int i = reversedAxisIndex(index, count, ax.reverse);
    if (ax.dataSrc == 8) return 0.0;   // string labels are not numeric operands
    double raw = 0.0;
    bool have = false;
    bool fromFixed = false;
    if (!ax.fixedValues.isEmpty() && i >= 0 && i < ax.fixedValues.size()) {
        raw = ax.fixedValues[i];
        have = true;
        fromFixed = true;
    } else if (i >= 0 && i < values.size()) {
        raw = values[i];
        have = true;
    }
    if (!have) return 0.0;
    if (fromFixed && ax.fixedValuesArePhysical) return raw;
    return (ax.hasScaling && ax.scaling.type != CompuMethod::Type::Identical)
        ? ax.scaling.toPhysical(raw) : raw;
}

bool linkedValue(const MapInfo &linked, int cellIndex, const QByteArray &data,
                 ByteOrder projectByteOrder, double *out)
{
    const int count = qMax(1, linked.dimensions.x) * qMax(1, linked.dimensions.y);
    if (cellIndex < 0 || cellIndex >= count) return false;
    const uint32_t offset = linked.cellDataStart()
        + uint32_t(cellIndex) * uint32_t(qMax(1, linked.dataSize));
    const CodecResult value = MapValueCodec::decode(data, offset, linked,
                                                    projectByteOrder);
    if (!value.isUsable()) return false;
    *out = value.physicalValue;
    return true;
}

} // namespace

MapLinkAdjustment MapLink::resolve(const MapInfo &map, int linkedCellIndex,
                                   int columnIndex, int rowIndex,
                                   const QVector<MapInfo> &maps,
                                   const QByteArray &data,
                                   ByteOrder projectByteOrder)
{
    MapLinkAdjustment adjustment;
    const int selector = map.mapLink;

    const int mapCount = maps.size();
    auto applyLinked = [&](const MapInfo &linked, bool multiply) {
        double value = 0.0;
        if (!linkedValue(linked, linkedCellIndex, data, projectByteOrder, &value))
            return;
        if (multiply) adjustment.factor *= value;
        else          adjustment.offset += value;
        adjustment.active = true;
    };

    // Prefer the stable UID target.  The numeric selector remains the
    // WinOLS-compatible wire value and is kept in sync by
    // Project::refreshMapLinkReferences().
    if (!map.mapLinkUid.isEmpty()) {
        for (const MapInfo &linked : maps) {
            if (linked.uid != map.mapLinkUid) continue;
            applyLinked(linked, map.mapLinkMultiply);
            return adjustment;
        }
        return adjustment;   // target deleted or unresolved
    }

    if (selector < 0) return adjustment;

    auto applyLinkedIndex = [&](int index, bool multiply) {
        if (index < 0 || index >= mapCount) return;
        applyLinked(maps[index], multiply);
    };

    if (selector < mapCount) {
        applyLinkedIndex(selector, false);
        return adjustment;
    }
    if (selector >= 100000000 && selector < 100000000 + mapCount) {
        applyLinkedIndex(selector - 100000000, true);
        return adjustment;
    }

    // 2xxxxxxx operands read the axis that labels the displayed column/row.
    const AxisInfo &columnAxis = mapColumnAxis(map);
    const AxisInfo &rowAxis = mapRowAxis(map);
    switch (selector) {
    case 200000000:
        adjustment.offset += axisValue(columnAxis, data, projectByteOrder, columnIndex);
        adjustment.active = true;
        break;
    case 200000001:
        adjustment.offset += axisValue(rowAxis, data, projectByteOrder, rowIndex);
        adjustment.active = true;
        break;
    case 200000002:
        adjustment.factor *= axisValue(columnAxis, data, projectByteOrder, columnIndex);
        adjustment.active = true;
        break;
    case 200000003:
        adjustment.factor *= axisValue(rowAxis, data, projectByteOrder, rowIndex);
        adjustment.active = true;
        break;
    default:
        break;
    }
    return adjustment;
}
