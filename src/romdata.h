/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QColor>
#include <QMetaType>
#include <cmath>
#include <cstring>
#include <QString>
#include <QVector>
#include <QSet>
#include <QHash>
#include <QVariant>
#include <cstdint>
#include <limits>

// Shared ROM data model
struct MapDimensions {
    int x = 1;
    int y = 1;
};

// Physical-unit conversion from A2L COMPU_METHOD
struct CompuMethod {
    enum class Type { Identical, Linear, RationalFunction };
    Type    type   = Type::Identical;
    QString unit;
    QString format; // e.g. "%6.2f"

    // LINEAR: physical = a * raw + b
    double linA = 1.0, linB = 0.0;

    // RATIONAL_FUNCTION: physical = (a*x² + b*x + c) / (d*x² + e*x + f)
    double rfA = 0, rfB = 0, rfC = 0;
    double rfD = 0, rfE = 1, rfF = 0;

    // Inverse: physical → raw (for write-back)
    double toRaw(double phys) const {
        switch (type) {
        case Type::Linear:
            return (linA != 0.0) ? (phys - linB) / linA : phys;
        case Type::RationalFunction:
            // ASAP2 COEFFS a b c d e f is defined as physical-to-internal:
            //   raw = (rfA*phys² + rfB*phys + rfC) / (rfD*phys² + rfE*phys + rfF)
            // so this direction is direct.
            {
                const double num = rfA*phys*phys + rfB*phys + rfC;
                const double den = rfD*phys*phys + rfE*phys + rfF;
                return (den != 0.0) ? num / den : 0.0;
            }
        default: return phys;
        }
    }

    double toPhysical(double raw) const {
        switch (type) {
        case Type::Linear:
            return linA * raw + linB;
        case Type::RationalFunction: {
            // ASAP2 COEFFS a b c d e f defines the physical-to-internal formula:
            //   raw = (a·phys² + b·phys + c) / (d·phys² + e·phys + f)
            // We need the inverse (raw → phys).
            // For the linear case (a = d = 0):
            //   phys = (c - raw·f) / (raw·e - b)
            if (rfA == 0.0 && rfD == 0.0) {
                const double denom = raw * rfE - rfB;
                return (denom != 0.0) ? (rfC - raw * rfF) / denom : 0.0;
            }
            // Full quadratic case (very rare in ECU A2Ls): fall back to direct eval.
            const double num = rfA*raw*raw + rfB*raw + rfC;
            const double den = rfD*raw*raw + rfE*raw + rfF;
            return (den != 0.0) ? num / den : 0.0;
        }
        default:
            return raw;
        }
    }

    QString formatValue(double phys) const {
        if (phys == 0.0) phys = 0.0;   // normalise -0
        int prec = 2;
        bool isFloat = true;
        if (!format.isEmpty()) {
            int dot = format.indexOf('.');
            if (dot >= 0) {
                int end = dot + 1;
                while (end < format.size() && format[end].isDigit()) ++end;
                prec = format.mid(dot+1, end-dot-1).toInt();
            }
            isFloat = format.contains('f') || format.contains('e');
        }
        if (!isFloat && prec == 0)
            return QString::number((long long)phys);
        return QString::number(phys, 'f', qBound(0, prec, 100));
    }
};

// Axis descriptor — holds labels/values for one axis of a map
struct AxisInfo {
    QString     inputName;          // e.g. "n_mot", "v_fahrzeug"
    CompuMethod scaling;            // unit conversion for axis tick labels
    bool        hasScaling = false;

    // Fixed axis values computed from FIX_AXIS_PAR / FIX_AXIS_PAR_DIST in A2L
    // (no ROM read required — values fully known at parse time)
    QVector<double> fixedValues;

    // Axis values stored in ROM (from AXIS_PTS or STD_AXIS / OLS axis sub-rec)
    uint32_t    ptsAddress  = 0;    // file offset into ROM
    int         ptsCount    = 0;    // number of axis points
    int         ptsDataSize = 2;    // bytes per axis value (derived from ptsDataType for OLS format)
    bool        ptsSigned   = false; // true for SBYTE/SWORD/SLONG (or OLS flag3)
    bool        hasPtsAddress = false;

