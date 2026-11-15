/*
 * This file is part of romHEX14.
 * Copyright (C) 2026 Cristian Tabuyo <contact@romhex14.com>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once
#include "romdata.h"
#include <QSet>
#include <QUuid>

// Stable map identity and WinOLS index-link maintenance for an ordered map
// list.  Kept header-only so importers that only carry QVector<MapInfo> can
// resolve links before a Project exists.

inline void assignStableMapUids(QVector<MapInfo> &maps)
{
    QSet<QString> seen;
    for (MapInfo &m : maps) {
        if (m.uid.isEmpty() || seen.contains(m.uid))
            m.uid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        seen.insert(m.uid);
    }
}

inline void refreshStableMapLinks(QVector<MapInfo> &maps)
{
    assignStableMapUids(maps);

    // Convert legacy WinOLS index operands to stable UIDs first.  This must
    // happen before indices are rebuilt, otherwise a shifted array would be
    // interpreted as a different target.
    for (MapInfo &m : maps) {
        if (!m.mapLinkUid.isEmpty()) continue;
        const int v = m.mapLink;
        if (v >= 0 && v < maps.size()) {
            m.mapLinkUid = maps[v].uid;
            m.mapLinkMultiply = false;
        } else if (v >= 100000000 && v < 100000000 + maps.size()) {
            m.mapLinkUid = maps[v - 100000000].uid;
            m.mapLinkMultiply = true;
        }
    }

    // Rebuild the WinOLS-compatible index from the stable UID.
    for (MapInfo &m : maps) {
        if (m.mapLinkUid.isEmpty()) continue;
        int index = -1;
        for (int i = 0; i < maps.size(); ++i) {
            if (maps[i].uid == m.mapLinkUid) {
                index = i;
                break;
            }
        }
        if (index < 0) {
            // The target was deleted: deactivate instead of leaving a stale
            // index that points at an unrelated map.
            m.mapLink = -1;
            m.mapLinkUid.clear();
            m.mapLinkMultiply = false;
        } else {
            m.mapLink = m.mapLinkMultiply ? 100000000 + index : index;
        }
    }
}
