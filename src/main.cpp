/* Copyright (C) 2018-2019 Casper Meijn <casper@meijn.net>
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
#include <KAboutData>
#include <KLocalizedContext>
#include <KLocalizedString>
#include <QCommandLineParser>
#include <QDebug>
#include <QApplication>
#include <QIcon>
#include <QLoggingCategory>
#include <QStringList>
#include <QTimer>
#include <QQmlApplicationEngine>
#include <QQmlFileSelector>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <clocale>
#include "onvifdevicediscover.h"
#include "onvifdevicemanager.h"
#include "onvifdevicemanagermodel.h"
#include "onvifdevice.h"
#include "onvifdeviceinformation.h"
#include "onvifprobe.h"
#include "onvifsnapshotdownloader.h"
#include "onvifsnapshotviewer.h"
#include "recordingsmodel.h"
#include "sdcarddownloader.h"
#include "sdcardplayback.h"
#include "sdcardrecordingsmodel.h"
#ifdef WITH_MPV
#include "mpvvideoitem.h"
#endif
#include "version.h"

Q_DECL_EXPORT int main(int argc, char* argv[])
{
    // Qt's FFmpeg backend can crash (segfault) when VAAPI hardware HEVC
    // decoding fails: it tries to map an invalid GPU surface. Default to
    // software decoding to avoid those crashes. A user who knows their GPU
    // is fine can re-enable it by setting the env var to e.g. "vaapi".
    if (qEnvironmentVariableIsEmpty("QT_FFMPEG_DECODING_HW_DEVICE_TYPES")) {
        qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", QByteArray());
    }

    // Many cameras (XMEye/Xiongmai in particular) pad their JPEG snapshots
    // with a few bytes before the end marker. The image decodes perfectly, but
    // Qt logs "Corrupt JPEG data: N extraneous bytes before marker 0xd9" for
    // every snapshot, i.e. up to several lines per second per camera. Only
    // those decoder warnings are hidden; QT_LOGGING_RULES can bring them back.
    QLoggingCategory::setFilterRules(QStringLiteral("qt.gui.imageio.jpeg.warning=false"));

    QApplication app(argc, argv);

#ifdef WITH_MPV
    // libmpv requires a locale-independent decimal separator. QApplication
    // has already initialized the process locale at this point, so override
    // only numeric parsing. QLocale remains available to the UI.
    std::setlocale(LC_NUMERIC, "C");

    // QQuickFramebufferObject and libmpv's render API share an OpenGL context.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
#endif

    // Use the KDE desktop style for QtQuick Controls, which Kirigami expects.
    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE")) {
        QQuickStyle::setStyle(QStringLiteral("org.kde.desktop"));
    }

    QIcon::setFallbackThemeName("breeze");

    KLocalizedString::setApplicationDomain("onvifviewer");
    QCoreApplication::setOrganizationName("CasperMeijn");
    QCoreApplication::setOrganizationDomain("meijn.net");
    QCoreApplication::setApplicationName("ONVIFViewer");
    QCoreApplication::setApplicationVersion(onvifviewer_VERSION_STRING);
    // Prefer the installed icon (it may be themed), but fall back to the copy
    // built into the binary: without it the window has no icon when the app
    // runs from the build directory or on Windows, where no theme has it.
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("net.meijn.onvifviewer"),
                                       QIcon(QStringLiteral(":/icons/net.meijn.onvifviewer.svg"))));

    KAboutData about("onvifviewer", i18n("ONVIFViewer"), onvifviewer_VERSION_STRING,
                     i18n("View and control network cameras using the ONVIF protocol"),
                     KAboutLicense::GPL_V3,
                     QStringLiteral("Copyright (C) 2018-2019 Casper Meijn\nCopyright (C) 2026 Romário Andrade"),
                     i18n("This is a fork of ONVIFViewer, ported to Qt 6 / KDE Frameworks 6 "
                          "and extended with camera discovery, PTZ control, recording and "
                          "support for cameras that don't fully comply with the ONVIF "
                          "specification. All credit for the original application goes to "
                          "Casper Meijn (https://gitlab.com/caspermeijn/onvifviewer)."),
                     "https://github.com/RomarioAndrade/onvifviewer",
                     "https://github.com/RomarioAndrade/onvifviewer/issues");
    about.setTranslator(i18nc("NAME OF TRANSLATORS", "Your names"),
                        i18nc("EMAIL OF TRANSLATORS", "Your emails"));
    about.setOrganizationDomain("meijn.net");
    about.setDesktopFileName("net.meijn.onvifviewer");
    //TODO: setProgramLogo is needed, because Kirigami doesn't show the QApplication::windowIcon
    about.setProgramLogo(app.windowIcon());  
    about.addAuthor(QStringLiteral("Romário Andrade"), i18n("Maintainer (Qt 6 / KF6 port)"),
                    QString(), QStringLiteral("https://github.com/RomarioAndrade"));
    about.addAuthor(QStringLiteral("Casper Meijn"), i18n("Original author"),
                    QStringLiteral("casper@meijn.net"));
    KAboutData::setApplicationData(about);

    QCommandLineParser commandLineParser;
    commandLineParser.setApplicationDescription(i18n("View and control network cameras using the ONVIF protocol"));
    commandLineParser.addHelpOption();
    commandLineParser.addVersionOption();
    commandLineParser.addOption({"test", "test description", "test_name"});
    commandLineParser.process(app);

    OnvifDeviceManager deviceManager;
    deviceManager.loadDevices();

    OnvifDeviceManagerModel deviceManagerModel(&deviceManager);

    qmlRegisterType<OnvifDevice> ("net.meijn.onvifviewer", 1, 0, "OnvifDevice");
    qmlRegisterType<OnvifDeviceInformation> ("net.meijn.onvifviewer", 1, 0, "OnvifDeviceInformation");
    qmlRegisterType<OnvifSnapshotDownloader> ("net.meijn.onvifviewer", 1, 0, "OnvifSnapshotDownloader");
    qmlRegisterType<OnvifSnapshotViewer> ("net.meijn.onvifviewer", 1, 0, "OnvifSnapshotViewer");
    qmlRegisterType<OnvifProbe> ("net.meijn.onvifviewer", 1, 0, "OnvifProbe");
    qmlRegisterType<RecordingsModel> ("net.meijn.onvifviewer", 1, 0, "RecordingsModel");
    qmlRegisterType<SdCardRecordingsModel> ("net.meijn.onvifviewer", 1, 0, "SdCardRecordingsModel");
    qmlRegisterType<SdCardPlayback> ("net.meijn.onvifviewer", 1, 0, "SdCardPlayback");
    // One queue for the whole app, so downloads go on while browsing elsewhere.
    SdCardDownloader sdCardDownloader;
#ifdef WITH_MPV
    qmlRegisterType<MpvVideoItem> ("net.meijn.onvifviewer", 1, 0, "MpvVideo");
#endif

    OnvifDeviceDiscover deviceDiscover;
    deviceDiscover.start();
    qmlRegisterType<OnvifDeviceDiscover> ("net.meijn.onvifviewer", 1, 0, "OnvifDeviceDiscover");

    QQmlApplicationEngine engine;
    QQmlFileSelector* selector = new QQmlFileSelector(&engine);
#ifdef WITH_QTAV
    selector->setExtraSelectors(QStringList() << "qtav");
#else
    Q_UNUSED(selector);
#endif
    KLocalizedContext localizedContext;
    engine.rootContext()->setContextObject(&localizedContext);
    engine.rootContext()->setContextProperty("deviceManagerModel", &deviceManagerModel);
    engine.rootContext()->setContextProperty("deviceManager", &deviceManager);
    engine.rootContext()->setContextProperty("deviceDiscover", &deviceDiscover);
    engine.rootContext()->setContextProperty("sdCardDownloader", &sdCardDownloader);
    engine.rootContext()->setContextProperty("mpvAvailable",
#ifdef WITH_MPV
                                             true
#else
                                             false
#endif
    );
    engine.rootContext()->setContextProperty(QStringLiteral("onvifviewerAboutData"), QVariant::fromValue(KAboutData::applicationData()));

    engine.load(QUrl(QStringLiteral("qrc:/main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return 12;
    }

    if (commandLineParser.isSet("test")) {
        QString testOption = commandLineParser.value("test");
        if (testOption == "startup") {
            qDebug() << "Startup test activated, therefore the application will close automatically";
            QTimer::singleShot(0, &app, &QGuiApplication::quit);
        } else {
            qFatal("Invalid test selected");
        }
    }

    if (!commandLineParser.positionalArguments().isEmpty()) {
        auto url = QUrl(commandLineParser.positionalArguments().constFirst());
        if (url.isValid()) {
            OnvifDevice* device = deviceManager.createNewDevice();
            device->initByUrl(url);
            device->connectToDevice();
            QVariant variantDevice = QVariant::fromValue<OnvifDevice*> (device);
            engine.rootObjects().constFirst()->setProperty("previewDevice", variantDevice);
        }
    }

    return QApplication::exec();
}
