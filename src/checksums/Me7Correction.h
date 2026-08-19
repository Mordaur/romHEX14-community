/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "Me7Descriptor.h"
#include <QByteArray>
#include <QString>

namespace Checksum::ME7 {

enum class Status {
    OK = 0,
    Mismatch = 1,
    InvalidFormat = 2,
    Error = -1
};

class Me7CorrectionEngine {
public:
    static Status verify(const QByteArray& rom, QString* details = nullptr);
    static Status correct(QByteArray& rom, QString* details = nullptr);
};

} // namespace Checksum::ME7
