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
#include "sdcardplayback.h"

#include "onvifdevice.h"
#include "onvifreplayproxy.h"
#include "onvifreplayservice.h"
#include <QCoreApplication>
#include <QTimer>

namespace {
// The player keeps its old connection until the new url is loaded; an old
// relay is closed only after this long.
constexpr int c_retireDelayMs = 10000;
}

SdCardReplayUriResolver::SdCardReplayUriResolver(QObject* parent) : QObject(parent)
{
}

void SdCardReplayUriResolver::resolve(OnvifDevice* device, const QString& recordingToken,
                                      QObject* context, Callback done)
{
    OnvifReplayService* service = device ? device->connection()->getReplayService() : nullptr;
    if (!service) {
        done(QUrl(), QStringLiteral("not-connected"));
        return;
    }
    const QUrl cached = m_cache.value(service).value(recordingToken);
    if (!cached.isEmpty()) {
        done(cached, QString());
        return;
    }
    connectService(service);
    QList<Pending>& waiting = m_pending[service][recordingToken];
    waiting.append({ QPointer<QObject>(context), std::move(done) });
    if (waiting.size() == 1) {
        service->requestReplayUri(recordingToken);
    }
}

void SdCardReplayUriResolver::connectService(OnvifReplayService* service)
{
    if (m_cache.contains(service) || m_pending.contains(service)) {
        return;
    }
    m_cache.insert(service, {});
    connect(service, &OnvifReplayService::replayUriAvailable, this,
            [this, service](const QString& token, const QUrl& uri) {
        m_cache[service].insert(token, uri);
        finish(service, token, uri, QString());
    });
    connect(service, &OnvifReplayService::replayUriFailed, this,
            [this, service](const QString& token, const QString& error) {
        finish(service, token, QUrl(), error.isEmpty() ? QStringLiteral("unknown error") : error);
    });
    connect(service, &QObject::destroyed, this, [this, service]() {
        m_cache.remove(service);
        const auto pending = m_pending.take(service);
        for (const auto& list : pending) {
            for (const Pending& waiting : list) {
                if (waiting.context) {
                    waiting.done(QUrl(), QStringLiteral("not-connected"));
                }
            }
        }
    });
}

void SdCardReplayUriResolver::finish(OnvifReplayService* service, const QString& token,
                                     const QUrl& uri, const QString& error)
{
    const QList<Pending> waiting = m_pending[service].take(token);
    for (const Pending& pending : waiting) {
        if (pending.context) {
            pending.done(uri, error);
        }
    }
}

SdCardReplayUriResolver* SdCardPlayback::resolver()
{
    static SdCardReplayUriResolver* instance = new SdCardReplayUriResolver(QCoreApplication::instance());
    return instance;
}

SdCardPlayback::SdCardPlayback(QObject* parent) : QObject(parent)
{
}

SdCardPlayback::~SdCardPlayback() = default;

OnvifDevice* SdCardPlayback::device() const
{
    return m_device;
}

void SdCardPlayback::setDevice(OnvifDevice* device)
{
    if (device != m_device) {
        m_device = device;
        emit deviceChanged();
    }
}

void SdCardPlayback::setRecordingToken(const QString& token)
{
    if (token != m_recordingToken) {
        m_recordingToken = token;
        emit recordingTokenChanged();
    }
}

void SdCardPlayback::play(const QDateTime& from)
{
    const int request = ++m_request;
    setErrorString(QString());
    if (!m_device || m_recordingToken.isEmpty()) {
        setErrorString(QStringLiteral("not-connected"));
        return;
    }
    setLoading(true);
    resolver()->resolve(m_device, m_recordingToken, this,
                        [this, request, from](const QUrl& uri, const QString& error) {
        if (request != m_request) {
            return;
        }
        setLoading(false);
        if (uri.isEmpty()) {
            setErrorString(error);
            return;
        }
        startProxy(uri, from);
    });
}

void SdCardPlayback::stop()
{
    ++m_request;
    setLoading(false);
    retireProxy();
    if (!m_url.isEmpty()) {
        m_url.clear();
        emit urlChanged();
    }
}

void SdCardPlayback::startProxy(const QUrl& replayUri, const QDateTime& from)
{
    retireProxy();
    m_proxy = new OnvifReplayProxy(this);
    // A retired relay is disconnected, so this is always the current one.
    connect(m_proxy, &OnvifReplayProxy::relayError, this, &SdCardPlayback::setErrorString);
    m_proxy->setStartTime(from.toUTC());
    const QUrl url = m_proxy->start(replayUri);
    if (url.isEmpty()) {
        setErrorString(QStringLiteral("Invalid replay address: %1").arg(replayUri.toDisplayString(QUrl::RemoveUserInfo)));
        return;
    }
    m_startTime = from.toLocalTime();
    m_url = url;
    emit urlChanged();
}

void SdCardPlayback::retireProxy()
{
    if (!m_proxy) {
        return;
    }
    OnvifReplayProxy* old = m_proxy;
    m_proxy = nullptr;
    old->disconnect(this);
    QTimer::singleShot(c_retireDelayMs, old, [old]() {
        old->stop();
        old->deleteLater();
    });
}

void SdCardPlayback::setLoading(bool loading)
{
    if (m_loading != loading) {
        m_loading = loading;
        emit loadingChanged();
    }
}

void SdCardPlayback::setErrorString(const QString& errorString)
{
    if (m_errorString != errorString) {
        m_errorString = errorString;
        emit errorStringChanged();
    }
}
