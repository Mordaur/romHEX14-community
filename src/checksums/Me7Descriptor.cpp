/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Me7Descriptor.h"
#include <cstring>

namespace Checksum::ME7 {

static inline uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

static inline uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
}

Me7Variant Me7DescriptorParser::detectVariant(const QByteArray& rom) {
    const int sz = rom.size();
    if (sz < 0x80000) return Me7Variant::Unknown;

    const uint8_t* data = reinterpret_cast<const uint8_t*>(rom.constData());

    // 512KB ME7.5 / 29F400 check
    if (sz == 0x80000) {
        if (sz >= 0x823C + 4) {
            uint32_t marker = readU32LE(data + 0x8214);
            if (marker != 0 && marker != 0xFFFFFFFF) {
                return Me7Variant::ME7_512K;
            }
        }
        return Me7Variant::ME7_512K;
    }

    // 1024KB ME7.5 / 29F800 check
    if (sz == 0x100000) {
        // Check for Euro 4 dual tables (e.g. 0xB03DC or 0xBFB80)
        if (sz >= 0xB03DC + 4) {
            uint32_t val = readU32LE(data + 0xB03DC);
            if (val != 0 && val != 0xFFFFFFFF) {
                return Me7Variant::ME7_Euro4;
            }
        }
        return Me7Variant::ME7_1024K;
    }

    return Me7Variant::Unknown;
}

Me7Descriptor Me7DescriptorParser::parse(const QByteArray& rom) {
    Me7Descriptor desc;
    const int sz = rom.size();
    if (sz < 0x80000) {
        desc.isValid = false;
        return desc;
    }

    desc.variant = detectVariant(rom);
    if (desc.variant == Me7Variant::Unknown) {
        desc.isValid = false;
        return desc;
    }

    const uint8_t* data = reinterpret_cast<const uint8_t*>(rom.constData());

    // Multipoint 8KB sum target offset
    if (desc.variant == Me7Variant::ME7_512K) {
        desc.multipointTargetOffset = 0x823C;
    } else {
        desc.multipointTargetOffset = 0x803C;
    }

    // Main 16-bit word sum & bitwise NOT complement offsets
    desc.mainChecksumOffset = static_cast<uint32_t>(sz - 0x20);
    desc.complementChecksumOffset = static_cast<uint32_t>(sz - 0x1C);

    // Read descriptor table (typically at 0x300 or 0x10000/0x20000)
    uint32_t tableOffset = 0x300;
    if (sz >= 0x310) {
        uint32_t bstart = readU32LE(data + tableOffset);
        uint32_t bend   = readU32LE(data + tableOffset + 4);
        if (bstart < static_cast<uint32_t>(sz) && bend <= static_cast<uint32_t>(sz) && bstart < bend) {
            Me7BlockEntry entry;
            entry.startAddr = bstart;
            entry.endAddr = bend;
            desc.blocks.push_back(entry);
        }
    }

    desc.isValid = true;
    return desc;
}

} // namespace Checksum::ME7
