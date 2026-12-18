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
#include "sdcarddownloader.h"

#include "onvifdevice.h"
#include "onvifrecorder.h"
#include "onvifreplayproxy.h"
#include "sdcardplayback.h"
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

namespace {
// ffmpeg gives up on a camera that sends nothing for this long (µs). A
// recording with a gap at its end stops sending before the requested length.
const QString c_socketTimeoutUs = QStringLiteral("15000000");
// A file smaller than this holds no video: drop it when ffmpeg failed.
constexpr qint64 c_minUsefulBytes = 4096;
}

SdCardDownloader::SdCardDownloader(QObject* parent) : QObject(parent)
{
}

SdCardDownloader::~SdCardDownloader()
{
    if (m_process) {
        m_process->disconnect(this);
        if (m_process->state() != QProcess::NotRunning) {
            m_process->kill();
            m_process->waitForFinished(1000);
        }
    }
}

QString SdCardDownloader::currentLabel() const
{
    return m_busy ? m_job.label : QString();
}

QString SdCardDownloader::targetFile(const QString& folder, const QString& baseName, const QDateTime& start)
{
    QString dirPath = folder;
    if (dirPath.isEmpty()) {
        dirPath = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    }
    const QString stamp = start.toLocalTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    return QDir(dirPath).absoluteFilePath(
        QStringLiteral("%1_%2.mkv").arg(OnvifRecorder::fileBaseName(baseName), stamp));
}

void SdCardDownloader::download(OnvifDevice* device, const QString& recordingToken,
                                const QDateTime& start, const QDateTime& end, const QString& folder)
{
    if (!device || recordingToken.isEmpty() || !start.isValid() || !end.isValid() || end <= start) {
        return;
    }
    if (isQueued(device, recordingToken, start)) {
        return;
    }
    Job job;
    job.device = device;
    job.recordingToken = recordingToken;
    job.start = start;
    job.end = end;
    job.folder = folder;
    const QString name = device->deviceName().isEmpty() ? device->hostName() : device->deviceName();
    const QLocale locale;
    job.label = QStringLiteral("%1 · %2 – %3").arg(
        name,
        locale.toString(start.toLocalTime(), QLocale::ShortFormat),
        locale.toString(end.toLocalTime().time(), QLocale::ShortFormat));
    m_queue.append(job);
    emit stateChanged();
    if (!m_busy) {
        startNext();
    }
}

bool SdCardDownloader::isQueued(OnvifDevice* device, const QString& recordingToken,
                                const QDateTime& start) const
{
    auto matches = [&](const Job& job) {
        return job.device == device && job.recordingToken == recordingToken && job.start == start;
    };
    if (m_busy && matches(m_job)) {
        return true;
    }
    return std::any_of(m_queue.cbegin(), m_queue.cend(), matches);
}

void SdCardDownloader::cancelAll()
{
    const bool hadQueue = !m_queue.isEmpty();
    m_queue.clear();
    if (m_busy) {
        m_cancelled = true;
        if (m_process && m_process->state() != QProcess::NotRunning) {
            m_process->kill();
        } else {
            finishCurrent(QString());
        }
    } else if (hadQueue) {
        emit stateChanged();
    }
}

void SdCardDownloader::startNext()
{
    while (!m_queue.isEmpty()) {
        m_job = m_queue.takeFirst();
        if (!m_job.device) {
            continue; // the camera was removed meanwhile
        }
        m_busy = true;
        m_cancelled = false;
        const int jobId = ++m_jobId;
        setProgress(0);
        emit stateChanged();

        const QString name = m_job.device->deviceName().isEmpty() ? m_job.device->hostName()
                                                                 : m_job.device->deviceName();
        m_outputFile = targetFile(m_job.folder, name, m_job.start);
        if (QFileInfo::exists(m_outputFile)) {
            // Downloaded before (or recorded live at that very second).
            m_lastFile = m_outputFile;
            emit lastFileChanged();
            m_outputFile.clear();
            finishCurrent(QString());
            return;
        }
        SdCardPlayback::resolver()->resolve(m_job.device, m_job.recordingToken, this,
                                            [this, jobId](const QUrl& uri, const QString& error) {
            if (!m_busy || jobId != m_jobId) {
                return;
            }
            if (m_cancelled) {
                finishCurrent(QString());
            } else if (uri.isEmpty()) {
                finishCurrent(error);
            } else {
                startFfmpeg(uri);
            }
        });
        return;
    }
}

