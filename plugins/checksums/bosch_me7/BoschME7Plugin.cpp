/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "BoschME7Plugin.h"
#include "checksums/BoschME7.h"

bool BoschME7Plugin::canHandle(const QByteArray& rom, const QString& ecuType) const {
    return Checksum::BoschME7::canHandle(rom, ecuType);
}

int BoschME7Plugin::verify(const QByteArray& rom, QString& errorMsg) {
    auto status = Checksum::BoschME7::verify(rom, errorMsg);
    return static_cast<int>(status);
}

int BoschME7Plugin::correct(QByteArray& rom, QString& errorMsg) {
    auto status = Checksum::BoschME7::correct(rom, errorMsg);
    return static_cast<int>(status);
}
