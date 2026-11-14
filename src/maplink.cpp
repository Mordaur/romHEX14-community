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
    const int count = !ax.fixedValues.isEmpty() ? ax.fixedValues.size()
                    : (ax.hasPtsAddress && ax.ptsCount > 0 ? ax.ptsCount : 0);
    const int i = reversedAxisIndex(index, count, ax.reverse);
    double raw = i;
    bool have = false;
    bool fromFixed = false;
    if (!ax.fixedValues.isEmpty() && i < ax.fixedValues.size()) {
        raw = ax.fixedValues[i];
        have = true;
        fromFixed = true;
    } else if (ax.hasPtsAddress && i < ax.ptsCount) {
        const int offset = int(ax.ptsAddress) + i * qMax(1, ax.ptsDataSize);
        if (offset >= 0 && offset + qMax(1, ax.ptsDataSize) <= data.size()) {
            raw = readTypedRomValue(
                reinterpret_cast<const uint8_t *>(data.constData()), data.size(),
                uint32_t(offset), ax.ptsDataSize,
                axisByteOrder(ax, projectByteOrder), ax.ptsSigned, ax.ptsDataType);
            have = true;
        }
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
    if (selector < 0) return adjustment;

    const int mapCount = maps.size();
    auto applyLinked = [&](int index, bool multiply) {
        if (index < 0 || index >= mapCount) return;
        double value = 0.0;
        if (!linkedValue(maps[index], linkedCellIndex, data, projectByteOrder, &value))
            return;
        if (multiply) adjustment.factor *= value;
        else          adjustment.offset += value;
        adjustment.active = true;
    };

    if (selector < mapCount) {
        applyLinked(selector, false);
        return adjustment;
    }
    if (selector >= 100000000 && selector < 100000000 + mapCount) {
        applyLinked(selector - 100000000, true);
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
