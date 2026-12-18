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
#include "recordingsmodel.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <algorithm>

// A file written to within this long is taken to be still recording.
static constexpr qint64 kInProgressSecs = 10;
static constexpr int kPollMs = 5000;
static constexpr int kMaxConcurrentProbes = 2;

RecordingsModel::RecordingsModel(QObject* parent) :
    QAbstractListModel(parent)
{
    m_ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    m_cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                 + QStringLiteral("/recording-thumbnails");
    QDir().mkpath(m_cacheDir);

    m_refreshDebounce.setSingleShot(true);
    m_refreshDebounce.setInterval(300);
    connect(&m_refreshDebounce, &QTimer::timeout, this, &RecordingsModel::refresh);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged,
            &m_refreshDebounce, qOverload<>(&QTimer::start));
    m_pollTimer.setInterval(kPollMs);
    connect(&m_pollTimer, &QTimer::timeout, this, &RecordingsModel::refresh);
}

RecordingsModel::~RecordingsModel() = default;

int RecordingsModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_entries.size());
}

QVariant RecordingsModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size()) {
        return QVariant();
    }
    const Entry& e = m_entries.at(index.row());
    switch (role) {
    case FilePathRole: return e.path;
    case FileUrlRole: return QUrl::fromLocalFile(e.path);
    case FileNameRole: return QFileInfo(e.path).fileName();
    case CameraRole: return e.camera;
    case StartTimeRole: return e.start;
    case PartRole: return e.part;
    case SessionRole: return e.session;
    case DurationRole: return e.durationMs;
    case SizeTextRole: return QLocale().formattedDataSize(e.size);
    case ThumbnailRole:
        return e.thumbnail.isEmpty() ? QUrl() : QUrl::fromLocalFile(e.thumbnail);
    case InProgressRole: return e.inProgress;
    }
    return QVariant();
}

QHash<int, QByteArray> RecordingsModel::roleNames() const
{
    return {
        { FilePathRole, "filePath" },
        { FileUrlRole, "fileUrl" },
        { FileNameRole, "fileName" },
        { CameraRole, "camera" },
        { StartTimeRole, "startTime" },
        { PartRole, "part" },
        { SessionRole, "session" },
        { DurationRole, "durationMs" },
        { SizeTextRole, "sizeText" },
        { ThumbnailRole, "thumbnail" },
        { InProgressRole, "inProgress" },
    };
}

QVariantMap RecordingsModel::get(int row) const
{
    QVariantMap map;
    if (row < 0 || row >= m_entries.size()) {
        return map;
    }
    const QModelIndex idx = index(row);
    const auto names = roleNames();
    for (auto it = names.cbegin(); it != names.cend(); ++it) {
        map.insert(QString::fromLatin1(it.value()), data(idx, it.key()));
    }
    return map;
}

void RecordingsModel::setFolder(const QString& folder)
{
    if (folder == m_folder) {
        return;
    }
    if (!m_watcher.directories().isEmpty()) {
        m_watcher.removePaths(m_watcher.directories());
    }
    m_folder = folder;
    if (!m_folder.isEmpty() && QFileInfo::exists(m_folder)) {
        m_watcher.addPath(m_folder);
    }
    emit folderChanged();
    refresh();
}

void RecordingsModel::setCameraFilter(const QString& camera)
{
    if (camera == m_cameraFilter) {
        return;
    }
    m_cameraFilter = camera;
    emit cameraFilterChanged();
    refresh();
}

void RecordingsModel::setActive(bool active)
{
    if (active == m_active) {
        return;
    }
    m_active = active;
    if (m_active) {
        refresh();
        m_pollTimer.start();
    } else {
        m_pollTimer.stop();
    }
    emit activeChanged();
}