    // OLS format: drives the byte layoutub_7FF72EDDDED0.
    // See AXIS_CELLWIDTH_SCHEMA.md.
    // Values:  1/8/9 = u8;  2 = u16 BE;  3 = u16 LE;  4 = u32 BE;  5 = u32 LE;
    //          6 = float BE;  7 = float LE;  10 = 64-bit BE;  11 = 64-bit LE;
    //          12 = double BE;  13 = double LE.
    // 0 = "unknown / not from OLS format" (A2L integer imports leave this at 0
    // and rely on the ptsDataSize/ptsSigned pair; A2L float imports map their
    // FLOAT32/FLOAT64 datatype onto 6/7/12/13 so the codec decodes IEEE).
    uint32_t    ptsDataType = 0;
    bool        ptsBigEndian = false; // true for BE variants of ptsDataType
    bool        reverse = false;      // WinOLS StuetzX/Y.bRueckwaerts (mirror/backwards)
    int         radix = 10;           // WinOLS StuetzX/Y.Radix (10/16/2)
    int         dataSrc = 1;          // WinOLS +0x2F4 DataSrc (0..8)
    QStringList stringValues;         // DataSrc==8 user-defined per-point labels
    int         dataHeader = 0;       // WinOLS +0x2FC bytes before the axis data
    int         skipBytes = 0;        // WinOLS +0x2F8 bytes between axis points
    int         signatureByte = 0;    // WinOLS +0x2F0 validation marker

    bool hasValues() const {
        return !fixedValues.isEmpty() || hasPtsAddress;
    }
    // A2L FIX_AXIS_PAR values are already physical; OLS breakpoints are raw.
    bool fixedValuesArePhysical = false;
};

struct MapInfo {
    QString name;
    QString id;            // WinOLS Technical Identifier / Map ID (e.g. "med17.9_compress")
    QString uid;           // Stable RX14 identity (assigned once, persisted)
    QString description;
    QString type;          // MAP, CURVE, VALUE, VAL_BLK, MAP_INVERSE
                           // MAP_INVERSE is an axis-role interpretation; dimensions and
                           // cell storage remain unchanged.
    int markerPos = 0;     // WinOLS per-map `marker` byte (+0x1A0, gate 268)
    int mapLink = -1;      // WinOLS +0x90 linked-map selector/operator (-1 = none)
    QString mapLinkUid;    // Stable target UID for map-index operands
    bool mapLinkMultiply = false; // true = 100000000+i factor link, false = offset link
    uint32_t rawAddress = 0;
    uint32_t address = 0;  // file offset (rawAddress - baseAddress)
    int length = 0;
    MapDimensions dimensions;
    int dataSize = 2;      // 1, 2, or 4 bytes per element (derived from cellDataType for OLS format)
    bool dataSigned = false; // true for SBYTE/SWORD/SLONG datatypes (or OLS cell flag at +261)
    int skipBytes = 0;       // WinOLS map +0xA8: bytes skipped between cells
    int lineSkipBytes = 0;   // WinOLS map +0xAC: extra bytes skipped between rows
    int bitsPerRow = 1;      // WinOLS map +0x17C: packed bits per group (DataOrg 8/9)

    // WinOLS map view flags / display radix (persisted).  Verified offsets in
    // ols.64Bit.unpacked.exe: bDelta +0x106, bProzent +0x107, bOriginalWerte
    // +0x10a, Radix +0xa4 (10/16/2).
    bool viewDifference     = false;   // bDelta
    bool viewPercent        = false;   // bProzent
    bool viewOriginalValues = false;   // bOriginalWerte
    int  displayRadix       = 10;      // Radix: 10, 16 or 2
    int  viewMode           = 0;       // WinOLS +0x4C (0..3 display mode)
    int  rightWindow        = 0;       // WinOLS +0x94 (0..3 right pane)
    // WinOLS enum/label lookup table (+0x1B8 keys, +0x1E0 strings).
    QVector<QPair<qint64, QString>> valueNames;
    CompuMethod scaling;
    bool hasScaling = false;
    bool ignoreScaling = false;  // WinOLS bOriginal (+0x109): show raw unscaled values
    AxisInfo xAxis;             // column axis (first  AXIS_DESCR)
    AxisInfo yAxis;             // row    axis (second AXIS_DESCR)
    uint32_t mapDataOffset = 0; // bytes to skip past inline axis data (STD_AXIS)
    int  linkConfidence = 0;    // 0 = original (no link), 40/60/80/95/100 = linked
    bool columnMajor = false;  // true = COLUMN_DIR (x fastest), false = ROW_DIR (y fastest, Bosch default)
    QString userNotes;          // user-written comments, persisted in project file
    QString folderPath;         // "/"-delimited group path for the project tree
                                // (e.g. "Boost/Limits"); empty = project root.
                                // Populated from A2L GROUPs / OLS folders on import.

