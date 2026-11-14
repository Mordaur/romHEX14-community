/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */


#include "OlsImporter.h"
#include "KpImporter.h"
#include "OlsRomExtractor.h"

namespace ols {

namespace {

// The ROM-segment descriptor stores SENTINEL_A (0xFADECAFE) at desc[5] and
// SENTINEL_B (0xCAFEAFFE) at desc[6] as adjacent little-endian uint32s
// (see OlsRomExtractor.cpp). Their exact on-disk byte forms are
// FE CA DE FA FE AF FE CA. An .ols project contains this pair somewhere;
// a .kp map pack does not.
bool hasRomSegmentSentinels(const QByteArray &fileData)
{
    static const QByteArray sentinelPair =
        QByteArray::fromHex("FECADEFAFEAFFECA");
    return fileData.indexOf(sentinelPair) >= 0;
}

// A .kp map pack is a WinOLS file *without* ROM segments; an .ols project
// carries them. Modern projects use the sentinel pair above, older ones store
// the ROM through an M1-anchored per-Version directory. OlsRomExtractor
// recognises both forms, so a non-error extraction with a non-empty assembled
// ROM is a positive-Ols signal. (Empirically 0 of 545 corpus .kp files extract
// a ROM, so this never misroutes a map pack.)
bool hasRomSegments(const QByteArray &fileData)
{
    if (hasRomSegmentSentinels(fileData))
        return true;

    const QVector<OlsRomResult> roms = OlsRomExtractor::extractAll(fileData);
    return !roms.isEmpty() && roms.first().error.isEmpty()
        && !roms.first().assembledRom.isEmpty();
}

// KP branch: wrap the map pack into the uniform OlsImportResult shape so the
// dispatcher always returns the same type. There is no ROM payload in a .kp
// pack, so romData stays empty and the maps live on a single "Default"
// version.
OlsImportResult importKpPack(const QByteArray &fileData)
{
    const KpImportResult kp = KpImporter::importFromBytes(fileData, 0, 0);

    OlsImportResult result;
    result.error = kp.error;
    result.warnings = kp.warnings;

    OlsVersion version;
    version.name = QStringLiteral("Default");
    version.maps = kp.maps;
    result.versions.append(std::move(version));

    return result;
}

// OLS branch: return the project importer's result verbatim.
OlsImportResult importOlsProject(const QByteArray &fileData)
{
    return OlsProjectImporter::importFromBytes(fileData);
}

} // namespace

OlsImportResult OlsImporter::importFromBytes(const QByteArray &fileData,
                                             const QString &pathHint)
{
    const QString lower = pathHint.toLower();

    bool preferKp;
    if (lower.endsWith(QLatin1String(".kp")))
        preferKp = true;
    else if (lower.endsWith(QLatin1String(".ols")))
        preferKp = false;
    else
        preferKp = !hasRomSegments(fileData);

    OlsImportResult result =
        preferKp ? importKpPack(fileData) : importOlsProject(fileData);

    if (result.error.isEmpty())
        return result;

    // The chosen format failed: try the other importer once before giving up.
    OlsImportResult fallback =
        preferKp ? importOlsProject(fileData) : importKpPack(fileData);
    if (fallback.error.isEmpty())
        return fallback;

    return result;
}

}
