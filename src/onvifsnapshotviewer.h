/* Copyright (C) 2018 Casper Meijn <casper@meijn.net>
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
#ifndef ONVIFSNAPSHOTVIEWER_H
#define ONVIFSNAPSHOTVIEWER_H

#include "onvifsnapshotdownloader.h"
#include <QQuickPaintedItem>

class QPainter;

class OnvifSnapshotViewer : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(OnvifSnapshotDownloader* downloader READ downloader WRITE setDownloader)
    Q_PROPERTY(int interval READ interval WRITE setInterval)
    Q_PROPERTY(qreal aspectRatio READ aspectRatio NOTIFY aspectRatioChanged)
    Q_PROPERTY(bool isSnapShotAvailable READ isSnapShotAvailable NOTIFY isSnapShotAvailableChanged)
    // Display correction, kept in sync with the live stream so a rotated or
    // flipped camera looks the same whether it shows video or a snapshot.
    Q_PROPERTY(int displayRotation READ displayRotation WRITE setDisplayRotation NOTIFY displayRotationChanged)
    Q_PROPERTY(bool flipHorizontal READ flipHorizontal WRITE setFlipHorizontal NOTIFY flipHorizontalChanged)
    Q_PROPERTY(bool flipVertical READ flipVertical WRITE setFlipVertical NOTIFY flipVerticalChanged)
    Q_PROPERTY(qreal zoomFactor READ zoomFactor WRITE setZoomFactor NOTIFY zoomFactorChanged)
    Q_PROPERTY(qreal panX READ panX WRITE setPanX NOTIFY panXChanged)
    Q_PROPERTY(qreal panY READ panY WRITE setPanY NOTIFY panYChanged)
public:
    OnvifSnapshotViewer(QQuickItem* parent = Q_NULLPTR);
    virtual ~OnvifSnapshotViewer();

    OnvifSnapshotDownloader* downloader() const;
    void setDownloader(OnvifSnapshotDownloader* downloader);

    int interval() const;
    void setInterval(int interval);

    qreal aspectRatio() const;

    bool isSnapShotAvailable() const;

    int displayRotation() const;
    void setDisplayRotation(int displayRotation);

    bool flipHorizontal() const;
    void setFlipHorizontal(bool flipHorizontal);

    bool flipVertical() const;
    void setFlipVertical(bool flipVertical);

    qreal zoomFactor() const;
    void setZoomFactor(qreal zoomFactor);

    qreal panX() const;
    void setPanX(qreal panX);

    qreal panY() const;
    void setPanY(qreal panY);

signals:
    void aspectRatioChanged(const qreal& aspectRatio);
    void isSnapShotAvailableChanged();
    void displayRotationChanged(int displayRotation);
    void flipHorizontalChanged(bool flipHorizontal);
    void flipVerticalChanged(bool flipVertical);
    void zoomFactorChanged(qreal zoomFactor);
    void panXChanged(qreal panX);
    void panYChanged(qreal panY);

protected:
    virtual void paint(QPainter* painter) Q_DECL_OVERRIDE;

private slots:
    void snapshotChanged(const QPixmap& snapshot);

private:
    void updateAspectRatio(const QPixmap& pixmap);
    void updateAspectRatio(const qreal& aspectRatio);

private:
    QPointer<OnvifSnapshotDownloader> m_downloader;
    int m_interval = 1000;
    qreal m_aspectRatio = 2;
    int m_displayRotation = 0;
    bool m_flipHorizontal = false;
    bool m_flipVertical = false;
    qreal m_zoomFactor = 1.0;
    qreal m_panX = 0.0;
    qreal m_panY = 0.0;
};

#endif // ONVIFSNAPSHOTVIEWER_H
