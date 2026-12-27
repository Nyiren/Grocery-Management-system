#include <QApplication>
#include <QMessageBox>
#include <QPalette>
#include <QColor>

#include "databasemanager.h"
#include "loginwindow.h"
#include "mainwindow.h"

// Phase 3 entry point: login-gated GUI.
// Runs a login -> MainWindow loop so that logging out (which closes
// MainWindow) returns to the login screen instead of exiting the app.
// The very first run has no users yet, so DatabaseManager seeds a
// default admin/admin123 account (see ensureDefaultAdmin()).

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    // Force a light palette regardless of the OS theme. Without this, on a
    // system running Windows dark mode, Qt's default palette text color is
    // white — and since the stylesheet below never sets an explicit color
    // for ordinary QTableWidget cells, they were inheriting that white text
    // on a white background (unreadable). Setting the palette here (instead
    // of a blanket "color:" rule in the stylesheet) keeps per-item colors
    // like the red low-stock highlighting in refreshProductTable() working,
    // since a stylesheet-level item color rule would have overridden those.
    QPalette lightPalette = app.palette();
    lightPalette.setColor(QPalette::Window, QColor("#F3F4F6"));
    lightPalette.setColor(QPalette::WindowText, QColor("#1F2937"));
    lightPalette.setColor(QPalette::Base, Qt::white);
    lightPalette.setColor(QPalette::AlternateBase, QColor("#F0FDF4"));
    lightPalette.setColor(QPalette::Text, QColor("#1F2937"));
    lightPalette.setColor(QPalette::Button, QColor("#16A34A"));
    lightPalette.setColor(QPalette::ButtonText, Qt::white);
    lightPalette.setColor(QPalette::ToolTipBase, Qt::white);
    lightPalette.setColor(QPalette::ToolTipText, QColor("#1F2937"));
    app.setPalette(lightPalette);

    // App-wide color theme — a fresh green palette fitting a grocery store.
    // Sidebar buttons use objectName "sidebarButton" so they're styled
    // separately from ordinary buttons (see mainwindow.cpp).
    app.setStyleSheet(R"(
        QMainWindow, QDialog {
            background-color: #F3F4F6;
        }
        QWidget#sidebar {
            background-color: #14532D;
        }
        QLabel {
            color: #1F2937;
        }
        QPushButton {
            background-color: #16A34A;
            color: white;
            border: none;
            border-radius: 6px;
            padding: 8px 16px;
            font-weight: 600;
        }
        QPushButton:hover {
            background-color: #15803D;
        }
        QPushButton:pressed {
            background-color: #166534;
        }
        QPushButton:disabled {
            background-color: #9CA3AF;
        }
        QPushButton#sidebarButton {
            background-color: transparent;
            color: #D1FAE5;
            text-align: left;
            padding-left: 16px;
            border: none;
            border-radius: 0px;
            font-weight: 500;
        }
        QPushButton#sidebarButton:hover {
            background-color: #166534;
        }
        QPushButton#sidebarButton:checked {
            background-color: #22C55E;
            color: white;
            font-weight: 700;
        }
        QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QDateEdit, QTimeEdit {
            background-color: white;
            border: 1px solid #D1D5DB;
            border-radius: 4px;
            padding: 6px;
            color: #1F2937;
        }
        QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus,
        QDateEdit:focus, QTimeEdit:focus {
            border: 1px solid #16A34A;
        }
        QTableWidget {
            background-color: white;
            gridline-color: #E5E7EB;
            border: 1px solid #E5E7EB;
            border-radius: 6px;
            alternate-background-color: #F0FDF4;
        }
        QHeaderView::section {
            background-color: #DCFCE7;
            color: #14532D;
            padding: 6px;
            border: none;
            font-weight: 600;
        }
        QTableWidget::item:selected {
            background-color: #BBF7D0;
            color: #14532D;
        }
        QFrame[frameShape="6"] {
            background-color: white;
            border: 1px solid #E5E7EB;
            border-radius: 8px;
        }
    )");

    if (!DatabaseManager::instance().openDatabase("gms.db")) {
        QMessageBox::critical(nullptr, "Database Error",
                              "Could not open or initialize gms.db. The application will now close.");
        return 1;
    }

    while (true) {
        LoginWindow login;
        if (login.exec() != QDialog::Accepted)
            return 0; // user closed/cancelled the login dialog

        MainWindow window(login.loggedInUser());
        window.show();
        app.exec(); // returns when MainWindow closes (including via Logout)
        // loop back around to a fresh LoginWindow
    }
}