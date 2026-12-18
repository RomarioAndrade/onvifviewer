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
#include "matroskamuxer.h"

#include <QtEndian>
#include <cstring>

// Element IDs (Matroska / EBML specifications).
static constexpr quint32 ID_EBML               = 0x1A45DFA3;
static constexpr quint32 ID_EBML_VERSION       = 0x4286;
static constexpr quint32 ID_EBML_READ_VERSION  = 0x42F7;
static constexpr quint32 ID_EBML_MAX_ID_LENGTH = 0x42F2;
static constexpr quint32 ID_EBML_MAX_SIZE_LEN  = 0x42F3;
static constexpr quint32 ID_DOCTYPE            = 0x4282;
static constexpr quint32 ID_DOCTYPE_VERSION    = 0x4287;
static constexpr quint32 ID_DOCTYPE_READ_VER   = 0x4285;
static constexpr quint32 ID_SEGMENT            = 0x18538067;
static constexpr quint32 ID_INFO               = 0x1549A966;
static constexpr quint32 ID_TIMESTAMP_SCALE    = 0x2AD7B1;
static constexpr quint32 ID_MUXING_APP         = 0x4D80;
static constexpr quint32 ID_WRITING_APP        = 0x5741;
static constexpr quint32 ID_TRACKS             = 0x1654AE6B;
static constexpr quint32 ID_TRACK_ENTRY        = 0xAE;
static constexpr quint32 ID_TRACK_NUMBER       = 0xD7;
static constexpr quint32 ID_TRACK_UID          = 0x73C5;
static constexpr quint32 ID_TRACK_TYPE         = 0x83;
static constexpr quint32 ID_FLAG_LACING        = 0x9C;
static constexpr quint32 ID_CODEC_ID           = 0x86;
static constexpr quint32 ID_CODEC_PRIVATE      = 0x63A2;
static constexpr quint32 ID_VIDEO              = 0xE0;
static constexpr quint32 ID_PIXEL_WIDTH        = 0xB0;
static constexpr quint32 ID_PIXEL_HEIGHT       = 0xBA;
static constexpr quint32 ID_AUDIO              = 0xE1;
static constexpr quint32 ID_SAMPLING_FREQUENCY = 0xB5;
static constexpr quint32 ID_CHANNELS           = 0x9F;
static constexpr quint32 ID_BIT_DEPTH          = 0x6264;
static constexpr quint32 ID_CLUSTER            = 0x1F43B675;
static constexpr quint32 ID_TIMESTAMP          = 0xE7;
static constexpr quint32 ID_SIMPLE_BLOCK       = 0xA3;

static constexpr quint8 VIDEO_TRACK = 1;
static constexpr quint8 AUDIO_TRACK = 2;

static void putId(QByteArray& out, quint32 id)
{
    if (id > 0xFFFFFF) out.append(char(id >> 24));
    if (id > 0xFFFF)   out.append(char(id >> 16));
    if (id > 0xFF)     out.append(char(id >> 8));
    out.append(char(id));
}

// EBML variable-size integer, shortest form (all-ones is reserved for
// "unknown size", hence the - 1).
static void putSize(QByteArray& out, quint64 size)
{
    int len = 1;
    while (len < 8 && size >= (quint64(1) << (7 * len)) - 1) {
        ++len;
    }
    const quint64 v = size | (quint64(1) << (7 * len));
    for (int i = len - 1; i >= 0; --i) {
        out.append(char(v >> (8 * i)));
    }
}

static void putElement(QByteArray& out, quint32 id, const QByteArray& payload)
{
    putId(out, id);
    putSize(out, quint64(payload.size()));
    out.append(payload);
}

static void putUInt(QByteArray& out, quint32 id, quint64 value)
{
    QByteArray b;
    int len = 1;
    while (len < 8 && (value >> (8 * len)) != 0) {
        ++len;
    }
    for (int i = len - 1; i >= 0; --i) {
        b.append(char(value >> (8 * i)));
    }
    putElement(out, id, b);
}

static void putFloat(QByteArray& out, quint32 id, double value)
{
    quint64 bits;
    std::memcpy(&bits, &value, sizeof bits);
    QByteArray b(8, Qt::Uninitialized);
    qToBigEndian<quint64>(bits, b.data());
    putElement(out, id, b);
}

