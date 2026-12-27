cmake_minimum_required(VERSION 3.16)
project(GMS3 VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Qt's moc/uic/rcc need these on for classes using Q_OBJECT and for .qrc files.
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Sql Widgets PrintSupport)

set(PROJECT_SOURCES
    main.cpp
    databasemanager.cpp
    databasemanager.h
    loginwindow.cpp
    loginwindow.h
    mainwindow.cpp
    mainwindow.h
    resources.qrc
)

add_executable(GMS3 ${PROJECT_SOURCES})

target_link_libraries(GMS3 PRIVATE
    Qt6::Core
    Qt6::Sql
    Qt6::Widgets
    Qt6::PrintSupport
)
