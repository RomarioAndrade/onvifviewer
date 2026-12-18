/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "matroskamuxer.h"

#include <QTest>

static QByteArray bytes(std::initializer_list<int> list)
{
    QByteArray b;
    for (int v : list) {
        b.append(char(v));
    }
    return b;
}

class MatroskaMuxerTest : public QObject
{
    Q_OBJECT
private slots:
    void splitAnnexB();
    void lengthPrefixed();
    void avcConfiguration();
    void hevcConfiguration();
    void missingParameterSets();
    void headerAndBlocks();
    void ulawToAlaw();
};

void MatroskaMuxerTest::splitAnnexB()
{
    // 4-byte and 3-byte start codes, trailing zeros before the next one.
    const QByteArray data = bytes({0, 0, 0, 1, 0x67, 0xAA, 0, 0, 1, 0x68, 0xBB, 0, 0, 0, 0, 1, 0x65, 0xCC});
    const QList<QByteArray> nals = MatroskaMuxer::splitAnnexB(data);
    QCOMPARE(nals.size(), 3);
    QCOMPARE(nals.at(0), bytes({0x67, 0xAA}));
    QCOMPARE(nals.at(1), bytes({0x68, 0xBB}));
    QCOMPARE(nals.at(2), bytes({0x65, 0xCC}));
}

void MatroskaMuxerTest::lengthPrefixed()
{
    const QByteArray data = bytes({0, 0, 1, 0x67, 0xAA, 0, 0, 1, 0x65, 0xCC, 0xDD});
    QCOMPARE(MatroskaMuxer::toLengthPrefixed(data),
             bytes({0, 0, 0, 2, 0x67, 0xAA, 0, 0, 0, 3, 0x65, 0xCC, 0xDD}));
}

void MatroskaMuxerTest::avcConfiguration()
{
    const QByteArray sps = bytes({0x67, 0x64, 0x00, 0x1F, 0xAC});
    const QByteArray pps = bytes({0x68, 0xEE, 0x3C, 0x80});
    const QByteArray frame = bytes({0, 0, 0, 1}) + sps + bytes({0, 0, 1}) + pps
                             + bytes({0, 0, 1, 0x65, 0x88});
    const QByteArray avcc = MatroskaMuxer::decoderConfiguration(QStringLiteral("h264"), frame);
    QCOMPARE(avcc, bytes({1, 0x64, 0x00, 0x1F, 0xFF, 0xE1, 0, 5}) + sps
                   + bytes({1, 0, 4}) + pps);
}

void MatroskaMuxerTest::hevcConfiguration()
{
    const QByteArray vps = bytes({0x40, 0x01, 0x0C});
    // SPS header, then vps_id/sub-layers byte, then 12 bytes of
    // profile_tier_level, one of them escaped (00 00 03 00).
    const QByteArray sps = bytes({0x42, 0x01, 0x01, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00,
                                  0x90, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5D, 0xA0});
    const QByteArray pps = bytes({0x44, 0x01, 0xC1});
    const QByteArray frame = bytes({0, 0, 0, 1}) + vps + bytes({0, 0, 0, 1}) + sps
                             + bytes({0, 0, 0, 1}) + pps + bytes({0, 0, 1, 0x26, 0x01, 0xAF});
    const QByteArray hvcc = MatroskaMuxer::decoderConfiguration(QStringLiteral("h265"), frame);
    QVERIFY(!hvcc.isEmpty());
    QCOMPARE(quint8(hvcc.at(0)), quint8(1));
    // profile_tier_level copied without the emulation-prevention byte.
    QCOMPARE(hvcc.mid(1, 12), bytes({0x01, 0x60, 0x00, 0x00, 0x00, 0x90, 0x00, 0x00,
                                     0x00, 0x00, 0x00, 0x5D}));
    QCOMPARE(quint8(hvcc.at(21)) & 0x03, 3); // 4-byte NAL lengths
    QCOMPARE(quint8(hvcc.at(22)), quint8(3)); // VPS, SPS, PPS arrays
    QCOMPARE(quint8(hvcc.at(23)), quint8(0x80 | 32));
    QVERIFY(hvcc.endsWith(QByteArray(bytes({0x80 | 34, 0, 1, 0, 3}) + pps)));
}

void MatroskaMuxerTest::missingParameterSets()
{
    const QByteArray frame = bytes({0, 0, 1, 0x65, 0x88, 0x99});
    QVERIFY(MatroskaMuxer::decoderConfiguration(QStringLiteral("h264"), frame).isEmpty());
    const MatroskaMuxer::Header header =
        MatroskaMuxer::header(QStringLiteral("h264"), frame, 640, 480);
    QVERIFY(!header.lengthPrefixed);
    // Only the audio track has a CodecPrivate.
    QCOMPARE(header.bytes.count(QByteArray("\x63\xA2")), 1);
}

void MatroskaMuxerTest::headerAndBlocks()
{
    const QByteArray frame = bytes({0, 0, 1, 0x67, 0x42, 0x00, 0x1E, 0, 0, 1, 0x68, 0xCE,
                                    0, 0, 1, 0x65, 0x88});
    const MatroskaMuxer::Header header =
        MatroskaMuxer::header(QStringLiteral("h264"), frame, 640, 480);
    QVERIFY(header.lengthPrefixed);
    QCOMPARE(header.bytes.count(QByteArray("\x63\xA2")), 2); // video avcC + audio
    QVERIFY(header.bytes.startsWith(bytes({0x1A, 0x45, 0xDF, 0xA3})));
    QVERIFY(header.bytes.contains("matroska"));
    // Segment of unknown size.
    QVERIFY(header.bytes.contains(bytes({0x18, 0x53, 0x80, 0x67, 0x01, 0xFF, 0xFF, 0xFF,
                                         0xFF, 0xFF, 0xFF, 0xFF})));
    QVERIFY(header.bytes.contains("V_MPEG4/ISO/AVC"));
    QVERIFY(header.bytes.contains("A_MS/ACM"));
    QVERIFY(MatroskaMuxer::header(QStringLiteral("h265"), frame, 0, 0)
                .bytes.contains("V_MPEGH/ISO/HEVC"));

    // Cluster { Timestamp 1000 ms, SimpleBlock { track 2, +0, key, data } }.
    const QByteArray audio = MatroskaMuxer::audioBlock(bytes({0xD5, 0xD5}), 1000);
    QCOMPARE(audio, bytes({0x1F, 0x43, 0xB6, 0x75, 0x8C, 0xE7, 0x82, 0x03, 0xE8,
                           0xA3, 0x86, 0x82, 0x00, 0x00, 0x80, 0xD5, 0xD5}));

    const QByteArray video = MatroskaMuxer::videoBlock(bytes({0, 0, 1, 0x41, 0x9A}), false, 0, true);
    QVERIFY(video.endsWith(bytes({0x81, 0x00, 0x00, 0x00, 0, 0, 0, 2, 0x41, 0x9A})));
}

void MatroskaMuxerTest::ulawToAlaw()
{
    // Silence, and the loudest positive/negative values, per G.711.
    QCOMPARE(MatroskaMuxer::ulawToAlaw(bytes({0xFF, 0x80, 0x00})), bytes({0xD5, 0xAA, 0x2A}));
}

QTEST_GUILESS_MAIN(MatroskaMuxerTest)
#include "matroskamuxertest.moc"