bool RecordingsModel::parseFileName(const QString& fileName, QString* camera, QDateTime* start,
                                    int* part)
{
    static const QRegularExpression re(
        QStringLiteral("^(.+)_(\\d{8}-\\d{6})(?:_(\\d{3,}))?\\.mkv$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(fileName);
    if (!m.hasMatch()) {
        return false;
    }
    const QDateTime t = QDateTime::fromString(m.captured(2), QStringLiteral("yyyyMMdd-HHmmss"));
    if (!t.isValid()) {
        return false;
    }
    *camera = m.captured(1);
    *start = t;
    *part = m.captured(3).isEmpty() ? -1 : m.captured(3).toInt();
    return true;
}

QString RecordingsModel::cacheKey(const Entry& e) const
{
    const QByteArray id = e.path.toUtf8() + '|' + QByteArray::number(e.size) + '|'
                          + QByteArray::number(e.modified.toMSecsSinceEpoch());
    return QString::fromLatin1(QCryptographicHash::hash(id, QCryptographicHash::Sha1).toHex());
}

void RecordingsModel::loadCached(Entry& e) const
{
    if (e.inProgress) {
        e.thumbnail = m_liveThumbnails.value(e.path);
        return;
    }
    const QString base = m_cacheDir + QLatin1Char('/') + cacheKey(e);
    if (QFileInfo::exists(base + QStringLiteral(".jpg"))) {
        e.thumbnail = base + QStringLiteral(".jpg");
    }
    if (e.thumbnail.isEmpty()) {
        // Just finished: show the picture taken while it was recording until
        // the final one is ready.
        e.thumbnail = m_liveThumbnails.value(e.path);
    }
    QFile duration(base + QStringLiteral(".txt"));
    if (duration.open(QIODevice::ReadOnly)) {
        bool ok = false;
        const qint64 ms = duration.readAll().trimmed().toLongLong(&ok);
        e.durationMs = ok ? ms : -1;
    }
}

int RecordingsModel::indexOf(const QString& filePath) const
{
    return rowOf(filePath);
}

int RecordingsModel::rowOf(const QString& path) const
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).path == path) {
            return i;
        }
    }
    return -1;
}

void RecordingsModel::refresh()
{
    QList<Entry> entries;
    QSet<QString> cameraSet;
    const QDateTime now = QDateTime::currentDateTime();
    if (!m_folder.isEmpty()) {
        if (m_watcher.directories().isEmpty() && QFileInfo::exists(m_folder)) {
            m_watcher.addPath(m_folder); // the folder was created since
        }
        const QFileInfoList files = QDir(m_folder).entryInfoList(
            { QStringLiteral("*.mkv"), QStringLiteral("*.MKV") }, QDir::Files);
        for (const QFileInfo& fi : files) {
            Entry e;
            e.path = fi.absoluteFilePath();
            e.size = fi.size();
            e.modified = fi.lastModified();
            if (!parseFileName(fi.fileName(), &e.camera, &e.sessionStart, &e.part)) {
                e.camera = fi.completeBaseName();
                e.sessionStart = e.modified;
            }
            e.start = e.sessionStart;
            cameraSet.insert(e.camera);
            if (!m_cameraFilter.isEmpty() && e.camera != m_cameraFilter) {
                continue;
            }
            e.session = e.camera + QLatin1Char('|') + e.sessionStart.toString(Qt::ISODate);
            e.inProgress = e.modified.secsTo(now) < kInProgressSecs;
            loadCached(e);
            entries.append(e);
        }
    }
    // A segment begins where the previous one of its session was closed.
    QHash<QString, QDateTime> segmentEnds; // session + part -> last write
    for (const Entry& e : std::as_const(entries)) {
        if (e.part >= 0) {
            segmentEnds.insert(e.session + QLatin1Char('#') + QString::number(e.part), e.modified);
        }
    }
    for (Entry& e : entries) {
        if (e.part > 0) {
            e.start = segmentEnds.value(e.session + QLatin1Char('#') + QString::number(e.part - 1),
                                        e.sessionStart);
        }
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.sessionStart != b.sessionStart) {
            return a.sessionStart > b.sessionStart;
        }
        if (a.part != b.part) {
            return a.part > b.part;
        }
        return a.path > b.path;
    });

    bool samePaths = entries.size() == m_entries.size();
    for (int i = 0; samePaths && i < entries.size(); ++i) {
        samePaths = entries.at(i).path == m_entries.at(i).path;
    }
    if (samePaths) {
        // Same files: update in place, so the view keeps its scroll position.
        m_entries = entries;
        if (!m_entries.isEmpty()) {
            emit dataChanged(index(0), index(int(m_entries.size()) - 1));
        }
    } else {
        const int oldCount = int(m_entries.size());
        beginResetModel();
        m_entries = entries;
        endResetModel();
        if (oldCount != m_entries.size()) {
            emit countChanged();
        }
    }

    QStringList cameras(cameraSet.cbegin(), cameraSet.cend());
    cameras.sort(Qt::CaseInsensitive);
    if (cameras != m_cameras) {
        m_cameras = cameras;
        emit camerasChanged();
    }

    for (const Entry& e : std::as_const(m_entries)) {
        if (e.thumbnail.isEmpty() || (!e.inProgress && e.durationMs < 0
                                      && !QFileInfo::exists(m_cacheDir + QLatin1Char('/')
                                                            + cacheKey(e) + QStringLiteral(".txt")))) {
            queueProbe(e);
        }
    }
}

