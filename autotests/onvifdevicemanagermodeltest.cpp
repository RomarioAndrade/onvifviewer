/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "onvifdevice.h"
#include "onvifdevicemanager.h"
#include "onvifdevicemanagermodel.h"

#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

// Reordering cameras (sidebar drag and drop) must move rows, not reset the
// model: a reset recreates every grid tile and restarts every stream.
class OnvifDeviceManagerModelTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void moveDevice_data()
    {
        QTest::addColumn<int>("from");
        QTest::addColumn<int>("to");
        QTest::addColumn<QStringList>("expected");
        QTest::newRow("down") << 0 << 2 << QStringList{"B", "C", "A", "D"};
        QTest::newRow("up") << 3 << 1 << QStringList{"A", "D", "B", "C"};
        QTest::newRow("to end") << 1 << 3 << QStringList{"A", "C", "D", "B"};
        QTest::newRow("neighbour") << 2 << 1 << QStringList{"A", "C", "B", "D"};
    }

    void moveDevice()
    {
        QFETCH(int, from);
        QFETCH(int, to);
        QFETCH(QStringList, expected);

        OnvifDeviceManager manager;
        for (const QString& name : {"A", "B", "C", "D"}) {
            manager.createNewDevice()->setDeviceName(name);
        }
        OnvifDeviceManagerModel model(&manager);
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        QSignalSpy moves(&model, &QAbstractItemModel::rowsMoved);

        manager.moveDevice(from, to);

        QCOMPARE(resets.count(), 0);
        QCOMPARE(moves.count(), 1);
        // rowsMoved(parent, start, end, destination, row): row is the row the
        // moved one was inserted before, i.e. one past the target downwards.
        QCOMPARE(moves.at(0).at(1).toInt(), from);
        QCOMPARE(moves.at(0).at(4).toInt(), to > from ? to + 1 : to);
        QStringList names;
        for (int row = 0; row < model.rowCount(QModelIndex()); ++row) {
            names << qvariant_cast<OnvifDevice*>(model.data(model.index(row), Qt::DisplayRole))->deviceName();
        }
        QCOMPARE(names, expected);
    }

    void moveDeviceIgnoresInvalidIndices()
    {
        OnvifDeviceManager manager;
        manager.createNewDevice();
        manager.createNewDevice();
        OnvifDeviceManagerModel model(&manager);
        QSignalSpy moves(&model, &QAbstractItemModel::rowsMoved);
        manager.moveDevice(0, 0);
        manager.moveDevice(-1, 1);
        manager.moveDevice(0, 2);
        QCOMPARE(moves.count(), 0);
    }
};

QTEST_GUILESS_MAIN(OnvifDeviceManagerModelTest)
#include "onvifdevicemanagermodeltest.moc"
