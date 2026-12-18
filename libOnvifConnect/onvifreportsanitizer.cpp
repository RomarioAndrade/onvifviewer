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
#include "onvifreportsanitizer.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>
#include <functional>

namespace {

// Replace every match of @p re in @p text with what @p replacement returns.
// Returning the match unchanged keeps it.
QString replaceMatches(const QString& text, const QRegularExpression& re,
                       const std::function<QString(const QRegularExpressionMatch&)>& replacement)
{
    QString out;
    out.reserve(text.size());
    qsizetype last = 0;
    auto it = re.globalMatch(text);
    while (it.hasNext()) {
        const auto match = it.next();
        out += QStringView(text).mid(last, match.capturedStart() - last);
        out += replacement(match);
        last = match.capturedEnd();
    }
    out += QStringView(text).mid(last);
    return out;
}

bool isKeptIpv4(const QRegularExpressionMatch& match)
{
    // Masks, "any" and loopback carry no personal information and help when
    // reading network configuration replies.
    const int first = match.captured(1).toInt();
    return first == 0 || first == 127 || first == 255;
}

} // namespace

void OnvifReportSanitizer::addSecret(const QString& value, const QString& placeholder,
                                     Match match, int minimumLength)
{
    const QString trimmed = value.trimmed();
    if (trimmed.size() < minimumLength) {
        return;
    }
    for (const auto& secret : std::as_const(m_secrets)) {
        if (secret.value == trimmed) {
            return;
        }
    }
    m_secrets.append({trimmed, placeholder, match});
    // Longest first, so a password that contains the username is replaced whole.
    std::stable_sort(m_secrets.begin(), m_secrets.end(), [](const Secret& a, const Secret& b) {
        return a.value.size() > b.value.size();
    });
}

QString OnvifReportSanitizer::placeholderFor(QHash<QString, QString>& map, const QString& prefix,
                                             const QString& value)
{
    const QString key = value.toLower();
    auto it = map.constFind(key);
    if (it != map.constEnd()) {
        return it.value();
    }
    const QString placeholder = QStringLiteral("[%1-%2]").arg(prefix).arg(map.size() + 1);
    map.insert(key, placeholder);
    return placeholder;
}

QString OnvifReportSanitizer::sanitize(const QString& input)
{
    QString text = input;

    // WS-Security headers carry the username and a password digest.
    static const QRegularExpression securityHeader(
        QStringLiteral("<([\\w.-]+:)?Security\\b[\\s\\S]*?</([\\w.-]+:)?Security\\s*>"));
    text.replace(securityHeader, QStringLiteral("<Security>[REMOVED]</Security>"));

    // Element values that identify the physical unit.
    static const QRegularExpression identifyingElement(
        QStringLiteral("<((?:[\\w.-]+:)?(?:SerialNumber|MACAddress|HwAddress))(\\s[^>]*)?>([^<]*)</\\1\\s*>"));
    text = replaceMatches(text, identifyingElement, [](const QRegularExpressionMatch& m) {
        return QStringLiteral("<%1%2>[REMOVED]</%1>").arg(m.captured(1), m.captured(2));
    });

    for (const auto& secret : std::as_const(m_secrets)) {
        if (secret.match == Match::Substring) {
            text.replace(secret.value, secret.placeholder);
        } else {
            const QRegularExpression word(
                QStringLiteral("(?<![\\w.-])%1(?![\\w-])").arg(QRegularExpression::escape(secret.value)));
            text.replace(word, secret.placeholder);
        }
    }

    // scheme://user:password@host
    static const QRegularExpression urlUserInfo(
        QStringLiteral("([a-zA-Z][a-zA-Z0-9+.-]*://)[^/@\\s\"'<>]+@"));
    text.replace(urlUserInfo, QStringLiteral("\\1[CREDENTIALS]@"));

    // XiongMai-style stream URLs: rtsp://host/user=admin&password=secret&...
    static const QRegularExpression queryCredential(
        QStringLiteral("\\b(user|username|usr|login|password|passwd|pwd|pass)=([^&;\"'<>\\s]*)"),
        QRegularExpression::CaseInsensitiveOption);
    text = replaceMatches(text, queryCredential, [](const QRegularExpressionMatch& m) {
        return m.captured(2).isEmpty() ? m.captured(0)
                                       : m.captured(1) + QStringLiteral("=[REMOVED]");
    });

    static const QRegularExpression uuid(
        QStringLiteral("\\b[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\\b"));
    text = replaceMatches(text, uuid, [this](const QRegularExpressionMatch& m) {
        return placeholderFor(m_uuid, QStringLiteral("UUID"), m.captured(0));
    });

    static const QRegularExpression mac(
        QStringLiteral("(?<![0-9A-Fa-f:-])(?:[0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:-])"));
    text = replaceMatches(text, mac, [this](const QRegularExpressionMatch& m) {
        // The same address may appear as 00:11:.. and 00-11-..
        return placeholderFor(m_mac, QStringLiteral("MAC"),
                              m.captured(0).replace(QLatin1Char('-'), QLatin1Char(':')));
    });

    // IPv6: only accept candidates with "::" or at least four colons, so clock
    // times ("10:20:30") and XML prefixes are left alone.
    static const QRegularExpression ipv6(
        QStringLiteral("(?<![0-9A-Za-z:.])(?:[0-9A-Fa-f]{0,4}:){2,7}[0-9A-Fa-f]{0,4}(?:%[0-9A-Za-z]+)?(?![0-9A-Za-z:])"));
    text = replaceMatches(text, ipv6, [this](const QRegularExpressionMatch& m) {
        const QString candidate = m.captured(0);
        const bool hasHex = candidate.contains(QRegularExpression(QStringLiteral("[0-9A-Fa-f]")));
        if (!hasHex || (!candidate.contains(QLatin1String("::")) && candidate.count(QLatin1Char(':')) < 4)) {
            return candidate;
        }
        if (candidate == QLatin1String("::1")) {
            return candidate;
        }
        return placeholderFor(m_ipv6, QStringLiteral("IPV6"), candidate);
    });

    // A letter before the address (as in firmware "V4.02.1.3") means it is
    // a version number, not an address.
    static const QRegularExpression ipv4(
        QStringLiteral("(?<![\\w.])(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3})(?![\\d]|\\.\\d)"));
    text = replaceMatches(text, ipv4, [this](const QRegularExpressionMatch& m) {
        for (int i = 1; i <= 4; ++i) {
            if (m.captured(i).toInt() > 255) {
                return m.captured(0);
            }
        }
        if (isKeptIpv4(m)) {
            return m.captured(0);
        }
        return placeholderFor(m_ipv4, QStringLiteral("IP"), m.captured(0));
    });

    return text;
}

QJsonValue OnvifReportSanitizer::sanitize(const QJsonValue& value)
{
    if (value.isString()) {
        return sanitize(value.toString());
    }
    if (value.isArray()) {
        QJsonArray out;
        for (const auto& item : value.toArray()) {
            out.append(sanitize(item));
        }
        return out;
    }
    if (value.isObject()) {
        QJsonObject out;
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            out.insert(it.key(), sanitize(it.value()));
        }
        return out;
    }
    return value;
}
