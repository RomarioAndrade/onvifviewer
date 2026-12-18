# Copyright (C) 2018-2019 Casper Meijn <casper@meijn.net>
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>.
cmake_minimum_required(VERSION 3.7)

set(${PROJECT_NAME}_SRCS
    "main.cpp"
    "onvifdevice.cpp"
    "onvifdevicediscover.cpp"
    "onvifdevicemanager.cpp"
    "onvifdevicemanagermodel.cpp"
    "onvifrecorder.cpp"
    "recordingsmodel.cpp"
    "sdcardrecordingsmodel.cpp"
    "sdcardplayback.cpp"
    "sdcarddownloader.cpp"
    "onvifsnapshotdownloader.cpp"
    "onvifsnapshotviewer.cpp"
    "qml.qrc"
)

if(NOT ANDROID)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(MPV QUIET IMPORTED_TARGET mpv)
    endif()
endif()

if(MPV_FOUND)
    find_package(Qt6 6.4.0 REQUIRED NO_MODULE COMPONENTS OpenGL)
    list(APPEND ${PROJECT_NAME}_SRCS "mpvvideoitem.cpp")
endif()

ecm_setup_version(PROJECT VERSION_HEADER version.h)
add_executable(${PROJECT_NAME} ${${PROJECT_NAME}_SRCS} ${${PROJECT_NAME}_WSDL} ${${PROJECT_NAME}_BREEZE_ICONS})
if(WIN32)
    # Embeds desktop/ApplicationIcon.ico so Explorer and the taskbar show the app icon.
    target_sources(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/windows/onvifviewer.rc)
endif()

target_link_libraries(${PROJECT_NAME} Qt6::Core Qt6::Network Qt6::Svg Qt6::Quick Qt6::QuickControls2 KF6::CoreAddons KF6::Kirigami KF6::I18n KDSoap::kdsoap libOnvifConnect)
if(MPV_FOUND)
    target_link_libraries(${PROJECT_NAME} PkgConfig::MPV Qt6::OpenGL)
    target_compile_definitions(${PROJECT_NAME} PRIVATE WITH_MPV)
endif()
if(KF6XmlGui_FOUND)
    target_link_libraries(${PROJECT_NAME} KF6::XmlGui)
endif()

if(KDSoapWSDiscoveryClient_FOUND)
    target_link_libraries(${PROJECT_NAME} KDSoap::WSDiscoveryClient)
    add_definitions(-DWITH_KDSOAP_WSDISCOVERY_CLIENT)
endif()

install(TARGETS ${PROJECT_NAME} ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
