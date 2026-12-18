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
#ifndef SDCARDDOWNLOADER_H
#define SDCARDDOWNLOADER_H

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QUrl>

class OnvifDevice;
class OnvifReplayProxy;
class QProcess;

// Copies pieces of the recordings on a camera's SD card into the recording
// folder, one at a time, with ffmpeg reading the replay stream through an
// OnvifReplayProxy (stream copy, no re-encode). The camera is asked to send
// faster than real time; many do, others take as long as the piece lasts.
// Files follow the recorder's naming scheme, so they show up in the gallery.
class SdCardDownloader : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    // Of the current download, 0 to 1.
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    // What is being downloaded: camera name and time span, for display.
    Q_PROPERTY(QString currentLabel READ currentLabel NOTIFY stateChanged)
    // Downloads waiting behind the current one.
    Q_PROPERTY(int queued READ queued NOTIFY stateChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(QString lastFile READ lastFile NOTIFY lastFileChanged)

public:
    explicit SdCardDownloader(QObject* parent = nullptr);
    ~SdCardDownloader() override;

    bool busy() const { return m_busy; }
    double progress() const { return m_progress; }
    QString currentLabel() const;
    int queued() const { return int(m_queue.size()); }
    QString lastError() const { return m_lastError; }
    QString lastFile() const { return m_lastFile; }

    // Queues [start, end) of `recordingToken` for download into `folder`.
    Q_INVOKABLE void download(OnvifDevice* device, const QString& recordingToken,
                              const QDateTime& start, const QDateTime& end, const QString& folder);
    // Whether that piece is being downloaded or waits for it.
    Q_INVOKABLE bool isQueued(OnvifDevice* device, const QString& recordingToken,
                              const QDateTime& start) const;
    // Stops the current download (its file is removed) and drops the queue.
    Q_INVOKABLE void cancelAll();

    // The file a piece is saved to. Exposed for tests.
    static QString targetFile(const QString& folder, const QString& baseName, const QDateTime& start);

signals:
    void stateChanged();
    void progressChanged();
    void lastErrorChanged();
    void lastFileChanged();
    void downloadFinished(const QString& filePath);

private:
    struct Job {
        QPointer<OnvifDevice> device;
        QString recordingToken;
        QDateTime start;
        QDateTime end;
        QString folder;
        QString label;
    };

    void startNext();
    void startFfmpeg(const QUrl& replayUri);
    void finishCurrent(const QString& error);
    void setProgress(double progress);
    void setLastError(const QString& error);

    QList<Job> m_queue;
    Job m_job;
    bool m_busy = false;
    // Tells a late replay URI for an earlier job from one for this job.
    int m_jobId = 0;
    OnvifReplayProxy* m_proxy = nullptr;
    QProcess* m_process = nullptr;
    QString m_outputFile;
    double m_progress = 0;
    bool m_cancelled = false;
    QString m_lastError;
    QString m_lastFile;
};

#endif // SDCARDDOWNLOADER_H
