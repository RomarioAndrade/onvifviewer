/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#ifndef ONVIFREPORTSANITIZER_H
#define ONVIFREPORTSANITIZER_H

#include "onvifconnect_export.h"
#include <QHash>
#include <QJsonValue>
#include <QList>
#include <QPair>
#include <QString>

/**
 * Removes personal and secret data from a diagnostic report before the user
 * sees it, so that what they review is exactly what they would share.
 *
 * Replaced: registered secrets (password, username, serial number, camera
 * hostname), credentials embedded in URLs (user:pass@ and user=/password=
 * query parameters), WS-Security headers, IPv4/IPv6 addresses, MAC addresses
 * and UUIDs. Addresses and UUIDs get numbered placeholders ([IP-1], [IP-2],
 * ...) that stay consistent across the whole report, so a developer can still
 * see that e.g. the stream URL points to a different host than the camera.
 * Placeholders use square brackets ([IP-1], [PASSWORD]) rather than angle
 * brackets so the stored XML responses stay well-formed.
 */
class ONVIFCONNECT_EXPORT OnvifReportSanitizer
{
public:
    enum class Match {
        Substring,  ///< replace every occurrence (passwords, serial numbers)
        WholeWord,  ///< only replace when not part of a longer word (usernames)
    };

    /** Register a literal value to hide. Values shorter than @p minimumLength
     *  are ignored: replacing e.g. a one-letter password everywhere would
     *  destroy the report while URL/query redaction still hides it in context. */
    void addSecret(const QString& value, const QString& placeholder,
                   Match match = Match::Substring, int minimumLength = 3);

    QString sanitize(const QString& text);
    /** Recursively sanitizes every string (keys are left alone). */
    QJsonValue sanitize(const QJsonValue& value);

private:
    QString placeholderFor(QHash<QString, QString>& map, const QString& prefix,
                           const QString& value);

    struct Secret {
        QString value;
        QString placeholder;
        Match match;
    };
    QList<Secret> m_secrets;
    QHash<QString, QString> m_ipv4;
    QHash<QString, QString> m_ipv6;
    QHash<QString, QString> m_mac;
    QHash<QString, QString> m_uuid;
};

#endif // ONVIFREPORTSANITIZER_H