static void putString(QByteArray& out, quint32 id, const char* value)
{
    putElement(out, id, QByteArray(value));
}

static void putBe16(QByteArray& out, quint16 v)
{
    out.append(char(v >> 8));
    out.append(char(v));
}

static void putLe16(QByteArray& out, quint16 v)
{
    out.append(char(v));
    out.append(char(v >> 8));
}

static void putLe32(QByteArray& out, quint32 v)
{
    putLe16(out, quint16(v));
    putLe16(out, quint16(v >> 16));
}

static bool isHevc(const QString& codec)
{
    return codec == QStringLiteral("h265") || codec == QStringLiteral("hevc");
}

static int nalType(const QByteArray& nal, bool hevc)
{
    if (nal.isEmpty()) {
        return -1;
    }
    const quint8 b = quint8(nal.at(0));
    return hevc ? (b >> 1) & 0x3F : b & 0x1F;
}

// The NAL payload without emulation-prevention bytes (00 00 03 -> 00 00).
static QByteArray unescape(const QByteArray& nal)
{
    QByteArray out;
    out.reserve(nal.size());
    int zeros = 0;
    for (const char c : nal) {
        if (zeros >= 2 && c == 0x03) {
            zeros = 0;
            continue;
        }
        zeros = (c == 0) ? zeros + 1 : 0;
        out.append(c);
    }
    return out;
}

QList<QByteArray> MatroskaMuxer::splitAnnexB(const QByteArray& data)
{
    QList<QByteArray> nals;
    const char* d = data.constData();
    const qsizetype n = data.size();
    qsizetype start = -1;
    qsizetype i = 0;
    auto flush = [&](qsizetype end) {
        // A 4-byte start code (and trailing_zero_8bits) leave zeros behind.
        while (end > start && d[end - 1] == 0) {
            --end;
        }
        if (end > start) {
            nals.append(data.mid(start, end - start));
        }
    };
    while (i + 2 < n) {
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
            if (start >= 0) {
                flush(i);
            }
            i += 3;
            start = i;
            continue;
        }
        ++i;
    }
    if (start >= 0) {
        flush(n);
    } else if (!data.isEmpty()) {
        nals.append(data); // no start code: a single bare NAL unit
    }
    return nals;
}

QByteArray MatroskaMuxer::toLengthPrefixed(const QByteArray& annexB)
{
    QByteArray out;
    out.reserve(annexB.size() + 16);
    for (const QByteArray& nal : splitAnnexB(annexB)) {
        char len[4];
        qToBigEndian<quint32>(quint32(nal.size()), len);
        out.append(len, 4);
        out.append(nal);
    }
    return out;
}

