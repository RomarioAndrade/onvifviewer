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
#include "sdcardrecordingsmodel.h"

#include "onvifdevice.h"
#include <QLocale>
#include <algorithm>

namespace {
// Pieces shorter than this (the tail of a recording just past an hour) are
// not worth a card.
constexpr qint64 c_minChunkMs = 1000;
}

SdCardRecordingsModel::SdCardRecordingsModel(QObject* parent) : QAbstractListModel(parent)
{
}

int SdCardRecordingsModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_chunks.size());
}

QVariant SdCardRecordingsModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_chunks.size()) {
        return QVariant();
    }
    const Chunk& chunk = m_chunks.at(index.row());
    switch (role) {
    case RecordingTokenRole:
        return chunk.recordingToken;
    case SourceNameRole:
        return chunk.sourceName;
    case StartTimeRole:
        return chunk.start;
    case EndTimeRole:
        return chunk.end;
    case DurationMsRole:
        return chunk.start.msecsTo(chunk.end);
    case DayStartRole:
        return chunk.dayStart;
    case DayEndRole:
        return chunk.dayEnd;
    case InProgressRole:
        return chunk.inProgress;
    }
    return QVariant();
}

QHash<int, QByteArray> SdCardRecordingsModel::roleNames() const
{
    return {
        { RecordingTokenRole, "recordingToken" },
        { SourceNameRole, "sourceName" },
        { StartTimeRole, "startTime" },
        { EndTimeRole, "endTime" },
        { DurationMsRole, "durationMs" },
        { DayStartRole, "dayStart" },
        { DayEndRole, "dayEnd" },
        { InProgressRole, "inProgress" },
    };
}

QVariantMap SdCardRecordingsModel::get(int row) const
{
    QVariantMap map;
    if (row < 0 || row >= m_chunks.size()) {
        return map;
    }
    const QModelIndex idx = index(row);
    const auto roles = roleNames();
    for (auto it = roles.constBegin(); it != roles.constEnd(); ++it) {
        map.insert(QString::fromLatin1(it.value()), data(idx, it.key()));
    }
    return map;
}

OnvifDevice* SdCardRecordingsModel::device() const
{
    return m_device;
}

void SdCardRecordingsModel::setDevice(OnvifDevice* device)
{
    if (device == m_device) {
        return;
    }
    if (m_device) {
        m_device->disconnect(this);
    }
    m_device = device;
    m_dateChosen = false;
    beginResetModel();
    m_recordings.clear();
    m_chunks.clear();
    endResetModel();
    setErrorString(QString());
    emit recordingsChanged();
    emit countChanged();
    emit deviceChanged();
    if (m_device) {
        // Search as soon as the camera's services are up.
        connect(m_device, &OnvifDevice::supportsSdCardChanged, this, [this]() {
            if (m_device && m_device->supportsSdCard() && m_recordings.isEmpty() && !m_loading) {
                refresh();
            }
        });
        refresh();
    }
}

void SdCardRecordingsModel::setDate(const QDate& date)
{
    m_dateChosen = true;
    if (date == m_date) {
        return;
    }
    m_date = date;
    emit dateChanged();
    rebuild();
}

QDateTime SdCardRecordingsModel::earliest() const
{
    QDateTime result;
    for (const OnvifRecordingInfo& recording : m_recordings) {
        if (recording.earliest.isValid() && (!result.isValid() || recording.earliest < result)) {
            result = recording.earliest;
        }
    }
    return result.toLocalTime();
}

QDateTime SdCardRecordingsModel::latest() const
{
    QDateTime result;
    for (const OnvifRecordingInfo& recording : m_recordings) {
        if (recording.latest.isValid() && (!result.isValid() || recording.latest > result)) {
            result = recording.latest;
        }
    }
    return result.toLocalTime();
}

bool SdCardRecordingsModel::hasDataOn(const QDate& day) const
{
    return !chunksForDay(m_recordings, day, QTimeZone::systemTimeZone()).isEmpty();
}

QString SdCardRecordingsModel::dateText() const
{
    return m_date.isValid() ? QLocale().toString(m_date, QLocale::LongFormat) : QString();
}

QDate SdCardRecordingsModel::adjacentDay(int direction) const
{
    const QDateTime first = earliest();
    const QDateTime last = latest();
    if (!m_date.isValid() || !first.isValid() || !last.isValid() || direction == 0) {
        return QDate();
    }
    const int step = direction < 0 ? -1 : 1;
    for (QDate day = m_date.addDays(step); day >= first.date() && day <= last.date();
         day = day.addDays(step)) {
        if (hasDataOn(day)) {
            return day;
        }
    }
    return QDate();
}

