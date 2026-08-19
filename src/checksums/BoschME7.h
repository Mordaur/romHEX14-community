/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "Me7Correction.h"
#include <QByteArray>
#include <QString>

namespace Checksum {

class BoschME7 {
public:
    using Status = ME7::Status;

    static bool isSupported(const QByteArray& rom);
    static bool canHandle(const QByteArray& rom, const QString& ecuType = QString());
    static Status verify(const QByteArray& rom, QString& errorMsg);
    static Status correct(QByteArray& rom, QString& errorMsg);
};

} // namespace Checksum
