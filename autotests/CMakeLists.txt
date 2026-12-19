# Copyright (C) 2018 Casper Meijn <casper@meijn.net>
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

add_test(NAME startup COMMAND onvifviewer --test startup)

find_package(Qt6 REQUIRED COMPONENTS Test Network)

foreach(_test onvifreportsanitizertest onvifprobetest sofiaconnectiontest onvifdeviceconnectiontest matroskamuxertest onvifreplayproxytest onvifprofilegtest)
    add_executable(${_test} ${_test}.cpp)
    target_link_libraries(${_test} libOnvifConnect Qt6::Test Qt6::Network)
    add_test(NAME ${_test} COMMAND ${_test})
endforeach()

# The recordings gallery model lives in the app, not the library.
add_executable(recordingsmodeltest recordingsmodeltest.cpp ../src/recordingsmodel.cpp)
target_include_directories(recordingsmodeltest PRIVATE ../src)
target_link_libraries(recordingsmodeltest Qt6::Test Qt6::Core)
add_test(NAME recordingsmodeltest COMMAND recordingsmodeltest)

# The SD card list's day/hour split; the model needs the device classes.
add_executable(sdcardrecordingsmodeltest sdcardrecordingsmodeltest.cpp
    ../src/sdcardrecordingsmodel.cpp ../src/onvifdevice.cpp ../src/onvifrecorder.cpp
    ../src/onvifsnapshotdownloader.cpp)
target_include_directories(sdcardrecordingsmodeltest PRIVATE ../src)
find_package(Qt6 REQUIRED COMPONENTS Gui)
target_link_libraries(sdcardrecordingsmodeltest libOnvifConnect Qt6::Test Qt6::Network Qt6::Gui)
add_test(NAME sdcardrecordingsmodeltest COMMAND sdcardrecordingsmodeltest)

# Camera reordering moves model rows instead of resetting the model.
add_executable(onvifdevicemanagermodeltest onvifdevicemanagermodeltest.cpp
    ../src/onvifdevicemanager.cpp ../src/onvifdevicemanagermodel.cpp
    ../src/onvifdevice.cpp ../src/onvifrecorder.cpp ../src/onvifsnapshotdownloader.cpp)
target_include_directories(onvifdevicemanagermodeltest PRIVATE ../src)
find_package(Qt6 REQUIRED COMPONENTS Qml)
target_link_libraries(onvifdevicemanagermodeltest libOnvifConnect Qt6::Test Qt6::Network Qt6::Gui Qt6::Qml)
if(KF6XmlGui_FOUND)
    target_link_libraries(onvifdevicemanagermodeltest KF6::XmlGui KF6::CoreAddons)
endif()
add_test(NAME onvifdevicemanagermodeltest COMMAND onvifdevicemanagermodeltest)
