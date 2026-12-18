/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "recordingsmodel.h"

#include <QFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

class RecordingsModelTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void parseFileName();
    void listsNewestFirstWithSegmentTimes();
    void filtersByCamera();

private:
    static void makeFile(const QString& path, const QDateTime& modified);
};

void RecordingsModelTest::initTestCase()
{
    // Thumbnails are not under test: keep ffmpeg and the user's cache out.
    QStandardPaths::setTestModeEnabled(true);
    qputenv("PATH", "");
}

void RecordingsModelTest::makeFile(const QString& path, const QDateTime& modified)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("x");
    f.flush(); // or close() would write after setFileTime and bump the time
    QVERIFY(f.setFileTime(modified, QFileDevice::FileModificationTime));
}

void RecordingsModelTest::parseFileName()
{
    QString camera;
    QDateTime start;
    int part = 0;
    QVERIFY(RecordingsModel::parseFileName(QStringLiteral("Front_door_20261217-101500.mkv"),
                                           &camera, &start, &part));
    QCOMPARE(camera, QStringLiteral("Front_door"));
    QCOMPARE(start, QDateTime(QDate(2026, 12, 17), QTime(10, 15, 0)));
    QCOMPARE(part, -1);

    QVERIFY(RecordingsModel::parseFileName(QStringLiteral("cam_20261217-101500_012.mkv"),
                                           &camera, &start, &part));
    QCOMPARE(camera, QStringLiteral("cam"));
    QCOMPARE(part, 12);

    QVERIFY(!RecordingsModel::parseFileName(QStringLiteral("holiday.mkv"), &camera, &start, &part));
    QVERIFY(!RecordingsModel::parseFileName(QStringLiteral("cam_20261217.mkv"), &camera, &start, &part));
}

void RecordingsModelTest::listsNewestFirstWithSegmentTimes()
{
    QTemporaryDir dir;
    const QDateTime day(QDate(2026, 12, 17), QTime(10, 15, 0));
    makeFile(dir.filePath(QStringLiteral("cam_20261217-101500_000.mkv")), day.addSecs(900));
    makeFile(dir.filePath(QStringLiteral("cam_20261217-101500_001.mkv")), day.addSecs(1800));
    makeFile(dir.filePath(QStringLiteral("other_20261216-080000.mkv")), day.addDays(-1));
    makeFile(dir.filePath(QStringLiteral("notes.txt")), day);

    RecordingsModel model;
    model.setFolder(dir.path());
    QCOMPARE(model.count(), 3);
    QCOMPARE(model.cameras(), QStringList({ QStringLiteral("cam"), QStringLiteral("other") }));

    // Newest session first, its last part on top.
    const QVariantMap first = model.get(0);
    QCOMPARE(first.value(QStringLiteral("part")).toInt(), 1);
    // Part 2 starts where part 1 was closed.
    QCOMPARE(first.value(QStringLiteral("startTime")).toDateTime(), day.addSecs(900));
    QCOMPARE(model.get(1).value(QStringLiteral("startTime")).toDateTime(), day);
    QCOMPARE(model.get(1).value(QStringLiteral("session")),
             first.value(QStringLiteral("session")));
    QCOMPARE(model.get(2).value(QStringLiteral("camera")).toString(), QStringLiteral("other"));
    QCOMPARE(model.indexOf(dir.filePath(QStringLiteral("other_20261216-080000.mkv"))), 2);
    QCOMPARE(model.get(2).value(QStringLiteral("durationMs")).toLongLong(), qint64(-1));
}

void RecordingsModelTest::filtersByCamera()
{
    QTemporaryDir dir;
    const QDateTime t(QDate(2026, 12, 17), QTime(9, 0, 0));
    makeFile(dir.filePath(QStringLiteral("a_20261217-090000.mkv")), t);
    makeFile(dir.filePath(QStringLiteral("b_20261217-090000.mkv")), t);

    RecordingsModel model;
    model.setFolder(dir.path());
    QSignalSpy countSpy(&model, &RecordingsModel::countChanged);
    model.setCameraFilter(QStringLiteral("b"));
    QCOMPARE(model.count(), 1);
    QCOMPARE(countSpy.count(), 1);
    QCOMPARE(model.get(0).value(QStringLiteral("camera")).toString(), QStringLiteral("b"));
    // The menu still offers every camera.
    QCOMPARE(model.cameras().size(), 2);
}

QTEST_GUILESS_MAIN(RecordingsModelTest)
#include "recordingsmodeltest.moc"