void RecordingsModel::queueProbe(const Entry& e)
{
    if (m_ffmpeg.isEmpty() || m_probing.contains(e.path)) {
        return;
    }
    m_probing.insert(e.path);
    m_probeQueue.append(e.path);
    startNextProbe();
}

void RecordingsModel::startNextProbe()
{
    while (m_running < kMaxConcurrentProbes && !m_probeQueue.isEmpty()) {
        const QString path = m_probeQueue.takeFirst();
        const int row = rowOf(path);
        if (row < 0) {
            m_probing.remove(path); // gone or filtered out since
            continue;
        }
        const Entry& e = m_entries.at(row);
        // A finished file is cached under its key; a growing one only for
        // this session, under a name that does not change as it grows.
        const bool cacheable = !e.inProgress;
        const QString key = cacheable ? cacheKey(e)
            : QStringLiteral("live-") + QString::fromLatin1(
                  QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha1).toHex());
        const QString thumbnail = m_cacheDir + QLatin1Char('/') + key + QStringLiteral(".jpg");

        auto* process = new QProcess(this);
        process->setProcessChannelMode(QProcess::SeparateChannels);
        connect(process, &QProcess::finished, this,
                [this, process, path, key, thumbnail, cacheable]() {
            probeFinished(process, path, key, thumbnail, cacheable);
        });
        connect(process, &QProcess::errorOccurred, this,
                [this, process, path, key, thumbnail, cacheable](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                probeFinished(process, path, key, thumbnail, cacheable);
            }
        });
        ++m_running;
        // The first frame of a recording is a key frame: decoding it is
        // cheap, and ffmpeg prints the container duration on the way.
        process->start(m_ffmpeg, {
            QStringLiteral("-hide_banner"), QStringLiteral("-nostdin"), QStringLiteral("-y"),
            QStringLiteral("-i"), path,
            QStringLiteral("-map"), QStringLiteral("0:v:0"),
            QStringLiteral("-frames:v"), QStringLiteral("1"),
            QStringLiteral("-vf"), QStringLiteral("scale=320:-2"),
            QStringLiteral("-q:v"), QStringLiteral("5"),
            thumbnail });
    }
}

void RecordingsModel::probeFinished(QProcess* process, const QString& path, const QString& key,
                                    const QString& thumbnail, bool cacheable)
{
    const QString log = QString::fromUtf8(process->readAllStandardError());
    process->deleteLater();
    --m_running;
    m_probing.remove(path);

    static const QRegularExpression durationRe(
        QStringLiteral("Duration: (\\d+):(\\d{2}):(\\d{2}(?:\\.\\d+)?)"));
    const QRegularExpressionMatch m = durationRe.match(log);
    qint64 durationMs = -1;
    if (m.hasMatch()) {
        durationMs = (m.captured(1).toLongLong() * 3600 + m.captured(2).toLongLong() * 60) * 1000
                     + qint64(m.captured(3).toDouble() * 1000);
    }
    const bool haveThumbnail = QFileInfo::exists(thumbnail);
    if (cacheable) {
        // Remember the duration even when unknown, so a file ffmpeg cannot
        // read is not probed again on every refresh.
        QFile f(m_cacheDir + QLatin1Char('/') + key + QStringLiteral(".txt"));
        if (f.open(QIODevice::WriteOnly)) {
            f.write(QByteArray::number(durationMs));
        }
    } else if (haveThumbnail) {
        m_liveThumbnails.insert(path, thumbnail);
    }

    const int row = rowOf(path);
    if (row >= 0) {
        Entry& e = m_entries[row];
        if (haveThumbnail) {
            e.thumbnail = thumbnail;
        }
        if (cacheable) {
            e.durationMs = durationMs;
        }
        emit dataChanged(index(row), index(row));
    }
    startNextProbe();
}

bool RecordingsModel::moveToTrash(int row)
{
    if (row < 0 || row >= m_entries.size()) {
        return false;
    }
    const Entry e = m_entries.at(row);
    if (!QFile::moveToTrash(e.path)) {
        return false;
    }
    const QString base = m_cacheDir + QLatin1Char('/') + cacheKey(e);
    QFile::remove(base + QStringLiteral(".jpg"));
    QFile::remove(base + QStringLiteral(".txt"));
    m_liveThumbnails.remove(e.path);
    beginRemoveRows(QModelIndex(), row, row);
    m_entries.removeAt(row);
    endRemoveRows();
    emit countChanged();
    return true;
}
