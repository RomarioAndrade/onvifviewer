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
#ifndef ONVIFPROBE_H
#define ONVIFPROBE_H

#include "onvifconnect_export.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QUrl>
#include <QVariantMap>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

/**
 * Collects technical information about an ONVIF camera for a diagnostic
 * report, so support for cameras that don't follow the ONVIF specification
 * can be added later.
 *
 * The probe sends a fixed, read-only sequence of ONVIF requests (device
 * information, services, capabilities, media profiles, stream/snapshot URIs
 * and PTZ configuration), one at a time. It does not use KDSoap: requests are
 * built by hand and the raw replies are kept, so malformed XML that the normal
 * connection rejects still ends up in the report. Nothing is changed on the
 * camera and nothing is sent anywhere else: the caller decides what happens
 * with the report. Everything in the report passes through
 * OnvifReportSanitizer first.
 */
class ONVIFCONNECT_EXPORT OnvifProbe : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool running READ isRunning NOTIFY runningChanged)
    Q_PROPERTY(int completedSteps READ completedSteps NOTIFY progressChanged)
    Q_PROPERTY(QString currentStep READ currentStep NOTIFY progressChanged)
    Q_PROPERTY(QString report READ report NOTIFY reportChanged)
    Q_PROPERTY(QVariantMap summary READ summary NOTIFY reportChanged)
public:
    explicit OnvifProbe(QObject* parent = nullptr);
    ~OnvifProbe() override;

    bool isRunning() const;
    int completedSteps() const;
    QString currentStep() const;
    /** The sanitized report as indented JSON; empty until a probe finished. */
    QString report() const;
    /** Short sanitized overview for the UI: manufacturer, model,
     *  firmwareVersion, stepsSucceeded, stepsFailed, findings (list of maps
     *  with severity and message). */
    QVariantMap summary() const;

    /** Starts probing @p hostname ("host" or "host:port", as entered in the
     *  camera settings). A running probe is cancelled first. */
    Q_INVOKABLE void start(const QString& hostname, const QString& username,
                           const QString& password);
    Q_INVOKABLE void cancel();
    /** Writes report() to @p fileUrl. Returns the file's native path, or an
     *  empty string on failure. */
    Q_INVOKABLE QString saveReport(const QUrl& fileUrl) const;
    /** Suggested file name, e.g. "onvif-report-Acme-X100-20261216.json". */
    Q_INVOKABLE QString suggestedFileName() const;

signals:
    void runningChanged();
    void progressChanged();
    void reportChanged();
    void finished();

private:
    struct Step {
        QString name;
        QString service;       // "device", "media", "media2", "ptz"
        QString endpoint;
        QString operation;
        QString serviceNamespace;
        QString body;          // contents of the operation element
        bool authenticate = true;
        /** Called once the step is over, successful or not. @p xml is the
         *  reply (repaired if needed) when @p ok, so later steps can be
         *  planned from it. */
        std::function<void(bool ok, const QString& xml)> onDone;
    };

    void enqueue(Step step);
    void runNext();
    void sendStep(const Step& step, bool withWsSecurity);
    void finishStep(const Step& step, QNetworkReply* reply, qint64 elapsedMs, bool httpAuthChallenged);
    void finishProbe();

    void planAfterServices();
    void planMedia();
    void planMedia2();
    void planPtz();

    QString serviceEndpoint(const QString& service) const;
    QString wsSecurityHeader() const;
    /** Findings with the same id and message are merged; @p stepName is
     *  then added to the finding's "steps" list. */
    void addFinding(const QString& id, const QString& severity, const QString& message,
                    const QString& stepName = QString());
    QJsonObject environment() const;

    QNetworkAccessManager* m_nam = nullptr;
    QPointer<QNetworkReply> m_reply;
    QList<Step> m_queue;
    bool m_running = false;
    int m_completedSteps = 0;
    QString m_currentStep;
    quint64 m_generation = 0;

    QString m_hostname;
    QString m_username;
    QString m_password;
    QString m_deviceEndpoint;

    // Collected while probing (unsanitized, never exposed directly)
    QJsonArray m_steps;
    QJsonArray m_findings;
    QJsonObject m_camera;
    QJsonArray m_services;
    QHash<QString, QString> m_endpoints;  // service -> reachable endpoint
    QStringList m_mediaProfiles;
    QStringList m_media2Profiles;
    QString m_serialNumber;
    qint64 m_clockSkewSeconds = 0;
    bool m_clockKnown = false;
    bool m_usedHttpAuth = false;
    bool m_wsSecurityRejected = false;

    QString m_report;
    QVariantMap m_summary;
};

#endif // ONVIFPROBE_H
