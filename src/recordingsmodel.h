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
#ifndef RECORDINGSMODEL_H
#define RECORDINGSMODEL_H

#include <QAbstractListModel>
#include <QDateTime>
#include <QFileSystemWatcher>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QUrl>

class QProcess;

// The recordings in the recording folder, newest first, for the gallery.
// Files are recognised by the recorder's naming scheme
// (<camera>_<yyyyMMdd-HHmmss>[_<NNN>].mkv); other .mkv files are listed too,
// dated by their modification time. A thumbnail (the first frame) and the
// duration are read with ffmpeg in the background and cached on disk, keyed
// by path, size and modification time.
class RecordingsModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString folder READ folder WRITE setFolder NOTIFY folderChanged)
    // Only this camera's recordings (an OnvifDevice::recordingBaseName());
    // empty lists every camera.
    Q_PROPERTY(QString cameraFilter READ cameraFilter WRITE setCameraFilter NOTIFY cameraFilterChanged)
    // Every camera name found in the folder, sorted, for the filter menu.
    Q_PROPERTY(QStringList cameras READ cameras NOTIFY camerasChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    // While true the folder is rescanned periodically, so a recording in
    // progress grows and new segments appear. Set it while the gallery shows.
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)

public:
    enum Roles {
        FilePathRole = Qt::UserRole + 1,
        FileUrlRole,
        FileNameRole,
        CameraRole,
        StartTimeRole,   // QDateTime: when this file's video begins
        PartRole,        // segment number from 0, -1 when not segmented
        SessionRole,     // camera + session stamp, shared by a session's segments
        DurationRole,    // milliseconds, -1 while unknown
        SizeTextRole,    // localized, e.g. "12.3 MB"
        ThumbnailRole,   // file URL of a JPEG, empty while unknown
        InProgressRole,  // still being written
    };

    explicit RecordingsModel(QObject* parent = nullptr);
    ~RecordingsModel() override;

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString folder() const { return m_folder; }
    void setFolder(const QString& folder);
    QString cameraFilter() const { return m_cameraFilter; }
    void setCameraFilter(const QString& camera);
    QStringList cameras() const { return m_cameras; }
    int count() const { return int(m_entries.size()); }
    bool active() const { return m_active; }
    void setActive(bool active);

    Q_INVOKABLE void refresh();
    // A row's roles as a map (keyed by role name), or an empty map.
    Q_INVOKABLE QVariantMap get(int row) const;
    // The row of a file, or -1.
    Q_INVOKABLE int indexOf(const QString& filePath) const;
    // Moves the file to the system trash (recoverable). False if it failed.
    Q_INVOKABLE bool moveToTrash(int row);

    // Exposed for tests: parses a recorder file name. Returns false for names
    // that do not follow the scheme.
    static bool parseFileName(const QString& fileName, QString* camera, QDateTime* start,
                              int* part);

signals:
    void folderChanged();
    void cameraFilterChanged();
    void camerasChanged();
    void countChanged();
    void activeChanged();

private:
    struct Entry {
        QString path;
        QString camera;
        QString session;
        QDateTime sessionStart; // from the file name; orders the list
        QDateTime start;        // of this segment
        int part = -1;
        qint64 size = 0;
        QDateTime modified;
        qint64 durationMs = -1;
        QString thumbnail; // local path
        bool inProgress = false;
    };

    QString cacheKey(const Entry& e) const;
    void loadCached(Entry& e) const;
    void queueProbe(const Entry& e);
    void startNextProbe();
    void probeFinished(QProcess* process, const QString& path, const QString& key,
                       const QString& thumbnail, bool cacheable);
    int rowOf(const QString& path) const;

    QString m_folder;
    QString m_cameraFilter;
    QStringList m_cameras;
    QList<Entry> m_entries;
    bool m_active = false;

    QFileSystemWatcher m_watcher;
    QTimer m_refreshDebounce;
    QTimer m_pollTimer;

    QString m_ffmpeg;
    QString m_cacheDir;
    QStringList m_probeQueue;           // paths waiting for ffmpeg
    QSet<QString> m_probing;            // paths queued or running
    int m_running = 0;
    // Thumbnails of files still being written: not cached on disk (the key
    // changes as they grow), kept for this session instead.
    QHash<QString, QString> m_liveThumbnails;
};

#endif // RECORDINGSMODEL_H
