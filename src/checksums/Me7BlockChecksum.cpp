/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Me7BlockChecksum.h"

namespace Checksum::ME7 {

static inline uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t Me7BlockChecksum::calculateRangeWordSum(const QByteArray& rom, uint32_t start, uint32_t end) {
    const uint32_t sz = static_cast<uint32_t>(rom.size());
    if (start >= sz || start >= end) return 0;
    if (end > sz) end = sz;

    const uint8_t* data = reinterpret_cast<const uint8_t*>(rom.constData());
    uint32_t sum = 0;
    for (uint32_t offset = start; offset + 1 < end; offset += 2) {
        sum += readU16LE(data + offset);
    }
    return sum;
}

uint32_t Me7BlockChecksum::calculateMultipointSum(const QByteArray& rom, uint32_t start, uint32_t end) {
    const uint32_t sz = static_cast<uint32_t>(rom.size());
    if (end == 0 || end > sz) end = sz;

    const uint8_t* data = reinterpret_cast<const uint8_t*>(rom.constData());
    uint32_t acc = 0;

    // Scan every 8KB (0x2000) boundary
    for (uint32_t pos = start; pos < end; pos += 0x2000) {
        // Skip bootloader / calibration mirror region [0x10000..0x20000)
        if (pos >= 0x10000 && pos < 0x20000) {
            continue;
        }
        if (pos + 0x1FFE + 1 < sz) {
            uint16_t wStart = readU16LE(data + pos);
            uint16_t wEnd   = readU16LE(data + pos + 0x1FFE);
            acc += (wStart + wEnd);
        }
    }
    return acc;
}

uint32_t Me7BlockChecksum::calculateMainWordSum(const QByteArray& rom, uint32_t end) {
    const uint32_t sz = static_cast<uint32_t>(rom.size());
    if (end == 0 || end > sz) end = sz;

    // Range 1: [0x00000..0x0FBFF]
    uint32_t sum1 = calculateRangeWordSum(rom, 0, 0x0FC00);

    // Range 2: [0x20000..end - 0x20] (stop before stored checksums)
    uint32_t sum2 = 0;
    if (end > 0x20000) {
        uint32_t range2End = (end >= 0x20) ? (end - 0x20) : end;
        sum2 = calculateRangeWordSum(rom, 0x20000, range2End);
    }

    return sum1 + sum2;
}

} // namespace Checksum::ME7
