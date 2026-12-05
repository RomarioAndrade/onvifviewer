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
#include "onvifsnapshotviewer.h"

#include <QPainter>
#include <QPixmap>

OnvifSnapshotViewer::OnvifSnapshotViewer(QQuickItem* parent) :
    QQuickPaintedItem(parent)
{
}

OnvifSnapshotViewer::~OnvifSnapshotViewer()
{
    if (m_downloader) {
        m_downloader->setInterval(this, -1);
    }
}

void OnvifSnapshotViewer::paint(QPainter* painter)
{
    if (!m_downloader) {
        return;
    }
    const QPixmap& snapshot = m_downloader->snapshot();
    if (snapshot.isNull()) {
        return;
    }

    // Fit the snapshot inside the item, keeping its aspect ratio. A quarter
    // turn transposes the aspect ratio, so compute the final size first and
    // then draw the unrotated pixmap into the correspondingly swapped rect.
    const bool transposed = (m_displayRotation % 180) != 0;
    const qreal imageAspect = qreal(snapshot.width()) / snapshot.height();
    const qreal effectiveAspect = transposed ? 1.0 / imageAspect : imageAspect;

    qreal targetWidth = width();
    qreal targetHeight = targetWidth / effectiveAspect;
    if (targetHeight > height()) {
        targetHeight = height();
        targetWidth = targetHeight * effectiveAspect;
    }

    const qreal zoom = qMax(1.0, m_zoomFactor);
    const qreal drawWidth = (transposed ? targetHeight : targetWidth) * zoom;
    const qreal drawHeight = (transposed ? targetWidth : targetHeight) * zoom;
    // Only allow panning when the zoomed frame actually covers the view;
    // otherwise keep it centred so panning cannot reveal extra background.
    const qreal maxPanX = qMax(0.0, (targetWidth * zoom - width()) / 2.0);
    const qreal maxPanY = qMax(0.0, (targetHeight * zoom - height()) / 2.0);

    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->translate(width() / 2.0 + m_panX * maxPanX,
                       height() / 2.0 + m_panY * maxPanY);
    // Flips are applied after the rotation, mirroring the live stream where
    // the VideoOutput is mirrored in screen coordinates.
    painter->scale(m_flipHorizontal ? -1 : 1, m_flipVertical ? -1 : 1);
    painter->rotate(m_displayRotation);
    painter->drawPixmap(QRectF(-drawWidth / 2.0, -drawHeight / 2.0, drawWidth, drawHeight),
                        snapshot, QRectF(snapshot.rect()));
    painter->restore();
}

void OnvifSnapshotViewer::snapshotChanged(const QPixmap& snapshot)
{
    update();
    updateAspectRatio(snapshot);
    emit isSnapShotAvailableChanged();
}

qreal OnvifSnapshotViewer::aspectRatio() const
{
    return m_aspectRatio;
}

void OnvifSnapshotViewer::updateAspectRatio(const QPixmap& pixmap)
{
    qreal height = pixmap.height();
    qreal width = pixmap.width();
    updateAspectRatio(width / height);
}

void OnvifSnapshotViewer::updateAspectRatio(const qreal& aspectRatio)
{
    if (m_aspectRatio != aspectRatio) {
        m_aspectRatio = aspectRatio;
        emit aspectRatioChanged(m_aspectRatio);
    }
}

bool OnvifSnapshotViewer::isSnapShotAvailable() const
{
    return m_downloader && !m_downloader->snapshot().isNull();
}

int OnvifSnapshotViewer::displayRotation() const
{
    return m_displayRotation;
}

void OnvifSnapshotViewer::setDisplayRotation(int displayRotation)
{
    int normalized = ((displayRotation % 360) + 360) % 360;
    if (normalized % 90 != 0 || m_displayRotation == normalized) {
        return;
    }
    m_displayRotation = normalized;
    update();
    emit displayRotationChanged(m_displayRotation);
}

bool OnvifSnapshotViewer::flipHorizontal() const
{
    return m_flipHorizontal;
}

void OnvifSnapshotViewer::setFlipHorizontal(bool flipHorizontal)
{
    if (m_flipHorizontal == flipHorizontal) {
        return;
    }
    m_flipHorizontal = flipHorizontal;
    update();
    emit flipHorizontalChanged(m_flipHorizontal);
}

bool OnvifSnapshotViewer::flipVertical() const
{
    return m_flipVertical;
}

void OnvifSnapshotViewer::setFlipVertical(bool flipVertical)
{
    if (m_flipVertical == flipVertical) {
        return;
    }
    m_flipVertical = flipVertical;
    update();
    emit flipVerticalChanged(m_flipVertical);
}

qreal OnvifSnapshotViewer::zoomFactor() const
{
    return m_zoomFactor;
}

void OnvifSnapshotViewer::setZoomFactor(qreal zoomFactor)
{
    const qreal clamped = qBound(1.0, zoomFactor, 8.0);
    if (qFuzzyCompare(m_zoomFactor, clamped)) {
        return;
    }
    m_zoomFactor = clamped;
    update();
    emit zoomFactorChanged(m_zoomFactor);
}

qreal OnvifSnapshotViewer::panX() const
{
    return m_panX;
}

void OnvifSnapshotViewer::setPanX(qreal panX)
{
    const qreal clamped = qBound(-1.0, panX, 1.0);
    if (qFuzzyCompare(m_panX, clamped)) {
        return;
    }
    m_panX = clamped;
    update();
    emit panXChanged(m_panX);
}

qreal OnvifSnapshotViewer::panY() const
{
    return m_panY;
}

void OnvifSnapshotViewer::setPanY(qreal panY)
{
    const qreal clamped = qBound(-1.0, panY, 1.0);
    if (qFuzzyCompare(m_panY, clamped)) {
        return;
    }
    m_panY = clamped;
    update();
    emit panYChanged(m_panY);
}

int OnvifSnapshotViewer::interval() const
{
    return m_interval;
}

void OnvifSnapshotViewer::setInterval(int interval)
{
    m_interval = interval;
    if (m_downloader) {
        m_downloader->setInterval(this, m_interval);
    }
}

OnvifSnapshotDownloader* OnvifSnapshotViewer::downloader() const
{
    return m_downloader;
}

void OnvifSnapshotViewer::setDownloader(OnvifSnapshotDownloader* downloader)
{
    if (m_downloader) {
        m_downloader->setInterval(this, -1);
        disconnect(m_downloader, nullptr, this, nullptr);
    }
    m_downloader = downloader;
    if (m_downloader) {
        if (!m_downloader->snapshot().isNull()) {
            snapshotChanged(m_downloader->snapshot());
        }
        connect(m_downloader, &OnvifSnapshotDownloader::snapshotChanged, this, &OnvifSnapshotViewer::snapshotChanged);
        m_downloader->setInterval(this, m_interval);
    }
}