void SdCardRecordingsModel::stepDay(int direction)
{
    const QDate day = adjacentDay(direction);
    if (day.isValid()) {
        setDate(day);
    }
}

void SdCardRecordingsModel::goToNewest()
{
    const QDateTime last = latest();
    if (last.isValid()) {
        setDate(last.date());
    }
}

void SdCardRecordingsModel::connectService()
{
    OnvifSearchService* service = m_device ? m_device->connection()->getSearchService() : nullptr;
    if (service == m_service) {
        return;
    }
    if (m_service) {
        m_service->disconnect(this);
    }
    m_service = service;
    if (m_service) {
        connect(m_service, &OnvifSearchService::recordingsFound,
                this, &SdCardRecordingsModel::onRecordingsFound);
        connect(m_service, &OnvifSearchService::searchFailed,
                this, &SdCardRecordingsModel::onSearchFailed);
    }
}

void SdCardRecordingsModel::refresh()
{
    connectService();
    if (!m_service || !m_device || !m_device->supportsSdCard()) {
        setLoading(false);
        return;
    }
    setErrorString(QString());
    setLoading(true);
    m_service->findRecordings();
}

void SdCardRecordingsModel::onRecordingsFound(const QList<OnvifRecordingInfo>& recordings)
{
    setLoading(false);
    m_recordings = recordings;
    if (!m_dateChosen) {
        const QDateTime newest = latest();
        const QDate day = newest.isValid() ? newest.date() : QDate::currentDate();
        if (day != m_date) {
            m_date = day;
            emit dateChanged();
        }
    }
    emit recordingsChanged();
    // The day navigation depends on the recordings too.
    emit dateChanged();
    rebuild();
}

void SdCardRecordingsModel::onSearchFailed(const QString& errorString)
{
    setLoading(false);
    setErrorString(errorString.isEmpty() ? QStringLiteral("unknown error") : errorString);
}

void SdCardRecordingsModel::setLoading(bool loading)
{
    if (m_loading != loading) {
        m_loading = loading;
        emit loadingChanged();
    }
}

void SdCardRecordingsModel::setErrorString(const QString& errorString)
{
    if (m_errorString != errorString) {
        m_errorString = errorString;
        emit errorStringChanged();
    }
}

void SdCardRecordingsModel::rebuild()
{
    beginResetModel();
    m_chunks = chunksForDay(m_recordings, m_date, QTimeZone::systemTimeZone());
    endResetModel();
    emit countChanged();
}

QList<SdCardRecordingsModel::Chunk> SdCardRecordingsModel::chunksForDay(
        const QList<OnvifRecordingInfo>& recordings, const QDate& day, const QTimeZone& zone)
{
    QList<Chunk> chunks;
    if (!day.isValid()) {
        return chunks;
    }
    const QDateTime dayStart(day, QTime(0, 0), zone);
    const QDateTime dayEnd(day.addDays(1), QTime(0, 0), zone);

    for (const OnvifRecordingInfo& recording : recordings) {
        if (!recording.earliest.isValid() || !recording.latest.isValid()) {
            continue;
        }
        const QDateTime from = qMax(recording.earliest, dayStart).toTimeZone(zone);
        const QDateTime to = qMin(recording.latest, dayEnd).toTimeZone(zone);
        if (from.msecsTo(to) < c_minChunkMs) {
            continue;
        }
        QDateTime hour(from.date(), QTime(from.time().hour(), 0), zone);
        while (hour < to) {
            const QDateTime next = hour.addSecs(3600);
            Chunk chunk;
            chunk.recordingToken = recording.token;
            chunk.sourceName = recording.sourceName;
            chunk.start = qMax(hour, from);
            chunk.end = qMin(next, to);
            chunk.dayStart = from;
            chunk.dayEnd = to;
            chunk.inProgress = recording.isRecording && chunk.end == recording.latest;
            if (chunk.start.msecsTo(chunk.end) >= c_minChunkMs) {
                chunks.append(chunk);
            }
            hour = next;
        }
    }
    std::sort(chunks.begin(), chunks.end(), [](const Chunk& a, const Chunk& b) {
        if (a.start != b.start) {
            return a.start > b.start;
        }
        return a.sourceName < b.sourceName;
    });
    return chunks;
}
