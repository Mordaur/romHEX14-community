/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "KpArchiveReader.h"

#include <QByteArray>
#include <QString>
#include <QVector>
#include <cstdint>

namespace ols {

// The import-model metadata stream is serialized before the root version
// records and the embedded ZIP. The stream has no field tags: its exact
// grammar is the version-gated WinOLS routine, so fields are identified by
// their native member offset path rather than guessed display names.
struct KpSchema750Metadata {
    qsizetype streamOffset = -1;
    qsizetype streamEnd = -1;
    QByteArray serialized;
    QVector<KpSchema750Field> fields;
};

// `version` is the WinOLS effective-stream version (the file schema). The
// import-model metadata grammar is fully version-gated; passing the wrong
// version over- or under-consumes and leaves the positional walk off the
// 0x42007899 / 0x11883377 sentinels.
bool readImportModelMetadata(const QByteArray &data, qsizetype start,
                             qsizetype limit, uint32_t version,
                             KpSchema750Metadata *metadata,
                             qsizetype *failedAt = nullptr,
                             QString *failedPath = nullptr);

}
