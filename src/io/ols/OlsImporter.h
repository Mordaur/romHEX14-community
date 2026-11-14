/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "OlsProjectImporter.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QString>

namespace ols {

class OlsImporter {
    Q_DECLARE_TR_FUNCTIONS(ols::OlsImporter)
public:
    // Routes a WinOLS file to KpImporter (.kp map pack) or OlsProjectImporter
    // (.ols project). Extension hint wins; otherwise content detection.
    static OlsImportResult importFromBytes(const QByteArray &fileData,
                                           const QString &pathHint = QString());
};

}
