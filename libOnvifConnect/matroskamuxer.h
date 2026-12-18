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

// Minimal live Matroska writer for one H.264/H.265 video track (track 1) and
// one G.711 A-law audio track (track 2, 8 kHz mono). Matroska is used instead
// of MPEG-TS because TS has no standard way to carry G.711, while Matroska
// carries it (as A_MS/ACM) next to any video codec, so a raw elementary stream
// (e.g. from SofiaVideoStream) can be served as a self-describing stream a
// standard FFmpeg/mpv-based player or recorder accepts.
//
// The output is streamable: the Segment has an unknown size and every block
// sits in its own small Cluster, so a player can start at any header + key
// frame and nothing needs to be buffered or patched afterwards. The writer is
// stateless; the caller keeps one header per client.
#ifndef MATROSKAMUXER_H
#define MATROSKAMUXER_H

#include <QByteArray>
#include <QList>
#include <QString>

class MatroskaMuxer
{
public:
    static constexpr int kAudioSampleRate = 8000;

    struct Header {
        QByteArray bytes;
        // True when the video track carries an avcC/hvcC CodecPrivate, so the
        // video blocks must use 4-byte length-prefixed NAL units. False when
        // the key frame had no parameter sets; the blocks then stay Annex-B.
        bool lengthPrefixed = false;
    };

    // EBML header + Segment (unknown size) + Info + Tracks. codec is "h264" or
    // "h265"; keyFrame is an Annex-B key frame whose parameter sets
    // (VPS/SPS/PPS) make up the decoder configuration.
    static Header header(const QString& codec, const QByteArray& keyFrame, int width, int height);

    // One Cluster holding one SimpleBlock, at the given time in milliseconds.
    static QByteArray videoBlock(const QByteArray& annexB, bool keyFrame, quint64 timeMs,
                                 bool lengthPrefixed);
    static QByteArray audioBlock(const QByteArray& alawSamples, quint64 timeMs);

    // Exposed for tests.
    static QList<QByteArray> splitAnnexB(const QByteArray& data);
    static QByteArray toLengthPrefixed(const QByteArray& annexB);
    // avcC / hvcC built from the frame's parameter sets; empty if any is missing.
    static QByteArray decoderConfiguration(const QString& codec, const QByteArray& keyFrame);

    // G.711 μ-law to A-law, through 16-bit linear PCM.
    static QByteArray ulawToAlaw(const QByteArray& ulaw);
};

#endif // MATROSKAMUXER_H