void SdCardDownloader::startFfmpeg(const QUrl& replayUri)
{
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
        finishCurrent(tr("ffmpeg was not found. Install it to download recordings."));
        return;
    }
    const QDir dir = QFileInfo(m_outputFile).absoluteDir();
    if (!dir.exists() && !QDir().mkpath(dir.absolutePath())) {
        finishCurrent(tr("Cannot create the recording folder: %1").arg(dir.absolutePath()));
        return;
    }

    m_proxy = new OnvifReplayProxy(this);
    m_proxy->setStartTime(m_job.start.toUTC());
    m_proxy->setEndTime(m_job.end.toUTC());
    m_proxy->setFastTransfer(true);
    const QUrl local = m_proxy->start(replayUri);
    if (local.isEmpty()) {
        finishCurrent(tr("The camera gave an invalid playback address."));
        return;
    }

    const double seconds = static_cast<double>(m_job.start.msecsTo(m_job.end)) / 1000.0;
    const QStringList args {
        QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"), QStringLiteral("error"),
        QStringLiteral("-nostats"), QStringLiteral("-progress"), QStringLiteral("pipe:1"),
        QStringLiteral("-rtsp_transport"), QStringLiteral("tcp"),
        QStringLiteral("-timeout"), c_socketTimeoutUs,
        QStringLiteral("-i"), local.toString(QUrl::FullyEncoded),
        QStringLiteral("-c"), QStringLiteral("copy"),
        QStringLiteral("-t"), QString::number(seconds, 'f', 3),
        QStringLiteral("-f"), QStringLiteral("matroska"),
        QStringLiteral("-y"), m_outputFile,
    };

    m_process = new QProcess(this);
    connect(m_process, &QProcess::readyReadStandardOutput, this, [this, seconds]() {
        while (m_process->canReadLine()) {
            const QByteArray line = m_process->readLine().trimmed();
            // out_time_us (and, despite its name, out_time_ms) is in µs.
            if (line.startsWith("out_time_us=") || line.startsWith("out_time_ms=")) {
                const qint64 us = line.mid(line.indexOf('=') + 1).toLongLong();
                if (seconds > 0 && us > 0) {
                    setProgress(qBound(0.0, static_cast<double>(us) / 1e6 / seconds, 1.0));
                }
            }
        }
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finishCurrent(tr("ffmpeg failed to start."));
        }
    });
    connect(m_process, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        const QString details = QString::fromUtf8(m_process->readAllStandardError()).trimmed();
        const bool ok = status == QProcess::NormalExit && exitCode == 0;
        const qint64 size = QFileInfo(m_outputFile).size();
        if (m_cancelled || (!ok && size < c_minUsefulBytes)) {
            QFile::remove(m_outputFile);
            finishCurrent(m_cancelled ? QString()
                                      : details.isEmpty() ? tr("The download failed.")
                                                          : tr("The download failed: %1").arg(details));
            return;
        }
        if (!ok) {
            // A stream cut short still gives a usable file.
            qWarning() << "SD card download ended early:" << details;
        }
        m_lastFile = m_outputFile;
        emit lastFileChanged();
        emit downloadFinished(m_lastFile);
        finishCurrent(QString());
    });
    m_process->start(ffmpeg, args);
}

void SdCardDownloader::finishCurrent(const QString& error)
{
    if (!m_busy) {
        return;
    }
    if (m_process) {
        m_process->disconnect(this);
        m_process->deleteLater();
        m_process = nullptr;
    }
    if (m_proxy) {
        m_proxy->stop();
        m_proxy->deleteLater();
        m_proxy = nullptr;
    }
    m_outputFile.clear();
    if (!error.isEmpty()) {
        setLastError(error);
    } else if (!m_cancelled) {
        setLastError(QString());
    }
    m_busy = false;
    m_cancelled = false;
    m_job = Job();
    setProgress(0);
    emit stateChanged();
    // Not from inside the finished signal of the process just released.
    QTimer::singleShot(0, this, [this]() {
        if (!m_busy) {
            startNext();
        }
    });
}

void SdCardDownloader::setProgress(double progress)
{
    if (!qFuzzyCompare(m_progress + 1, progress + 1)) {
        m_progress = progress;
        emit progressChanged();
    }
}

void SdCardDownloader::setLastError(const QString& error)
{
    if (m_lastError != error) {
        m_lastError = error;
        emit lastErrorChanged();
    }
    if (!error.isEmpty()) {
        qWarning() << "SdCardDownloader:" << error;
    }
}