    // OLS format: virtual base address used by newer file versions to remap
    // rom_addr -> file offset via file_pos = file_size - (base - rom_addr).
    // 0 = unset.
    uint32_t olsUniversalBase = 0;

    // OLS format: byte layout enum for CELL data (analogue of
    // AxisInfo::ptsDataType for cells). Values:
    //   1/8/9 = u8; 2 = u16 BE; 3 = u16 LE; 4 = u32 BE; 5 = u32 LE;
    //   6 = float BE; 7 = float LE; 10 = 64-bit BE; 11 = 64-bit LE;
    //   12 = double BE; 13 = double LE.
    // 0 = unknown / not from OLS (A2L imports rely on dataSize/dataSigned).
    uint32_t cellDataType = 0;
    bool     cellBigEndian = false;  // true for BE variants of cellDataType

    // Storage for WinOLS Lua map properties that have no direct MapInfo field.
    // Used by windowSetMapProperties / windowGetMapProperties for the
    // "accepted no-op" property bag (Spalten with no axis, StuetzX.bRueckwaerts,
    // etc).  Sprint L spec §5.0.2.  Not persisted to .rx14proj — purely a
    // per-session compatibility shim so WinOLS scripts that touch many
    // properties don't fail with "unknown property".
    QHash<QString, QVariant> sideProps;

    QVariant getSideProp(const QString &name) const {
        return sideProps.value(name);
    }
    void setSideProp(const QString &name, const QVariant &v) {
        sideProps.insert(name, v);
    }

    // Canonical editable-cell range.  `length` may include inline axes or
    // importer-specific record data, while dimensions × dataSize describes
    // the cell grid.  Keep consumers from outlining/selecting axis bytes.
    uint32_t cellDataStart() const {
        return address + mapDataOffset;
    }

    // WinOLS strides: +0xA8 SkipBytes per cell, +0xAC LineSkipBytes per row.
    int cellStride() const { return qMax(1, dataSize) + qMax(0, skipBytes); }
    int rowStride() const {
        return qMax(1, dimensions.x) * cellStride() + qMax(0, lineSkipBytes);
    }
    // Byte offset of a native (storage) cell.  Bit cells use one addressable
    // byte per logical cell and therefore do not apply the stride here.
    uint32_t cellOffset(int nativeRow, int nativeCol) const {
        if (cellDataType == 8 || cellDataType == 9)
            return cellDataStart()
                 + uint32_t(nativeRow * qMax(1, dimensions.x) + nativeCol);
        if (columnMajor)
            return cellDataStart()
                 + uint32_t(nativeCol)
                       * uint32_t(qMax(1, dimensions.y) * cellStride()
                                  + qMax(0, lineSkipBytes))
                 + uint32_t(nativeRow) * uint32_t(cellStride());
        return cellDataStart()
             + uint32_t(nativeRow) * uint32_t(rowStride())
             + uint32_t(nativeCol) * uint32_t(cellStride());
    }

    int cellDataLength() const {
        const qint64 rows = qMax(1, dimensions.y);
        const qint64 cols = qMax(1, dimensions.x);
        const qint64 calculatedBytes = (cellDataType == 8 || cellDataType == 9)
            ? rows * cols
            : rows * qint64(rowStride());
        const qint64 storedBytes = qMax<qint64>(0, qint64(length) - mapDataOffset);
        const qint64 bytes = storedBytes > 0
            ? qMin(storedBytes, calculatedBytes) : calculatedBytes;
        return int(qMin<qint64>(bytes, std::numeric_limits<int>::max()));
    }

    bool operator==(const MapInfo &o) const {
        return name == o.name && address == o.address;
    }
};

