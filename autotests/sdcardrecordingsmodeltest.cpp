/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sdcardrecordingsmodel.h"

#include <QTest>

namespace {

QDateTime utc(int month, int day, int hour, int minute = 0)
{
    return QDateTime(QDate(2026, month, day), QTime(hour, minute), QTimeZone::UTC);
}

OnvifRecordingInfo recording(const QString& token, const QDateTime& from, const QDateTime& to,
                             bool isRecording = false)
{
    OnvifRecordingInfo info;
    info.token = token;
    info.sourceName = token + QStringLiteral(" source");
    info.earliest = from;
    info.latest = to;
    info.isRecording = isRecording;
    return info;
}

} // namespace

class SdCardRecordingsModelTest : public QObject
{
    Q_OBJECT
private slots:
    void splitsIntoClockHoursNewestFirst()
    {
        // 09:40 to 12:10 UTC on one day.
        const auto chunks = SdCardRecordingsModel::chunksForDay(
            { recording(QStringLiteral("A"), utc(12, 18, 9, 40), utc(12, 18, 12, 10), true) },
            QDate(2026, 12, 18), QTimeZone::UTC);
        QCOMPARE(chunks.size(), 4);
        QCOMPARE(chunks[0].start, utc(12, 18, 12, 0));
        QCOMPARE(chunks[0].end, utc(12, 18, 12, 10));
        QVERIFY(chunks[0].inProgress);
        QCOMPARE(chunks[1].start, utc(12, 18, 11, 0));
        QCOMPARE(chunks[1].end, utc(12, 18, 12, 0));
        QVERIFY(!chunks[1].inProgress);
        QCOMPARE(chunks[3].start, utc(12, 18, 9, 40));
        QCOMPARE(chunks[3].end, utc(12, 18, 10, 0));
        for (const auto& chunk : chunks) {
            QCOMPARE(chunk.recordingToken, QStringLiteral("A"));
            QCOMPARE(chunk.dayStart, utc(12, 18, 9, 40));
            QCOMPARE(chunk.dayEnd, utc(12, 18, 12, 10));
        }
    }

    void clipsToTheDayInTheLocalZone()
    {
        // A recording over two UTC days, seen from UTC-3: 17 Dec 22:30 UTC
        // is 19:30 local, 18 Dec 02:15 UTC is 23:15 local on the 17th.
        const QTimeZone brasilia(-3 * 3600);
        const QList<OnvifRecordingInfo> recordings {
            recording(QStringLiteral("A"), utc(12, 17, 22, 30), utc(12, 18, 2, 15)),
        };
        const auto day17 = SdCardRecordingsModel::chunksForDay(recordings, QDate(2026, 12, 17), brasilia);
        QCOMPARE(day17.size(), 5); // 19:30, 20, 21, 22, 23–23:15 local
        QCOMPARE(day17.first().start.toTimeZone(brasilia).time(), QTime(23, 0));
        QCOMPARE(day17.first().end.toTimeZone(brasilia).time(), QTime(23, 15));
        QCOMPARE(day17.last().start.toTimeZone(brasilia).time(), QTime(19, 30));
        QVERIFY(SdCardRecordingsModel::chunksForDay(recordings, QDate(2026, 12, 18), brasilia).isEmpty());

        // A recording spanning midnight is cut there.
        const auto night = SdCardRecordingsModel::chunksForDay(
            { recording(QStringLiteral("B"), utc(12, 18, 1, 30), utc(12, 18, 4, 0)) },
            QDate(2026, 12, 18), brasilia);
        QCOMPARE(night.size(), 1);
        QCOMPARE(night.first().start, utc(12, 18, 3, 0)); // local midnight
        QCOMPARE(night.first().end, utc(12, 18, 4, 0));
    }

    void severalRecordingsAndEdgeCases()
    {
        const QList<OnvifRecordingInfo> recordings {
            recording(QStringLiteral("main"), utc(12, 18, 10, 0), utc(12, 18, 11, 0)),
            recording(QStringLiteral("sub"), utc(12, 18, 10, 30), utc(12, 18, 11, 0)),
            recording(QStringLiteral("empty"), utc(12, 18, 8, 0), utc(12, 18, 8, 0)),
            recording(QStringLiteral("nodates"), QDateTime(), QDateTime()),
        };
        const auto chunks = SdCardRecordingsModel::chunksForDay(recordings, QDate(2026, 12, 18), QTimeZone::UTC);
        QCOMPARE(chunks.size(), 2);
        QCOMPARE(chunks[0].recordingToken, QStringLiteral("sub"));
        QCOMPARE(chunks[1].recordingToken, QStringLiteral("main"));
        QCOMPARE(chunks[1].start.msecsTo(chunks[1].end), qint64(3600 * 1000));

        QVERIFY(SdCardRecordingsModel::chunksForDay(recordings, QDate(), QTimeZone::UTC).isEmpty());
    }
};

QTEST_GUILESS_MAIN(SdCardRecordingsModelTest)
#include "sdcardrecordingsmodeltest.moc"
