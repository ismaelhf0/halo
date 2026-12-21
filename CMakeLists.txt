cmake_minimum_required(VERSION 3.21)
project(halo VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs dnn videoio)
find_package(PkgConfig REQUIRED)
# PipeWire: Halo's camera as a node that Discord and browsers list.
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)

# The person-segmentation model: MediaPipe's selfie segmentation, landscape
# (Google, Apache-2.0, 250 KB), the one made for video calls: 256x144, so a
# 16:9 webcam frame isn't squashed, and about 3 ms a frame on one core. It
# is compiled into the binary, so the app runs with nothing to download at
# first start. It is fetched once into models/ and checked against its
# hash; it is not kept in git.
set(HALO_MODEL ${CMAKE_SOURCE_DIR}/models/selfie_segmentation_landscape.tflite)
set(HALO_MODEL_SHA256 a77d03f4659b9f6b6c1f5106947bf40e99d7655094b6527f214ea7d451106edd)
if(NOT EXISTS ${HALO_MODEL})
  message(STATUS "Downloading the person model")
  file(DOWNLOAD
    https://storage.googleapis.com/mediapipe-assets/selfie_segmentation_landscape.tflite
    ${HALO_MODEL} EXPECTED_HASH SHA256=${HALO_MODEL_SHA256} TLS_VERIFY ON STATUS model_status)
  list(GET model_status 0 model_code)
  if(NOT model_code EQUAL 0)
    file(REMOVE ${HALO_MODEL})
    message(FATAL_ERROR "Couldn't download the person model: ${model_status}")
  endif()
endif()
file(SHA256 ${HALO_MODEL} model_hash)
if(NOT model_hash STREQUAL HALO_MODEL_SHA256)
  message(FATAL_ERROR "models/selfie_segmentation_landscape.tflite doesn't match its hash; delete it to download it again")
endif()
file(WRITE ${CMAKE_BINARY_DIR}/model.qrc
  "<RCC><qresource prefix=\"/model\"><file alias=\"selfie.tflite\">${HALO_MODEL}</file></qresource></RCC>\n")
qt_add_big_resources(halo_model ${CMAKE_BINARY_DIR}/model.qrc)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB halo_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM halo_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(halo_core STATIC ${halo_sources})
target_include_directories(halo_core PUBLIC src)
target_link_libraries(halo_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus ${OpenCV_LIBS} PkgConfig::PIPEWIRE)
target_compile_options(halo_core PUBLIC -Wall -Wextra)
target_compile_definitions(halo_core PUBLIC HALO_VERSION="${PROJECT_VERSION}")

add_executable(halo src/main.cpp src/resources.qrc ${halo_model})
target_link_libraries(halo PRIVATE halo_core)

# The tests load the real Main.qml, so they carry the resources too. They
# never touch a camera, a loopback device or the model: the engine runs on
# fake sources, sinks and models.
enable_testing()
add_executable(halo_tests tests/halo_tests.cpp src/resources.qrc)
target_link_libraries(halo_tests PRIVATE halo_core Qt6::Test)
add_test(NAME halo_tests COMMAND halo_tests)
set_tests_properties(halo_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
add_executable(engine_tests tests/engine_tests.cpp)
target_link_libraries(engine_tests PRIVATE halo_core Qt6::Test)
add_test(NAME engine_tests COMMAND engine_tests)
set_tests_properties(engine_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS halo RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/halo.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# The unit names the installed binary, so it is written for the prefix:
# ~/.local/bin/halo for a local install, /usr/bin/halo for the package.
configure_file(share/halo.service.in ${CMAKE_BINARY_DIR}/halo.service @ONLY)
install(FILES ${CMAKE_BINARY_DIR}/halo.service DESTINATION ${CMAKE_INSTALL_DATADIR}/systemd/user)
install(FILES share/halo.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
# The Omarchy bar widget; `halo setup` copies it into the user's plugins.
install(DIRECTORY share/omarchy-plugin/ DESTINATION ${CMAKE_INSTALL_DATADIR}/halo/omarchy-plugin)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/halo)
