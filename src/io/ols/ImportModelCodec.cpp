/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ImportModelCodec.h"

#include "KpArchiveReader.h"

namespace ols {

namespace {

// WinOLS compares the serializer's effective-stream version against each
// gate/feature constant directly (IsSerializationVersionAtLeast).  Every field
// below is emitted only when version >= gate, so the constants are the wire
// grammar and must not be approximated.
bool atLeast(uint32_t version, uint32_t gate)
{
    return version >= gate;
}

// FUN_7ff6e2339b9c: a fixed nested record reached through
// ReadWriteKpMetadataC0Element (+0x2c).  On the read path (mode 1) the trailing
// UInt32 +0x94 is present from version 0x39; mode 2 always has it.
bool readNested2c(KpArchiveReader &reader, const QString &path, uint32_t version)
{
    const int object = reader.beginVector(path);
    if (!reader.boolean(kp750Path(path, 0))
        || !reader.raw(kp750Path(path, 2), 0x28)
        || !reader.raw(kp750Path(path, 0x2a), 0x20)
        || !reader.raw(kp750Path(path, 0x4a), 0x28)
        || !reader.raw(kp750Path(path, 0x72), 0x20))
        return false;
    if (atLeast(version, 0x39) && !reader.uint32(kp750Path(path, 0x94)))
        return false;
    reader.endVector(object);
    return true;
}

// ReadWriteKpMetadata2f8: no version gates; a fixed string/enum/int sequence.
bool readMetadata2f8(KpArchiveReader &reader, const QString &path)
{
    const int object = reader.beginVector(path);
    if (!reader.string(kp750Path(path, 0x70))
        || !reader.uint32(kp750Path(path, 0), KpSchema750Field::Type::Enum32)
        || !reader.int32(kp750Path(path, 4))
        || !reader.int32(kp750Path(path, 0x14))
        || !reader.int32(kp750Path(path, 0x18)))
        return false;
    for (const uint32_t offset : {0x28u, 0x30u, 0x38u, 0x40u, 0x48u,
                                  0x50u, 0x58u, 0x60u, 0x68u, 0x70u, 0x78u}) {
        if (!reader.string(kp750Path(path, offset))) return false;
    }
    for (uint32_t offset = 0x90; offset <= 0xd0; offset += 4) {
        if (!reader.uint32(kp750Path(path, offset), KpSchema750Field::Type::Enum32))
            return false;
    }
    reader.endVector(object);
    return true;
}

// ReadWriteKpMetadataC0Element on the read path (serializer mode 1).  The field
// order follows the oracle's branch structure exactly: the v120 int32/uint32
// pair precedes the v104 enum, which precedes the v107 nested record and the
// v119 uint32/enum pair; the trailing string is v804.
bool readMetadataC0(KpArchiveReader &reader, const QString &path, uint32_t version)
{
    const int vector = reader.beginVector(path);
    int32_t count = 0;
    if (!reader.count(path + QStringLiteral(".count"), &count)) return false;
    for (int32_t i = 0; i < count; ++i) {
        const QString entry = path + QStringLiteral("[%1]").arg(i);
        const int object = reader.beginVector(entry);
        if (!reader.uint32(kp750Path(entry, 8), KpSchema750Field::Type::Enum32)
            || !reader.uint32(kp750Path(entry, 0xc), KpSchema750Field::Type::Enum32)
            || !reader.string(kp750Path(entry, 0x18)))
            return false;
        if (atLeast(version, 0x78)
            && (!reader.int32(kp750Path(entry, 0x28))
                || !reader.uint32(kp750Path(entry, 4))))
            return false;
        if (atLeast(version, 0x68)
            && !reader.uint32(kp750Path(entry, 0x10), KpSchema750Field::Type::Enum32))
            return false;
        if (atLeast(version, 0x6b)
            && !readNested2c(reader, kp750Path(entry, 0x2c), version))
            return false;
        if (atLeast(version, 0x77)
            && (!reader.uint32(kp750Path(entry, 0))
                || !reader.uint32(kp750Path(entry, 0x14), KpSchema750Field::Type::Enum32)))
            return false;
        if (atLeast(version, 0x324) && !reader.string(kp750Path(entry, 0x20)))
            return false;
        reader.endVector(object);
    }
    reader.endVector(vector);
    return true;
}

// ReadWriteKpMetadata110Element: int32, enum32, 0x40 raw bytes, then the v383
// trailing int32.
bool readMetadata110(KpArchiveReader &reader, const QString &path, uint32_t version)
{
    const int vector = reader.beginVector(path);
    int32_t count = 0;
    if (!reader.count(path + QStringLiteral(".count"), &count)) return false;
    for (int32_t i = 0; i < count; ++i) {
        const QString entry = path + QStringLiteral("[%1]").arg(i);
        const int object = reader.beginVector(entry);
        if (!reader.int32(kp750Path(entry, 0x48))
            || !reader.uint32(kp750Path(entry, 0), KpSchema750Field::Type::Enum32)
            || !reader.raw(kp750Path(entry, 4), 0x40))
            return false;
        if (atLeast(version, 0x17f) && !reader.int32(kp750Path(entry, 0x44)))
            return false;
        reader.endVector(object);
    }
    reader.endVector(vector);
    return true;
}

} // namespace

bool readImportModelMetadata(const QByteArray &data, qsizetype start,
                                  qsizetype limit, uint32_t version,
                                  KpSchema750Metadata *metadata,
                                  qsizetype *failedAt,
                                  QString *failedPath)
{
    if (!metadata || start < 0 || start >= limit || limit > data.size())
        return false;
    metadata->streamOffset = start;
    metadata->fields.clear();
    KpArchiveReader reader(data, start, limit, &metadata->fields, version);
    struct FailurePosition {
        KpArchiveReader &reader;
        qsizetype *out;
        QString *path;
        ~FailurePosition()
        {
            if (out) *out = reader.position();
            if (path) *path = reader.lastPath();
        }
    } failurePosition { reader, failedAt, failedPath };
    const QString model = QStringLiteral("importModel");

    const auto str = [&](uint32_t offset) {
        return reader.string(kp750Path(model, offset));
    };
    const auto u32 = [&](uint32_t offset) {
        return reader.uint32(kp750Path(model, offset));
    };
    const auto enum32 = [&](uint32_t offset) {
        return reader.uint32(kp750Path(model, offset), KpSchema750Field::Type::Enum32);
    };
    const auto i32 = [&](uint32_t offset) {
        return reader.int32(kp750Path(model, offset));
    };
    const auto boolean = [&](uint32_t offset) {
        return reader.boolean(kp750Path(model, offset));
    };
    const auto f64 = [&](uint32_t offset) {
        return reader.float64(kp750Path(model, offset));
    };

    // Pre-gate preamble: emitted for every schema.
    for (const uint32_t offset : {0x40u, 0x48u, 0x58u, 0x68u, 0x78u, 0x80u,
                                  0x88u, 0x98u, 0xb8u, 0x140u, 0x148u, 0x150u,
                                  0x158u, 0x160u, 0x18u, 0x28u}) {
        if (!str(offset)) return false;
    }
    if (!enum32(0x200) || !enum32(0x208)) return false;
    for (const uint32_t offset : {0x228u, 0x250u, 0x258u, 0x260u}) {
        if (!str(offset)) return false;
    }

    if (atLeast(version, 0x30) && (!str(0x30) || !str(0x70))) return false;
    if (atLeast(version, 0x34) && !str(0x170)) return false;
    if (atLeast(version, 0x38) && !str(0x178)) return false;
    if (atLeast(version, 6) && !readInt32Vector(reader, kp750Path(model, 0x2a8)))
        return false;
    if (atLeast(version, 0x3e) && !enum32(0x27c)) return false;
    if (atLeast(version, 0x3f) && !i32(0x234)) return false;
    if (atLeast(version, 0x40) && !str(0x3d0)) return false;
    if (atLeast(version, 0x4f) && !i32(0x180)) return false;
    if (atLeast(version, 0x17f) && (!str(0x138) || !str(0x240))) return false;
    if (atLeast(version, 0x55) && !readMetadata2f8(reader, kp750Path(model, 0x2f8)))
        return false;
    if (atLeast(version, 0x56) && !i32(0x268)) return false;
    if (atLeast(version, 0x57) && !str(0x270)) return false;
    if (atLeast(version, 0x5f) && (!boolean(0x190) || !boolean(0x191))) return false;
    if (atLeast(version, 0x6d) && !boolean(0x192)) return false;
    if (atLeast(version, 99) && !i32(0x198)) return false;
    if (atLeast(version, 0x81)
        && !reader.boolean(QStringLiteral("importModel.local+0x0")))
        return false;
    if (atLeast(version, 0x82)
        && !readStringVector(reader, kp750Path(model, 0x2d0)))
        return false;
    if (atLeast(version, 0x85) && (!str(0x38) || !str(0xb0))) return false;
    if (atLeast(version, 0x87) && (!enum32(0x280) || !enum32(0x284))) return false;
    if (atLeast(version, 0xfc)
        && (!f64(0x288) || !f64(0x290) || !f64(0x298) || !f64(0x2a0)))
        return false;
    if (atLeast(version, 0xfd) && !i32(0x1bc)) return false;
    if (atLeast(version, 0x100) && (!str(0x1c0) || !str(0x1c8))) return false;
    if (atLeast(version, 100) && (!str(0x218) || !str(0x220))) return false;
    if (atLeast(version, 0x7c)
        && (!boolean(0x194) || !enum32(0x1e0) || !u32(0x1e4) || !u32(0x1e8)
            || !u32(0x1ec) || !u32(0x1f0)))
        return false;
    if (atLeast(version, 0x7d) && !u32(0x1f4)) return false;
    if (atLeast(version, 0x84) && !u32(0x1f8)) return false;
    if (atLeast(version, 0x7f)
        && !readStringVector(reader, kp750Path(model, 0x3d8)))
        return false;
    if (atLeast(version, 0xf9) && !str(0x1a0)) return false;
    if (atLeast(version, 0xfa) && !str(0x168)) return false;
    if (atLeast(version, 0x120) && (!str(0xa0) || !str(0x1a8))) return false;
    if (atLeast(version, 0x67)
        && !readMetadataC0(reader, kp750Path(model, 0xc0), version))
        return false;
    if (atLeast(version, 0x132) && !str(0x20)) return false;
    if (atLeast(version, 0x143) && (!str(0x50) || !str(0x60) || !boolean(0x278)))
        return false;
    if (atLeast(version, 0x144) && !str(0x238)) return false;
    if (atLeast(version, 0x175)
        && !readMetadata110(reader, kp750Path(model, 0x110), version))
        return false;
    if (atLeast(version, 0x1b8) && (!enum32(4) || !str(0x90) || !i32(0x26c)))
        return false;
    if (atLeast(version, 0x1dc) && (!enum32(0x1d0) || !str(0xa8))) return false;
    if (atLeast(version, 0x1dd) && !str(0x1d8)) return false;
    if (atLeast(version, 0x254) && (!enum32(0x210) || !str(0x1b0))) return false;
    if (atLeast(version, 0x2ee) && (!str(0x10) || !str(8))) return false;

    if (!reader.good()) return false;
    metadata->streamEnd = reader.position();
    metadata->serialized = data.mid(int(start), int(metadata->streamEnd - start));
    return true;
}

}
