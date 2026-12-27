#include "loginwindow.h"
#include "databasemanager.h"

#include <QVBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QLabel>
#include <QAction>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace {

// Draws a cart carrying grocery items (apple, bread, bottle, leafy
// greens) with a small ascending bar-chart accent inside, in green on
// the login dialog's light background — the sidebar draws the same
// design in white-on-dark-green (see mainwindow.cpp's buildSidebar()).
QPixmap buildLoginLogo()
{
    QPixmap pixmap(160, 160); // rendered at 2x so it stays crisp on high-DPI screens
    pixmap.fill(Qt::transparent);
    {
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(1.6, 1.6); // draw in a convenient 0-100 coordinate space

        const QColor cartColor("#16A34A");
        const QColor barColor(Qt::white); // pops against the green cart

        // ---- Grocery items peeking over the cart's rim ----
        auto drawRotatedEllipse = [&painter](QPointF center, double rx, double ry, double degrees) {
            painter.save();
            painter.translate(center);
            painter.rotate(degrees);
            painter.drawEllipse(QRectF(-rx, -ry, rx * 2, ry * 2));
            painter.restore();
        };

        // Apple.
        painter.setPen(QPen(QColor("#991B1B"), 1));
        painter.setBrush(QColor("#DC2626"));
        painter.drawEllipse(QPointF(30, 15), 8, 8);
        painter.setPen(QPen(QColor("#78350F"), 2, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(30, 7), QPointF(33, 3));
        painter.setPen(Qt::NoPen);
        painter.setBrush(cartColor);
        drawRotatedEllipse(QPointF(36, 6), 4, 2, -25);

        // Bread loaf.
        painter.setPen(QPen(QColor("#B45309"), 1));
        painter.setBrush(QColor("#F59E0B"));
        painter.drawRoundedRect(QRectF(44, 8, 24, 14), 5, 5);
        painter.setPen(QPen(QColor("#B45309"), 1.5));
        painter.drawLine(QPointF(49, 10), QPointF(53, 20));
        painter.drawLine(QPointF(56, 8), QPointF(60, 20));
        painter.drawLine(QPointF(63, 10), QPointF(67, 20));

        // Bottle.
        painter.setPen(QPen(QColor("#93C5FD"), 1));
        painter.setBrush(QColor("#DBEAFE"));
        painter.drawRoundedRect(QRectF(74, 10, 10, 16), 2, 2);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#2563EB"));
        painter.drawRoundedRect(QRectF(76.5, 3, 5, 6), 1, 1);

        // Leafy greens.
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#22C55E"));
        drawRotatedEllipse(QPointF(90, 10), 4, 2.2, -20);
        drawRotatedEllipse(QPointF(93, 15), 3.5, 2, 20);

        // ---- Cart ----
        QPainterPath handle;
        handle.moveTo(18, 30);
        handle.lineTo(28, 30);
        handle.lineTo(35, 42);
        painter.setPen(QPen(cartColor, 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(handle);

        QPolygonF body;
        body << QPointF(28, 42) << QPointF(90, 42) << QPointF(78, 74) << QPointF(42, 74);
        painter.setPen(Qt::NoPen);
        painter.setBrush(cartColor);
        painter.drawPolygon(body);

        // Small ascending bar chart inside the cart — the "growth /
        // management" accent, bottom-aligned within the cart body.
        painter.setBrush(barColor);
        painter.drawRect(QRectF(46, 62, 5, 6));
        painter.drawRect(QRectF(54, 58, 5, 10));
        painter.drawRect(QRectF(62, 54, 5, 14));
        painter.drawRect(QRectF(70, 50, 5, 18));

        painter.setPen(QPen(cartColor, 4, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(50, 80), QPointF(74, 80));

        painter.setPen(Qt::NoPen);
        painter.setBrush(cartColor);
        painter.drawEllipse(QPointF(54, 90), 6, 6);
        painter.drawEllipse(QPointF(72, 90), 6, 6);
    }
    pixmap.setDevicePixelRatio(2.0); // displays at an 80x80 logical size
    return pixmap;
}

// A simple eye / eye-with-a-slash icon for the password field's
// show/hide toggle, drawn the same way as the logo (no image assets).
QIcon eyeIcon(bool passwordVisible)
{
    QPixmap pixmap(48, 48);
    pixmap.fill(Qt::transparent);
    {
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(0.48, 0.48); // draw in a convenient 0-100 coordinate space

        const QColor iconColor("#6B7280");

        QPainterPath eye;
        eye.moveTo(8, 50);
        eye.quadTo(50, 8, 92, 50);
        eye.quadTo(50, 92, 8, 50);
        painter.setPen(QPen(iconColor, 6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(eye);

        painter.setPen(Qt::NoPen);
        painter.setBrush(iconColor);
        painter.drawEllipse(QPointF(50, 50), 12, 12);

        if (!passwordVisible) {
            // Slash through the eye when the password is currently hidden
            // (i.e. this icon represents the "click to show" action).
            painter.setPen(QPen(iconColor, 6, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(14, 14), QPointF(86, 86));
        }
    }
    pixmap.setDevicePixelRatio(2.0);
    return QIcon(pixmap);
}

} // namespace

LoginWindow::LoginWindow(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle("GMS — Sign In");
    setFixedWidth(380);
    setStyleSheet(
        "QDialog { background-color: #F0FDF4; }"
        "QLabel#loginTitle { font-size: 20px; font-weight: bold; color: #14532D; }"
        "QLabel#loginSubtitle { font-size: 12px; color: #15803D; }"
        "QLabel#fieldLabel { font-size: 12px; font-weight: 600; color: #14532D; }"
        );

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(36, 32, 36, 32);
    mainLayout->setSpacing(4);

    // ---- Branding: logo + app name ----
    auto *logoLabel = new QLabel(this);
    logoLabel->setPixmap(buildLoginLogo());
    logoLabel->setAlignment(Qt::AlignCenter);
    mainLayout->addWidget(logoLabel);
    mainLayout->addSpacing(8);

    auto *title = new QLabel("Grocery Management System", this);
    title->setObjectName("loginTitle");
    title->setAlignment(Qt::AlignCenter);
    title->setWordWrap(true);
    mainLayout->addWidget(title);

    auto *subtitle = new QLabel("Sign in to continue", this);
    subtitle->setObjectName("loginSubtitle");
    subtitle->setAlignment(Qt::AlignCenter);
    mainLayout->addWidget(subtitle);
    mainLayout->addSpacing(22);

    // ---- Username ----
    auto *usernameLabel = new QLabel("Username", this);
    usernameLabel->setObjectName("fieldLabel");
    mainLayout->addWidget(usernameLabel);

    m_usernameEdit = new QLineEdit(this);
    m_usernameEdit->setPlaceholderText("Enter your username");
    m_usernameEdit->setMinimumHeight(38);
    mainLayout->addWidget(m_usernameEdit);
    mainLayout->addSpacing(14);

    // ---- Password, with a show/hide toggle embedded in the field ----
    auto *passwordLabel = new QLabel("Password", this);
    passwordLabel->setObjectName("fieldLabel");
    mainLayout->addWidget(passwordLabel);

    m_passwordEdit = new QLineEdit(this);
    m_passwordEdit->setPlaceholderText("Enter your password");
    m_passwordEdit->setEchoMode(QLineEdit::Password);
    m_passwordEdit->setMinimumHeight(38);

    m_togglePasswordAction = m_passwordEdit->addAction(eyeIcon(false), QLineEdit::TrailingPosition);
    m_togglePasswordAction->setToolTip("Show password");
    connect(m_togglePasswordAction, &QAction::triggered, this, &LoginWindow::onTogglePasswordVisibility);

    mainLayout->addWidget(m_passwordEdit);
    mainLayout->addSpacing(6);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setStyleSheet("color: #DC2626; font-size: 12px;");
    m_errorLabel->setWordWrap(true);
    m_errorLabel->hide();
    mainLayout->addWidget(m_errorLabel);
    mainLayout->addSpacing(12);

    auto *loginBtn = new QPushButton("Sign In", this);
    loginBtn->setMinimumHeight(40);
    loginBtn->setDefault(true); // Enter key triggers this
    connect(loginBtn, &QPushButton::clicked, this, &LoginWindow::onLoginClicked);
    mainLayout->addWidget(loginBtn);

    // Also submit on Enter from either field, not just when the button has focus.
    connect(m_usernameEdit, &QLineEdit::returnPressed, this, &LoginWindow::onLoginClicked);
    connect(m_passwordEdit, &QLineEdit::returnPressed, this, &LoginWindow::onLoginClicked);
}

void LoginWindow::onTogglePasswordVisibility()
{
    m_passwordVisible = !m_passwordVisible;
    m_passwordEdit->setEchoMode(m_passwordVisible ? QLineEdit::Normal : QLineEdit::Password);
    m_togglePasswordAction->setIcon(eyeIcon(m_passwordVisible));
    m_togglePasswordAction->setToolTip(m_passwordVisible ? "Hide password" : "Show password");
}

void LoginWindow::onLoginClicked()
{
    const QString username = m_usernameEdit->text().trimmed();
    const QString password = m_passwordEdit->text();

    if (username.isEmpty() || password.isEmpty()) {
        m_errorLabel->setText("Enter both username and password.");
        m_errorLabel->show();
        return;
    }

    const QVariantMap user = DatabaseManager::instance().verifyLogin(username, password);

    if (user.isEmpty()) {
        m_errorLabel->setText("Incorrect username or password.");
        m_errorLabel->show();
        m_passwordEdit->clear();
        m_passwordEdit->setFocus();
        return;
    }

    m_loggedInUser = user;
    accept(); // closes the dialog with QDialog::Accepted
}