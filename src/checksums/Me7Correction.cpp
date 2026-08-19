/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Me7Correction.h"
#include "Me7BlockChecksum.h"

namespace Checksum::ME7 {

static inline uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
}

static inline void writeU32LE(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

Status Me7CorrectionEngine::verify(const QByteArray& rom, QString* details) {
    Me7Descriptor desc = Me7DescriptorParser::parse(rom);
    if (!desc.isValid) {
        if (details) *details = "Invalid Bosch ME7 binary format or unrecognized size";
        return Status::InvalidFormat;
    }

    const uint8_t* data = reinterpret_cast<const uint8_t*>(rom.constData());
    const uint32_t sz = static_cast<uint32_t>(rom.size());

    // 1. Check multipoint 8KB boundary sum
    uint32_t calcMulti = Me7BlockChecksum::calculateMultipointSum(rom, 0, sz);
    uint32_t storedMulti = readU32LE(data + desc.multipointTargetOffset);

    // 2. Check main program 16-bit word sum & bitwise complement
    uint32_t calcMain = Me7BlockChecksum::calculateMainWordSum(rom, sz);
    uint32_t storedMain = readU32LE(data + desc.mainChecksumOffset);
    uint32_t storedComp = readU32LE(data + desc.complementChecksumOffset);

    bool multiOk = (storedMulti == calcMulti);
    bool mainOk  = (storedMain == calcMain && storedComp == ~calcMain);

    if (multiOk && mainOk) {
        if (details) *details = "All Bosch ME7 block checksums and complement pairs valid";
        return Status::OK;
    }

    if (details) {
        *details = QString("ME7 Checksum mismatch: Multipoint (%1 vs %2), Main Sum (%3 vs %4)")
                       .arg(storedMulti, 8, 16, QChar('0'))
                       .arg(calcMulti, 8, 16, QChar('0'))
                       .arg(storedMain, 8, 16, QChar('0'))
                       .arg(calcMain, 8, 16, QChar('0'));
    }
    return Status::Mismatch;
}

Status Me7CorrectionEngine::correct(QByteArray& rom, QString* details) {
    Me7Descriptor desc = Me7DescriptorParser::parse(rom);
    if (!desc.isValid) {
        if (details) *details = "Invalid Bosch ME7 binary format";
        return Status::InvalidFormat;
    }

    uint8_t* data = reinterpret_cast<uint8_t*>(rom.data());
    const uint32_t sz = static_cast<uint32_t>(rom.size());
    int correctedCount = 0;

    // 1. Correct multipoint 8KB boundary sum
    uint32_t calcMulti = Me7BlockChecksum::calculateMultipointSum(rom, 0, sz);
    uint32_t oldMulti = readU32LE(data + desc.multipointTargetOffset);
    if (oldMulti != calcMulti) {
        writeU32LE(data + desc.multipointTargetOffset, calcMulti);
        correctedCount++;
    }

    // 2. Correct main program 16-bit word sum & bitwise complement
    uint32_t calcMain = Me7BlockChecksum::calculateMainWordSum(rom, sz);
    uint32_t oldMain = readU32LE(data + desc.mainChecksumOffset);
    uint32_t oldComp = readU32LE(data + desc.complementChecksumOffset);

    if (oldMain != calcMain || oldComp != ~calcMain) {
        writeU32LE(data + desc.mainChecksumOffset, calcMain);
        writeU32LE(data + desc.complementChecksumOffset, ~calcMain);
        correctedCount++;
    }

    if (details) {
        *details = QString("Successfully corrected %1 Bosch ME7 checksum structures").arg(correctedCount);
    }
    return Status::OK;
}

} // namespace Checksum::ME7