QByteArray MatroskaMuxer::decoderConfiguration(const QString& codec, const QByteArray& keyFrame)
{
    const bool hevc = isHevc(codec);
    QList<QByteArray> vps, sps, pps;
    for (const QByteArray& nal : splitAnnexB(keyFrame)) {
        const int type = nalType(nal, hevc);
        QList<QByteArray>* list = nullptr;
        if (hevc) {
            list = type == 32 ? &vps : type == 33 ? &sps : type == 34 ? &pps : nullptr;
        } else {
            list = type == 7 ? &sps : type == 8 ? &pps : nullptr;
        }
        if (list && !list->contains(nal) && nal.size() <= 0xFFFF) {
            list->append(nal);
        }
    }
    if (sps.isEmpty() || pps.isEmpty() || (hevc && vps.isEmpty())) {
        return QByteArray();
    }

    QByteArray c;
    if (!hevc) {
        // AVCDecoderConfigurationRecord (ISO/IEC 14496-15, 5.3.3.1).
        const QByteArray& s = sps.first();
        if (s.size() < 4) {
            return QByteArray();
        }
        c.append(char(1));          // configurationVersion
        c.append(s.mid(1, 3));      // profile, compatibility, level
        c.append(char(0xFF));       // 4-byte NAL lengths
        c.append(char(0xE0 | sps.size()));
        for (const QByteArray& n : std::as_const(sps)) {
            putBe16(c, quint16(n.size()));
            c.append(n);
        }
        c.append(char(pps.size()));
        for (const QByteArray& n : std::as_const(pps)) {
            putBe16(c, quint16(n.size()));
            c.append(n);
        }
        return c;
    }

    // HEVCDecoderConfigurationRecord (ISO/IEC 14496-15, 8.3.3.1). The general
    // profile_tier_level is copied from the SPS; the remaining fields assume
    // 4:2:0 8-bit, which decoders take from the SPS itself anyway.
    const QByteArray s = unescape(sps.first());
    if (s.size() < 15) {
        return QByteArray();
    }
    const quint8 subLayers = (quint8(s.at(2)) >> 1) & 0x07; // max_sub_layers_minus1
    const quint8 nested = quint8(s.at(2)) & 0x01;
    c.append(char(1));          // configurationVersion
    c.append(s.mid(3, 12));     // profile space/tier/idc, compat, constraints, level
    c.append(char(0xF0));       // min_spatial_segmentation_idc = 0
    c.append(char(0x00));
    c.append(char(0xFC));       // parallelismType = 0
    c.append(char(0xFD));       // chroma_format_idc = 1 (4:2:0)
    c.append(char(0xF8));       // bit_depth_luma_minus8 = 0
    c.append(char(0xF8));       // bit_depth_chroma_minus8 = 0
    putBe16(c, 0);              // avgFrameRate unknown
    c.append(char(((subLayers + 1) << 3) | (nested << 2) | 0x03)); // 4-byte lengths
    c.append(char(3));          // numOfArrays
    const QList<QByteArray>* arrays[] = { &vps, &sps, &pps };
    const quint8 types[] = { 32, 33, 34 };
    for (int a = 0; a < 3; ++a) {
        c.append(char(0x80 | types[a])); // array_completeness = 1
        putBe16(c, quint16(arrays[a]->size()));
        for (const QByteArray& n : *arrays[a]) {
            putBe16(c, quint16(n.size()));
            c.append(n);
        }
    }
    return c;
}

