/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "BoschME7.h"

namespace Checksum {

bool BoschME7::isSupported(const QByteArray& rom) {
    auto v = ME7::Me7DescriptorParser::detectVariant(rom);
    return (v != ME7::Me7Variant::Unknown);
}

bool BoschME7::canHandle(const QByteArray& rom, const QString& ecuType) {
    if (rom.size() < 0x80000) return false;
    if (!ecuType.isEmpty() && (ecuType.contains("ME7", Qt::CaseInsensitive) ||
                               ecuType.contains("MED7", Qt::CaseInsensitive) ||
                               ecuType.contains("MP7", Qt::CaseInsensitive))) {
        return true;
    }
    return isSupported(rom);
}

BoschME7::Status BoschME7::verify(const QByteArray& rom, QString& errorMsg) {
    return ME7::Me7CorrectionEngine::verify(rom, &errorMsg);
}

BoschME7::Status BoschME7::correct(QByteArray& rom, QString& errorMsg) {
    return ME7::Me7CorrectionEngine::correct(rom, &errorMsg);
}

} // namespace Checksum
