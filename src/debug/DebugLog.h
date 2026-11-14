/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDir>
#include <QLoggingCategory>
#include <QStandardPaths>
#include <QString>
#include <QtGlobal>

// ── Debug artefact location ─────────────────────────────────────────────────
//
// Logs and screenshots must never land in the source tree: a literal "D:/..."
// path is relative on non-Windows and recreated a "D:" directory inside the
// working tree. RX14_DEBUG_DIR overrides the location; otherwise the generic
// data dir is used, which is app-name independent and therefore identical
// before and after QApplication is constructed.
inline QString debugArtifactDir()
{
    const QString override = qEnvironmentVariable("RX14_DEBUG_DIR");
    if (!override.isEmpty())
        return override;
    QString base = QStandardPaths::writableLocation(
        QStandardPaths::GenericDataLocation);
    if (base.isEmpty())
        base = QDir::tempPath();
    return base + QStringLiteral("/romHEX14/rx14-debug");
}

// ── Subsystem logging categories ─────────────────────────────────────────────
//
// Use these with `qCDebug(catX) << "msg"`, `qCInfo(catX) << ...`, etc.  Output
// is routed through main.cpp's qInstallMessageHandler into the file-backed
// Logger (see debugArtifactDir() for the log location).
//
// Filter at runtime via the QT_LOGGING_RULES env var, e.g.:
//     QT_LOGGING_RULES="rx14.*=true;rx14.hexsync.debug=false"
//
// Adding a new category? Declare it here and define it in DebugLog.cpp so the
// name string lives in exactly one place.

Q_DECLARE_LOGGING_CATEGORY(catHexSync)
Q_DECLARE_LOGGING_CATEGORY(catWaveSync)
Q_DECLARE_LOGGING_CATEGORY(catTree)
Q_DECLARE_LOGGING_CATEGORY(catMdi)
Q_DECLARE_LOGGING_CATEGORY(catDtc)
Q_DECLARE_LOGGING_CATEGORY(catRpc)
Q_DECLARE_LOGGING_CATEGORY(catOls)
Q_DECLARE_LOGGING_CATEGORY(catMap)
Q_DECLARE_LOGGING_CATEGORY(catFind)
