/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "Me7Descriptor.h"
#include <cstdint>
#include <QByteArray>

namespace Checksum::ME7 {

class Me7BlockChecksum {
public:
    /// Calculate 8KB multipoint boundary sum over ROM (skipping [0x10000..0x20000])
    static uint32_t calculateMultipointSum(const QByteArray& rom, uint32_t start = 0, uint32_t end = 0);

    /// Calculate 16-bit word sum over [0x0..0xFBFF] + [0x20000..end]
    static uint32_t calculateMainWordSum(const QByteArray& rom, uint32_t end = 0);

    /// Calculate 16-bit word sum over an arbitrary range [start..end)
    static uint32_t calculateRangeWordSum(const QByteArray& rom, uint32_t start, uint32_t end);
};

} // namespace Checksum::ME7
