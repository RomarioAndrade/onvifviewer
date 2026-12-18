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
#ifndef SDCARDRECORDINGSMODEL_H
#define SDCARDRECORDINGSMODEL_H

#include "onvifsearchservice.h"
#include <QAbstractListModel>
#include <QDate>
#include <QDateTime>
#include <QPointer>
#include <QTimeZone>

class OnvifDevice;

// The recordings on a camera's SD card (ONVIF Profile G) for one day, as a
// list of clock hours, newest first. The camera only reports the span of
// each recording, not its gaps, so an hour may hold less video than it
// covers (or none, when the camera records on motion only).
class SdCardRecordingsModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(OnvifDevice* device READ device WRITE setDevice NOTIFY deviceChanged)
    // The day shown, in local time. Defaults to the newest day with data.
    Q_PROPERTY(QDate date READ date WRITE setDate NOTIFY dateChanged)
    // The day, written out for display.
    Q_PROPERTY(QString dateText READ dateText NOTIFY dateChanged)
    // Whether an earlier / later day holds recordings (see stepDay).
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY dateChanged)
    Q_PROPERTY(bool canGoForward READ canGoForward NOTIFY dateChanged)
    // Span of everything on the card (local time), for the day navigation.
    Q_PROPERTY(QDateTime earliest READ earliest NOTIFY recordingsChanged)
    Q_PROPERTY(QDateTime latest READ latest NOTIFY recordingsChanged)
    Q_PROPERTY(bool hasRecordings READ hasRecordings NOTIFY recordingsChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY errorStringChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        RecordingTokenRole = Qt::UserRole + 1,
        SourceNameRole,
        StartTimeRole,    // QDateTime, local
        EndTimeRole,      // QDateTime, local
        DurationMsRole,
        // Bounds of this recording on the same day, for the player's timeline.
        DayStartRole,
        DayEndRole,
        InProgressRole,   // the camera is still writing this hour
    };

    struct Chunk {
        QString recordingToken;
        QString sourceName;
        QDateTime start;
        QDateTime end;
        QDateTime dayStart;
        QDateTime dayEnd;
        bool inProgress = false;
    };

    explicit SdCardRecordingsModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    OnvifDevice* device() const;
    void setDevice(OnvifDevice* device);
    QDate date() const { return m_date; }
    void setDate(const QDate& date);
    QString dateText() const;
    bool canGoBack() const { return adjacentDay(-1).isValid(); }
    bool canGoForward() const { return adjacentDay(1).isValid(); }
    QDateTime earliest() const;
    QDateTime latest() const;
    bool hasRecordings() const { return !m_recordings.isEmpty(); }
    bool loading() const { return m_loading; }
    QString errorString() const { return m_errorString; }
    int count() const { return int(m_chunks.size()); }

    // Asks the camera for its recordings again.
    Q_INVOKABLE void refresh();
    // A row's roles as a map (keyed by role name), or an empty map.
    Q_INVOKABLE QVariantMap get(int row) const;
    // Whether the card holds anything on `day` (local).
    Q_INVOKABLE bool hasDataOn(const QDate& day) const;
    // Moves to the nearest earlier (direction < 0) or later day with
    // recordings; stays put when there is none.
    Q_INVOKABLE void stepDay(int direction);
    Q_INVOKABLE void goToNewest();

    // Exposed for tests: splits the recordings into the clock hours of `day`
    // in `zone`, newest first.
    static QList<Chunk> chunksForDay(const QList<OnvifRecordingInfo>& recordings, const QDate& day,
                                     const QTimeZone& zone);

signals:
    void deviceChanged();
    void dateChanged();
    void recordingsChanged();
    void loadingChanged();
    void errorStringChanged();
    void countChanged();

private:
    void connectService();
    void onRecordingsFound(const QList<OnvifRecordingInfo>& recordings);
    void onSearchFailed(const QString& errorString);
    void setLoading(bool loading);
    void setErrorString(const QString& errorString);
    void rebuild();
    QDate adjacentDay(int direction) const;

    QPointer<OnvifDevice> m_device;
    QPointer<OnvifSearchService> m_service;
    QDate m_date;
    bool m_dateChosen = false;
    QList<OnvifRecordingInfo> m_recordings;
    QList<Chunk> m_chunks;
    bool m_loading = false;
    QString m_errorString;
};

#endif // SDCARDRECORDINGSMODEL_H