// WinOLS KennTyp enum ↔ romHEX14 string-typed MapInfo::type bridge.
// Verified against WinOLS ols.64Bit.unpacked.exe (FUN_7ff6e2646af8):
//   1 = eHexDump, 2 = eEinzel, 3 = eEindim, 4 = eZweidim, 5 = eZweiInv.
// (romHEX has no "axis" KennTyp; unknown/other values map to VALUE.)
inline QString mapTypeFromWinOlsEnum(int e) {
    switch (e) {
    case 2: return QStringLiteral("VALUE");        // eEinzel (single value)
    case 3: return QStringLiteral("CURVE");        // eEindim (one-dimensional)
    case 4: return QStringLiteral("MAP");          // eZweidim (two-dimensional)
    case 5: return QStringLiteral("MAP_INVERSE");  // eZweiInv
    default: return QStringLiteral("VALUE");       // eKennTypNone / eHexDump
    }
}

inline int mapTypeToWinOlsEnum(const QString &t) {
    if (t == QStringLiteral("VALUE"))       return 2;   // eEinzel
    if (t == QStringLiteral("CURVE"))       return 3;   // eEindim
    if (t == QStringLiteral("MAP"))         return 4;   // eZweidim
    // "2D Inverse" is the legacy pre-rename spelling; normalisation on project
    // load maps it to MAP, but tolerate it here for JSON/Lua input paths.
    if (t == QStringLiteral("MAP_INVERSE")
        || t == QStringLiteral("2D Inverse")) return 5;  // eZweiInv
    return 0;                                            // eKennTypNone
}

// WinOLS mirror/reverse (StuetzX/Y.bRueckwaerts): map a display index to the
// source index along one axis. Shared by the editor so it can be unit-tested.
inline int reversedAxisIndex(int index, int count, bool reverse) {
    return (reverse && count > 0) ? (count - 1 - index) : index;
}

inline bool isInverseMapType(const MapInfo &map) {
    return map.type == QStringLiteral("MAP_INVERSE");
}

inline const AxisInfo &mapColumnAxis(const MapInfo &map) {
    return isInverseMapType(map) ? map.yAxis : map.xAxis;
}

inline const AxisInfo &mapRowAxis(const MapInfo &map) {
    return isInverseMapType(map) ? map.xAxis : map.yAxis;
}

struct MapRegion {
    uint32_t start = 0;
    int length = 0;
    QString name;
};

inline MapRegion cellDataRegion(const MapInfo &map)
{
    return {map.cellDataStart(), map.cellDataLength(), map.name};
}

Q_DECLARE_METATYPE(MapInfo)

enum class ByteOrder { BigEndian, LittleEndian };

inline ByteOrder cellByteOrder(const MapInfo &m, ByteOrder projectBO) {
    return m.cellDataType != 0
        ? (m.cellBigEndian ? ByteOrder::BigEndian : ByteOrder::LittleEndian)
        : projectBO;
}

inline ByteOrder axisByteOrder(const AxisInfo &a, ByteOrder projectBO) {
    return a.ptsDataType != 0
        ? (a.ptsBigEndian ? ByteOrder::BigEndian : ByteOrder::LittleEndian)
        : projectBO;
}

// Read an unsigned value from ROM data at given offset
inline uint32_t readRomValue(const uint8_t *data, int dataLen, uint32_t offset, int cellSize, ByteOrder bo) {
    if (!data || (int)(offset + cellSize) > dataLen) return 0;
    if (cellSize == 1) return data[offset];
    if (cellSize == 2) {
        return (bo == ByteOrder::BigEndian)
            ? ((uint32_t)data[offset] << 8) | data[offset + 1]
            : data[offset] | ((uint32_t)data[offset + 1] << 8);
    }
    if (cellSize == 4) {
        if (bo == ByteOrder::BigEndian) {
            return ((uint32_t)data[offset] << 24) | ((uint32_t)data[offset+1] << 16)
                 | ((uint32_t)data[offset+2] << 8) | data[offset+3];
        } else {
            return data[offset] | ((uint32_t)data[offset+1] << 8)
                 | ((uint32_t)data[offset+2] << 16) | ((uint32_t)data[offset+3] << 24);
        }
    }
    return 0;
}