MatroskaMuxer::Header MatroskaMuxer::header(const QString& codec, const QByteArray& keyFrame,
                                            int width, int height)
{
    Header result;

    QByteArray ebml;
    putUInt(ebml, ID_EBML_VERSION, 1);
    putUInt(ebml, ID_EBML_READ_VERSION, 1);
    putUInt(ebml, ID_EBML_MAX_ID_LENGTH, 4);
    putUInt(ebml, ID_EBML_MAX_SIZE_LEN, 8);
    putString(ebml, ID_DOCTYPE, "matroska");
    putUInt(ebml, ID_DOCTYPE_VERSION, 4);
    putUInt(ebml, ID_DOCTYPE_READ_VER, 2);
    putElement(result.bytes, ID_EBML, ebml);

    // Segment of unknown size: it lasts as long as the connection.
    putId(result.bytes, ID_SEGMENT);
    result.bytes.append("\x01\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 8);

    QByteArray info;
    putUInt(info, ID_TIMESTAMP_SCALE, 1000000); // timestamps in milliseconds
    putString(info, ID_MUXING_APP, "onvifviewer");
    putString(info, ID_WRITING_APP, "onvifviewer");
    putElement(result.bytes, ID_INFO, info);

    QByteArray video;
    putUInt(video, ID_TRACK_NUMBER, VIDEO_TRACK);
    putUInt(video, ID_TRACK_UID, VIDEO_TRACK);
    putUInt(video, ID_TRACK_TYPE, 1);
    putUInt(video, ID_FLAG_LACING, 0);
    const bool hevc = isHevc(codec);
    putString(video, ID_CODEC_ID, hevc ? "V_MPEGH/ISO/HEVC" : "V_MPEG4/ISO/AVC");
    const QByteArray config = decoderConfiguration(codec, keyFrame);
    if (!config.isEmpty()) {
        putElement(video, ID_CODEC_PRIVATE, config);
        result.lengthPrefixed = true;
    }
    if (width > 0 && height > 0) {
        QByteArray dims;
        putUInt(dims, ID_PIXEL_WIDTH, quint64(width));
        putUInt(dims, ID_PIXEL_HEIGHT, quint64(height));
        putElement(video, ID_VIDEO, dims);
    }

    // G.711 A-law has no native Matroska codec ID; it goes through the
    // Video-for-Windows compatibility mode with a WAVEFORMATEX.
    QByteArray wave;
    putLe16(wave, 0x0006);            // WAVE_FORMAT_ALAW
    putLe16(wave, 1);                 // channels
    putLe32(wave, kAudioSampleRate);  // samples per second
    putLe32(wave, kAudioSampleRate);  // bytes per second
    putLe16(wave, 1);                 // block align
    putLe16(wave, 8);                 // bits per sample
    putLe16(wave, 0);                 // extra size
    QByteArray audio;
    putUInt(audio, ID_TRACK_NUMBER, AUDIO_TRACK);
    putUInt(audio, ID_TRACK_UID, AUDIO_TRACK);
    putUInt(audio, ID_TRACK_TYPE, 2);
    putUInt(audio, ID_FLAG_LACING, 0);
    putString(audio, ID_CODEC_ID, "A_MS/ACM");
    putElement(audio, ID_CODEC_PRIVATE, wave);
    QByteArray audioSettings;
    putFloat(audioSettings, ID_SAMPLING_FREQUENCY, kAudioSampleRate);
    putUInt(audioSettings, ID_CHANNELS, 1);
    putUInt(audioSettings, ID_BIT_DEPTH, 8);
    putElement(audio, ID_AUDIO, audioSettings);

    QByteArray tracks;
    putElement(tracks, ID_TRACK_ENTRY, video);
    putElement(tracks, ID_TRACK_ENTRY, audio);
    putElement(result.bytes, ID_TRACKS, tracks);
    return result;
}

static QByteArray cluster(quint8 track, const QByteArray& data, bool keyFrame, quint64 timeMs)
{
    QByteArray block;
    block.reserve(data.size() + 4);
    block.append(char(0x80 | track)); // track number as a 1-byte vint
    putBe16(block, 0);                 // time relative to the cluster
    block.append(char(keyFrame ? 0x80 : 0x00));
    block.append(data);

    QByteArray body;
    body.reserve(block.size() + 16);
    putUInt(body, ID_TIMESTAMP, timeMs);
    putElement(body, ID_SIMPLE_BLOCK, block);

    QByteArray out;
    out.reserve(body.size() + 12);
    putElement(out, ID_CLUSTER, body);
    return out;
}

QByteArray MatroskaMuxer::videoBlock(const QByteArray& annexB, bool keyFrame, quint64 timeMs,
                                     bool lengthPrefixed)
{
    return cluster(VIDEO_TRACK, lengthPrefixed ? toLengthPrefixed(annexB) : annexB,
                   keyFrame, timeMs);
}

QByteArray MatroskaMuxer::audioBlock(const QByteArray& alawSamples, quint64 timeMs)
{
    return cluster(AUDIO_TRACK, alawSamples, true, timeMs);
}

// ITU-T G.711 reference conversions (as in the classic Sun g711.c).
static int ulawToLinear(quint8 u)
{
    u = ~u;
    int t = ((u & 0x0F) << 3) + 0x84;
    t <<= (u & 0x70) >> 4;
    return (u & 0x80) ? (0x84 - t) : (t - 0x84);
}

static quint8 linearToAlaw(int pcm)
{
    static const int segEnd[8] = { 0x1F, 0x3F, 0x7F, 0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF };
    pcm >>= 3;
    int mask;
    if (pcm >= 0) {
        mask = 0xD5;
    } else {
        mask = 0x55;
        pcm = -pcm - 1;
    }
    int seg = 0;
    while (seg < 8 && pcm > segEnd[seg]) {
        ++seg;
    }
    if (seg >= 8) {
        return quint8(0x7F ^ mask);
    }
    int aval = seg << 4;
    aval |= (seg < 2 ? (pcm >> 1) : (pcm >> seg)) & 0x0F;
    return quint8(aval ^ mask);
}

QByteArray MatroskaMuxer::ulawToAlaw(const QByteArray& ulaw)
{
    static const QByteArray table = [] {
        QByteArray t(256, Qt::Uninitialized);
        for (int i = 0; i < 256; ++i) {
            t[i] = char(linearToAlaw(ulawToLinear(quint8(i))));
        }
        return t;
    }();
    QByteArray out(ulaw.size(), Qt::Uninitialized);
    for (qsizetype i = 0; i < ulaw.size(); ++i) {
        out[i] = table.at(quint8(ulaw.at(i)));
    }
    return out;
}
