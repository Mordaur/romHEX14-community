/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <cstdint>
#include <vector>
#include <QByteArray>

namespace Checksum::ME7 {

enum class Me7Variant : uint16_t {
    Unknown      = 0,
    ME7_512K     = 0xAA, // Early ME7.5 / ME7.1 (512 KB)
    ME7_1024K    = 0xBA, // Standard ME7.5 (1024 KB)
    ME7_DualBank = 0xCA, // Dual-Bank / Multi-variant
    ME7_Modular  = 0xCB, // Modular calibration / bootloader
    ME7_Euro4    = 0x42  // Euro 4 Extended ME7.5 / ME7.1.1
};

struct Me7BlockEntry {
    uint32_t startAddr{0};
    uint32_t endAddr{0};
    uint32_t storedChecksum{0};
    uint32_t calculatedChecksum{0};
    bool valid{false};
};

struct Me7Descriptor {
    Me7Variant variant{Me7Variant::Unknown};
    uint32_t multipointTargetOffset{0};
    uint32_t mainChecksumOffset{0};
    uint32_t complementChecksumOffset{0};
    std::vector<Me7BlockEntry> blocks;
    bool isValid{false};
};

class Me7DescriptorParser {
public:
    static Me7Descriptor parse(const QByteArray& rom);
    static Me7Variant detectVariant(const QByteArray& rom);
};

} // namespace Checksum::ME7