// Sign-extend a raw uint32_t based on cell size (for SBYTE/SWORD/SLONG)
inline double signExtendRaw(uint32_t raw, int cellSize, bool isSigned) {
    if (!isSigned) return (double)raw;
    switch (cellSize) {
    case 1: return (double)(int8_t)(uint8_t)raw;
    case 2: return (double)(int16_t)(uint16_t)raw;
    case 4: return (double)(int32_t)raw;
    default: return (double)raw;
    }
}

// Read a value as double, handling signed types (SBYTE/SWORD/SLONG) correctly
// Read a value as double.  64-bit cells were previously unsupported and
// silently returned 0 in every legacy reader (axis decode, tables, exports).
inline double readRomValueAsDouble(const uint8_t *data, int dataLen, uint32_t offset,
                                    int cellSize, ByteOrder bo, bool isSigned) {
    if (cellSize == 8) {
        if (!data || qint64(offset) + 8 > dataLen) return 0.0;
        quint64 bits = 0;
        if (bo == ByteOrder::BigEndian) {
            for (int i = 0; i < 8; ++i)
                bits = (bits << 8) | data[offset + i];
        } else {
            for (int i = 7; i >= 0; --i)
                bits = (bits << 8) | data[offset + i];
        }
        return isSigned ? double(qint64(bits)) : double(bits);
    }
    uint32_t raw = readRomValue(data, dataLen, offset, cellSize, bo);
    return signExtendRaw(raw, cellSize, isSigned);
}

// True for the OLS float cell codes (6/7 float32 BE/LE, 12/13 float64 BE/LE).
inline bool isFloatDataType(uint32_t dataType) {
    return dataType == 6 || dataType == 7 || dataType == 12 || dataType == 13;
}

// Read an axis/cell value honouring both integer widths and IEEE floats.
inline double readTypedRomValue(const uint8_t *data, int dataLen, uint32_t offset,
                                int cellSize, ByteOrder bo, bool isSigned,
                                uint32_t dataType) {
    if (isFloatDataType(dataType)) {
        if (cellSize == 4) {
            const uint32_t bits = readRomValue(data, dataLen, offset, 4, bo);
            float f = 0.0f;
            std::memcpy(&f, &bits, sizeof(f));
            return double(f);
        }
        if (cellSize == 8) {
            if (!data || qint64(offset) + 8 > dataLen) return 0.0;
            quint64 bits = 0;
            if (bo == ByteOrder::BigEndian) {
                for (int i = 0; i < 8; ++i) bits = (bits << 8) | data[offset + i];
            } else {
                for (int i = 7; i >= 0; --i) bits = (bits << 8) | data[offset + i];
            }
            double d = 0.0;
            std::memcpy(&d, &bits, sizeof(d));
            return d;
        }
    }
    return readRomValueAsDouble(data, dataLen, offset, cellSize, bo, isSigned);
}

