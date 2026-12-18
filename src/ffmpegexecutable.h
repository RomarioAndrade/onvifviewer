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
#ifndef FFMPEGEXECUTABLE_H
#define FFMPEGEXECUTABLE_H

#include <QCoreApplication>
#include <QStandardPaths>
#include <QString>

// The ffmpeg command used for recording, gallery thumbnails and SD card
// downloads, or an empty string when there is none. A copy beside the
// application comes first (the Windows package ships ffmpeg.exe there), then
// the PATH.
inline QString ffmpegExecutable()
{
    const QString name = QStringLiteral("ffmpeg");
    if (QCoreApplication::instance()) {
        const QString bundled = QStandardPaths::findExecutable(
            name, { QCoreApplication::applicationDirPath() });
        if (!bundled.isEmpty()) {
            return bundled;
        }
    }
    return QStandardPaths::findExecutable(name);
}

#endif // FFMPEGEXECUTABLE_H