// Read all axis point values honouring WinOLS DataSrc (0..8).
// Returns raw (pre-scaling) values; empty when the axis has no ROM data.
//   0 none (generated index values), 1 ROM, 2 ROM running sum,
//   3 ROM running difference (seed 65536 / 256 for 1-byte), 4 user-defined,
//   5 ROM backwards, 6/7 value+index pairs (order swapped), 8 strings.
inline QVector<double> axisRawValues(const AxisInfo &ax, const QByteArray &data,
                                     ByteOrder projectByteOrder)
{
    if (ax.dataSrc == 4 && !ax.fixedValues.isEmpty())
        return ax.fixedValues;
    if (ax.ptsCount <= 0)
        return {};
    const int count = ax.ptsCount;
    if (!ax.hasPtsAddress || ax.ptsAddress == 0xFFFFFFFFu)
        return {};   // file offset 0 is a valid axis location
    const int elemSize = qMax(1, ax.ptsDataSize);
    const int stride = elemSize + qMax(0, ax.skipBytes);
    const ByteOrder bo = axisByteOrder(ax, projectByteOrder);
    const auto *bytes = reinterpret_cast<const uint8_t *>(data.constData());
    const int len = data.size();
    const qint64 base = qint64(ax.ptsAddress) + qMax(0, ax.dataHeader);
    auto readAt = [&](int index) -> double {
        const qint64 off = base + qint64(index) * stride;
        if (off < 0 || off + stride > len) return 0.0;
        return readTypedRomValue(bytes, len, uint32_t(off), elemSize, bo,
                                 ax.ptsSigned, ax.ptsDataType);
    };
    QVector<double> out(count);
    switch (ax.dataSrc) {
    case 0:
        for (int i = 0; i < count; ++i) out[i] = i;
        break;
    case 2: {
        double acc = 0.0;
        for (int i = 0; i < count; ++i) { acc += readAt(i); out[i] = acc; }
        break;
    }
    case 3: {
        double acc = (elemSize == 1) ? 256.0 : 65536.0;
        for (int i = 0; i < count; ++i) { acc -= readAt(i); out[i] = acc; }
        break;
    }
    case 5:
        for (int i = 0; i < count; ++i) out[i] = readAt(count - 1 - i);
        break;
    case 6:
    case 7: {
        out.fill(0.0);
        for (int i = 0; i < count; ++i) {
            const qint64 off = base + qint64(i) * 2 * stride;
            if (off < 0 || off + 2 * stride > len) continue;
            const double first = readTypedRomValue(bytes, len, uint32_t(off), elemSize,
                                                   bo, ax.ptsSigned, ax.ptsDataType);
            const double second = readTypedRomValue(bytes, len, uint32_t(off + stride),
                                                    elemSize, bo, ax.ptsSigned, ax.ptsDataType);
            const double value = (ax.dataSrc == 6) ? first : second;
            const double dest  = (ax.dataSrc == 6) ? second : first;
            const int idx = int(dest);
            if (idx >= 0 && idx < count) out[idx] = value;
        }
        break;
    }
    case 1:
    case 4:
    default:
        for (int i = 0; i < count; ++i) out[i] = readAt(i);
        break;
    }
    return out;
}

inline void writeRomValue(uint8_t *data, int dataLen, uint32_t offset, int cellSize, ByteOrder bo, uint32_t val) {
    if (!data || (int)(offset + cellSize) > dataLen) return;
    if (cellSize == 1) {
        data[offset] = val & 0xFF;
    } else if (cellSize == 2) {
        if (bo == ByteOrder::BigEndian) {
            data[offset] = (val >> 8) & 0xFF;
            data[offset + 1] = val & 0xFF;
        } else {
            data[offset] = val & 0xFF;
            data[offset + 1] = (val >> 8) & 0xFF;
        }
    } else if (cellSize == 4) {
        if (bo == ByteOrder::BigEndian) {
            data[offset]     = (val >> 24) & 0xFF;
            data[offset + 1] = (val >> 16) & 0xFF;
            data[offset + 2] = (val >> 8) & 0xFF;
            data[offset + 3] = val & 0xFF;
        } else {
            data[offset]     = val & 0xFF;
            data[offset + 1] = (val >> 8) & 0xFF;
            data[offset + 2] = (val >> 16) & 0xFF;
            data[offset + 3] = (val >> 24) & 0xFF;
        }
    }
}

// Heat color v2: modern perceptual gradient
// Deep navy → teal → emerald → amber → hot coral
// Softer and more readable than the classic fully-saturated OLS palette
inline QColor heatColor(double pct) {
    pct = qBound(0.0, pct, 1.0);

    // 6-stop gradient for smoother transitions
    struct Stop { double pos; int r, g, b; };
    static const Stop stops[] = {
        {0.00,  20,  50, 120},  // deep navy
        {0.20,  15, 120, 150},  // teal
        {0.40,  30, 170,  90},  // emerald
        {0.60, 140, 190,  40},  // lime-amber
        {0.80, 230, 150,  30},  // warm amber
        {1.00, 230,  60,  50},  // hot coral
    };
    static const int N = 6;

    // Find the two stops to interpolate between
    int i = 0;
    for (i = 0; i < N - 2; ++i)
        if (pct < stops[i + 1].pos) break;

    double t = (pct - stops[i].pos) / (stops[i + 1].pos - stops[i].pos);
    t = qBound(0.0, t, 1.0);

    int r = (int)(stops[i].r + t * (stops[i+1].r - stops[i].r));
    int g = (int)(stops[i].g + t * (stops[i+1].g - stops[i].g));
    int b = (int)(stops[i].b + t * (stops[i+1].b - stops[i].b));
    return QColor(r, g, b);
}
