#include "mainwindow.h"
#include "databasemanager.h"

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QHeaderView>
#include <QLineEdit>
#include <QComboBox>
#include <QDateEdit>
#include <QTimeEdit>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QLabel>
#include <QFrame>
#include <QMessageBox>
#include <QCheckBox>
#include <QInputDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDate>
#include <QTime>
#include <QFileDialog>
#include <QTextStream>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QScrollArea>
#include <QGridLayout>
#include <QVector>
#include <QPrinter>
#include <QPrintDialog>
#include <QTextDocument>
#include <QFont>
#include <QPixmap>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QDateTime>
#include <QProgressBar>
#include <QLinearGradient>
#include <QApplication>
#include <QPalette>
#include <QRegularExpression>
#include <QEvent>
#include <cmath>
#include <algorithm>

// True while the Dark appearance is active. The hand-painted charts read
// this because stylesheets cannot reach their QPainter colours.
static bool g_darkTheme = false;

// Currency symbol from Settings (falls back to "K").
static QString currencySymbol()
{
    const QString symbol = DatabaseManager::instance().getSetting("currency_symbol", "K").trimmed();
    return symbol.isEmpty() ? QString("K") : symbol;
}

// Expiry-watch settings (Settings page): how many days ahead to warn, and
// the markdown suggested when an item is within 7 / 3 days of expiry.
static int expiryWarnDays()
{
    return std::max(1, DatabaseManager::instance().getSetting("expiry_warn_days", "30").toInt());
}

// Smart-restock settings: how many days of sales history to average, and
// how many days of stock a suggested order should cover.
static int restockLookbackDays()
{
    return std::max(1, DatabaseManager::instance().getSetting("restock_lookback_days", "30").toInt());
}

static int restockCoverDays()
{
    return std::max(1, DatabaseManager::instance().getSetting("restock_cover_days", "14").toInt());
}

// Mobile money channels need a transaction ID so payments can be matched to
// the phone statement later.
static bool isMobileMoney(const QString &method)
{
    return method == "Airtel Money" || method == "MTN Money" || method == "Zamtel Money";
}

// Asks for the transaction ID. Returns an empty string if cancelled. Warns if
// the same ID has already been recorded.
static QString askMobileMoneyReference(QWidget *parent, const QString &method, double amount)
{
    for (;;) {
        bool ok = false;
        const QString ref = QInputDialog::getText(
            parent, method + " payment",
            QString("Enter the %1 transaction ID for %2 %3\n(from the confirmation SMS):")
                .arg(method, currencySymbol()).arg(amount, 0, 'f', 2),
            QLineEdit::Normal, QString(), &ok).trimmed().toUpper();
        if (!ok)
            return QString();
        if (ref.isEmpty()) {
            QMessageBox::warning(parent, "Transaction ID required",
                                 "Enter the transaction ID, or cancel and choose another payment method.");
            continue;
        }

        const QVariantMap existing = DatabaseManager::instance().findPaymentByReference(ref);
        if (!existing.isEmpty()) {
            const auto choice = QMessageBox::question(
                parent, "Transaction ID already used",
                QString("The ID %1 was already recorded for %2 #%3 on %4.\n"
                        "One mobile money payment should not be used twice.\n\nUse it anyway?")
                    .arg(ref, existing.value("kind").toString(),
                         existing.value("id").toString(), existing.value("date").toString()),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (choice != QMessageBox::Yes)
                continue;
        }
        return ref;
    }
}

static double suggestedMarkdownPercent(int daysLeft)
{
    if (daysLeft < 0)
        return 0.0; // expired: shouldn't be sold at all
    if (daysLeft <= 3)
        return DatabaseManager::instance().getSetting("markdown_percent_3days", "40").toDouble();
    if (daysLeft <= 7)
        return DatabaseManager::instance().getSetting("markdown_percent_7days", "20").toDouble();
    return 0.0;
}

// ---------------------------------------------------------------------
// Dashboard chart widgets
// ---------------------------------------------------------------------
// Small, self-contained QPainter-drawn charts (no Qt Charts module, so
// no CMakeLists change is needed) used by the Dashboard page below.
// Plain QWidget subclasses — no Q_OBJECT/signals of their own, so no
// extra MOC setup is required.

// A line chart with a soft gradient fill beneath the line, y-axis grid
// lines with K-formatted labels, and x-axis category labels.
class LineChartWidget : public QWidget
{
public:
    explicit LineChartWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumHeight(230);
    }

    void setData(const QVector<double> &values, const QVector<QString> &labels)
    {
        m_values = values;
        m_labels = labels;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        if (m_values.isEmpty()) {
            painter.setPen(QColor("#9CA3AF"));
            painter.drawText(rect(), Qt::AlignCenter, "No data for this period");
            return;
        }

        double maxValue = 0.0;
        for (double v : m_values)
            maxValue = std::max(maxValue, v);
        const double niceMax = niceAxisMax(maxValue);

        const double leftMargin = 58;
        const double rightMargin = 14;
        const double topMargin = 10;
        const double bottomMargin = 26;
        const QRectF plotRect(leftMargin, topMargin,
                              width() - leftMargin - rightMargin,
                              height() - topMargin - bottomMargin);

        // Grid lines + y-axis labels (0, 1/4, 1/2, 3/4, max).
        QFont axisFont = painter.font();
        axisFont.setPointSize(std::max(7, axisFont.pointSize() - 2));
        painter.setFont(axisFont);

        for (int i = 0; i <= 4; ++i) {
            const double y = plotRect.bottom() - (plotRect.height() * i / 4.0);
            painter.setPen(QColor(g_darkTheme ? "#334155" : "#F3F4F6"));
            painter.drawLine(QPointF(plotRect.left(), y), QPointF(plotRect.right(), y));

            const double value = niceMax * i / 4.0;
            painter.setPen(QColor("#9CA3AF"));
            const QRectF labelRect(0, y - 8, leftMargin - 8, 16);
            painter.drawText(labelRect, Qt::AlignRight | Qt::AlignVCenter, QString(currencySymbol() + " %1").arg(value, 0, 'f', 0));
        }

        // Build the point list.
        QVector<QPointF> points;
        const int n = m_values.size();
        for (int i = 0; i < n; ++i) {
            const double x = n > 1
                                 ? plotRect.left() + plotRect.width() * i / double(n - 1)
                                 : plotRect.center().x();
            const double ratio = niceMax > 0 ? (m_values.at(i) / niceMax) : 0.0;
            const double y = plotRect.bottom() - plotRect.height() * ratio;
            points.append(QPointF(x, y));
        }

        // Soft gradient fill beneath the line.
        QPainterPath fillPath;
        fillPath.moveTo(points.first().x(), plotRect.bottom());
        for (const auto &p : points)
            fillPath.lineTo(p);
        fillPath.lineTo(points.last().x(), plotRect.bottom());
        fillPath.closeSubpath();

        QLinearGradient gradient(0, plotRect.top(), 0, plotRect.bottom());
        gradient.setColorAt(0.0, QColor(22, 163, 74, 90));
        gradient.setColorAt(1.0, QColor(22, 163, 74, 0));
        painter.setPen(Qt::NoPen);
        painter.setBrush(gradient);
        painter.drawPath(fillPath);

        // The line itself.
        QPainterPath linePath;
        linePath.moveTo(points.first());
        for (int i = 1; i < points.size(); ++i)
            linePath.lineTo(points.at(i));
        painter.setPen(QPen(QColor("#16A34A"), 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(linePath);

        // Data point markers — only when there aren't too many to stay legible.
        if (n <= 12) {
            painter.setPen(QPen(QColor("#16A34A"), 2));
            painter.setBrush(Qt::white);
            for (const auto &p : points)
                painter.drawEllipse(p, 3.5, 3.5);
        }

        // X-axis labels — thinned out so long ranges (a month, a year)
        // don't cram overlapping text along the bottom.
        painter.setPen(QColor("#6B7280"));
        const int step = std::max(1, int(std::ceil(n / 7.0)));
        for (int i = 0; i < n; i += step) {
            const QRectF labelRect(points.at(i).x() - 20, plotRect.bottom() + 4, 40, 18);
            painter.drawText(labelRect, Qt::AlignCenter, m_labels.value(i));
        }
    }

private:
    static double niceAxisMax(double rawMax)
    {
        if (rawMax <= 0)
            return 100.0;
        const double target = rawMax * 1.15;
        const double magnitude = std::pow(10.0, std::floor(std::log10(target)));
        const double residual = target / magnitude;
        double niceResidual;
        if (residual > 5) niceResidual = 10;
        else if (residual > 2) niceResidual = 5;
        else if (residual > 1) niceResidual = 2;
        else niceResidual = 1;
        return niceResidual * magnitude;
    }

    QVector<double> m_values;
    QVector<QString> m_labels;
};

// A donut chart with a centered two-line title (big value + small label
// beneath it). Legend rows are built separately by the caller — plain
// widgets lay out more predictably than text drawn inside the chart.
class DonutChartWidget : public QWidget
{
public:
    struct Segment { QString label; double value; QColor color; };

    explicit DonutChartWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumSize(140, 140);
    }

    void setSegments(const QVector<Segment> &segments, const QString &centerValue, const QString &centerLabel)
    {
        m_segments = segments;
        m_centerValue = centerValue;
        m_centerLabel = centerLabel;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const int side = std::min(width(), height()) - 4;
        const QRectF rect((width() - side) / 2.0, (height() - side) / 2.0, side, side);
        const qreal thickness = side * 0.22;
        const QRectF arcRect = rect.adjusted(thickness / 2, thickness / 2, -thickness / 2, -thickness / 2);

        double total = 0.0;
        for (const auto &seg : m_segments)
            total += seg.value;

        if (total <= 0 || m_segments.isEmpty()) {
            painter.setPen(QPen(QColor(g_darkTheme ? "#334155" : "#F3F4F6"), thickness));
            painter.drawEllipse(arcRect);
        } else {
            qreal startAngle = 90.0 * 16;
            for (const auto &seg : m_segments) {
                const qreal span = -(seg.value / total) * 360.0 * 16;
                painter.setPen(QPen(seg.color, thickness, Qt::SolidLine, Qt::FlatCap));
                painter.drawArc(arcRect, int(startAngle), int(span));
                startAngle += span;
            }
        }

        QFont valueFont = painter.font();
        valueFont.setBold(true);
        valueFont.setPointSize(valueFont.pointSize() + 2);
        painter.setFont(valueFont);
        painter.setPen(QColor(g_darkTheme ? "#4ADE80" : "#14532D"));
        const QRectF valueRect(rect.left(), rect.center().y() - 18, rect.width(), 20);
        painter.drawText(valueRect, Qt::AlignCenter, m_centerValue);

        QFont labelFont = painter.font();
        labelFont.setBold(false);
        labelFont.setPointSize(std::max(7, labelFont.pointSize() - 3));
        painter.setFont(labelFont);
        painter.setPen(QColor("#6B7280"));
        const QRectF labelRect(rect.left(), rect.center().y() + 2, rect.width(), 16);
        painter.drawText(labelRect, Qt::AlignCenter, m_centerLabel);
    }

private:
    QVector<Segment> m_segments;
    QString m_centerValue;
    QString m_centerLabel;
};

namespace {
// Sidebar modules, in display order.
// iconFile refers to resources bundled under the ":/icons/" prefix in
// resources.qrc (see the icon system already set up for this project).
// pageIndex must match the order pages are added to the QStackedWidget
// in MainWindow::buildPages(). Logout uses pageIndex = -1 (no page).
struct SidebarEntry { QString label; QString iconFile; int pageIndex; };

// Recolors an icon's opaque pixels to solid white while keeping its
// original alpha (shape/transparency) intact. Used so the sidebar's
// bundled PNG icons (dashboard.png, inventory.png, ...) — which aren't
// pre-colored white — always render white regardless of their source
// color, without needing to re-export or replace the actual image files.
QIcon whiteTintedIcon(const QString &resourcePath)
{
    QPixmap source(resourcePath);
    if (source.isNull())
        return QIcon();

    QPixmap tinted(source.size());
    tinted.fill(Qt::transparent);

    QPainter painter(&tinted);
    painter.drawPixmap(0, 0, source);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(tinted.rect(), Qt::white);
    painter.end();

    return QIcon(tinted);
}

const QVector<SidebarEntry> kSidebarEntries = {
    {"Dashboard",  "dashboard.png",  0},
    {"Products",   "inventory.png",  1},
    {"Expiry",     "attendance.png", 14},
    {"Categories", "category.png",   2},
    {"Sales/POS",  "sales.png",      3},
    {"Cash-Up",    "payroll.png",    13},
    {"Payments",   "expenses.png",   16},
    {"Purchases",  "purchases.png",  4},
    {"Restock",    "suppliers.png",  15},
    {"Suppliers",  "suppliers.png",  5},
    {"Customers",  "customers.png",  6},
    {"Employees",  "employees.png",  7},
    {"Attendance", "attendance.png", 8},
    {"Payroll",    "payroll.png",    9},
    {"Expenses",   "expenses.png",   10},
    {"Reports",    "reports.png",    11},
    {"Activity Log", "attendance.png", 17},
    {"Settings",   "settings.png",   12},
    {"Logout",     "logout.png",     -1},
    };
} // namespace

MainWindow::MainWindow(const QVariantMap &currentUser, QWidget *parent)
    : QMainWindow(parent)
    , m_currentUser(currentUser)
{
    setWindowTitle(QString("GMS — Grocery Management System (%1, %2)")
                       .arg(m_currentUser.value("username").toString())
                       .arg(m_currentUser.value("role").toString()));
    resize(1100, 700);

    auto *central = new QWidget(this);
    auto *rootLayout = new QHBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);
    setCentralWidget(central);

    buildSidebar();
    rootLayout->addWidget(m_sidebar);

    m_pages = new QStackedWidget(this);
    rootLayout->addWidget(m_pages, /*stretch*/ 1);
    buildPages();

    applyRoleRestrictions();

    refreshEmployeeTable();
    refreshEmployeeComboBoxes();
    refreshPayrollTable();
    refreshCategoryTable();
    refreshCategoryComboBoxes();
    refreshProductTable();
    refreshPosProductGrid();
    refreshSupplierTable();
    refreshSupplierComboBoxes();
    refreshCustomerTable();
    refreshExpenseTable();
    refreshDashboard();
    loadSettingsIntoForm();
    refreshUserTable();
    refreshCashUpHistory();

    // Restore the appearance chosen last time. The filter restyles widgets
    // created later (dashboard cards, badges) as they appear.
    qApp->installEventFilter(this);
    applyTheme(DatabaseManager::instance().getSetting("theme", "light") == "dark", false);

    // Anyone on a default or temporary password is asked to choose their own.
    if (m_currentUser.value("must_change_password").toInt() == 1) {
        QTimer::singleShot(0, this, [this]() { changeOwnPasswordDialog(true); });
    }

    // Recalculate the cash-up figures each time its page is opened.
    connect(m_pages, &QStackedWidget::currentChanged, this, [this](int index) {
        if (m_themeButton)
            m_themeButton->setVisible(index == 0);   // the switch only applies to the Dashboard
        if (index == 13) {
            refreshCashUpSummary();
            refreshCashUpHistory();
        } else if (index == 14) {
            refreshExpiryPage();
        } else if (index == 15) {
            refreshRestockPage();
        } else if (index == 16) {
            refreshPaymentsPage();
        } else if (index == 17) {
            refreshActivityLog();
        }
    });

    // Cashiers have no Dashboard button to navigate with, so land them
    // straight on Sales/POS instead. Everyone else still opens on Dashboard.
    if (m_currentUser.value("role").toString() == "Cashier")
        m_pages->setCurrentIndex(3); // Sales/POS
    else
        m_pages->setCurrentIndex(0); // Dashboard

    // FIX: highlight the sidebar button for the start page.
    for (const auto &entry : kSidebarEntries) {
        if (entry.pageIndex == m_pages->currentIndex()) {
            if (auto *btn = m_sidebarButtons.value(entry.label))
                btn->setChecked(true);
            break;
        }
    }
}

MainWindow::~MainWindow() = default;

// ---------------------------------------------------------------------
// Sidebar
// ---------------------------------------------------------------------

QPushButton* MainWindow::addSidebarButton(const QString &text, const QString &iconResource, int pageIndex)
{
    // Buttons live in a scrolling container (see buildSidebar) so a short
    // window scrolls the menu instead of squashing the logo.
    auto *inner = m_sidebar->findChild<QWidget*>("sidebarInner");
    auto *layout = qobject_cast<QVBoxLayout*>(inner->layout());

    auto *btn = new QPushButton(text, inner);
    btn->setObjectName("sidebarButton");
    btn->setIcon(whiteTintedIcon(":/icons/" + iconResource));
    btn->setIconSize(QSize(20, 20));
    btn->setCheckable(true);
    btn->setAutoExclusive(true);
    btn->setMinimumHeight(38);

    if (pageIndex == -1) {
        // Logout has no page — it triggers an action instead.
        connect(btn, &QPushButton::clicked, this, &MainWindow::onLogoutClicked);
    } else {
        connect(btn, &QPushButton::clicked, this, [this, pageIndex]() {
            m_pages->setCurrentIndex(pageIndex);
        });
    }

    layout->insertWidget(layout->count() - 1, btn); // keep stretch at the bottom
    m_sidebarButtons.insert(text, btn);
    return btn;
}

void MainWindow::applyRoleRestrictions()
{
    const QString role = m_currentUser.value("role").toString();

    // Manager and Admin both get full access — only Cashier is restricted.
    if (role != "Cashier")
        return;

    // Everything a Cashier is allowed to open. Logout is always visible
    // regardless of role, so it isn't listed here.
    static const QSet<QString> cashierAllowed = {
        "Sales/POS", "Cash-Up"
    };

    for (auto it = m_sidebarButtons.constBegin(); it != m_sidebarButtons.constEnd(); ++it) {
        const QString &label = it.key();
        if (label == "Logout")
            continue;
        it.value()->setVisible(cashierAllowed.contains(label));
    }
}

void MainWindow::buildSidebar()
{
    m_sidebar = new QWidget(this);
    m_sidebar->setFixedWidth(220);
    m_sidebar->setObjectName("sidebar");

    auto *layout = new QVBoxLayout(m_sidebar);
    layout->setContentsMargins(0, 12, 0, 12);
    layout->setSpacing(2);

    // ---- Logo: a cart with a small ascending bar chart inside, drawn
    // directly with QPainter (no Qt Svg module or .qrc entry needed).
    const int logoW = 190;   // logical size; the sidebar is 220 wide
    const int logoH = 118;
    QPixmap logoPixmap(logoW * 2, logoH * 2); // rendered at 2x so it stays crisp on high-DPI screens
    logoPixmap.fill(Qt::transparent);
    {
        QPainter painter(&logoPixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        // The cart is drawn in a 0-100 coordinate space; its artwork spans roughly
        // x 15.5-90 and y 27.5-96.5. Centre that on the canvas and scale it up.
        const double logoScale = 1.5;
        painter.translate(logoW, logoH);                 // canvas centre (in 2x pixels)
        painter.scale(2.0 * logoScale, 2.0 * logoScale); // 2x pixels, then the zoom
        painter.translate(-52.75, -62.0);                // artwork centre

        // Cart drawn in white so it reads clearly against the sidebar's
        // dark green background — an all-green cart blends into the
        // sidebar almost invisibly.
        const QColor cartColor(Qt::white);
        const QColor barColor("#16A34A"); // brand green, pops against the white cart

        // ---- Cart ----
        // Handle: a short bar at top-left that hooks diagonally down into
        // the cart's top-left corner.
        QPainterPath handle;
        handle.moveTo(18, 30);
        handle.lineTo(28, 30);
        handle.lineTo(35, 42);
        painter.setPen(QPen(cartColor, 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(handle);

        // Cart body (trapezoid), solid fill, no border.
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

        // Front lip beneath the cart body.
        painter.setPen(QPen(cartColor, 4, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(50, 80), QPointF(74, 80));

        // Wheels.
        painter.setPen(Qt::NoPen);
        painter.setBrush(cartColor);
        painter.drawEllipse(QPointF(54, 90), 6, 6);
        painter.drawEllipse(QPointF(72, 90), 6, 6);
    }
    logoPixmap.setDevicePixelRatio(2.0); // so it displays at logoW x logoH logical pixels

    auto *logoLabel = new QLabel(m_sidebar);
    logoLabel->setPixmap(logoPixmap);
    logoLabel->setAlignment(Qt::AlignCenter);
    logoLabel->setContentsMargins(0, 6, 0, 10);
    // Fixed height: the logo must never be squeezed or clipped when the window is short.
    logoLabel->setFixedHeight(logoH + 16);
    logoLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    layout->addWidget(logoLabel);

    // Menu buttons sit in a scroll area: on a short screen the menu scrolls
    // and the logo stays fully visible above it.
    auto *scroll = new QScrollArea(m_sidebar);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setStyleSheet(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollArea > QWidget > QWidget { background: transparent; }"
        "QScrollBar:vertical { width: 6px; background: transparent; margin: 0; }"
        "QScrollBar::handle:vertical { background: rgba(255,255,255,80); border-radius: 3px; min-height: 24px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }");

    auto *inner = new QWidget(scroll);
    inner->setObjectName("sidebarInner");
    auto *innerLayout = new QVBoxLayout(inner);
    innerLayout->setContentsMargins(0, 0, 0, 0);
    innerLayout->setSpacing(2);
    innerLayout->addStretch(); // buttons are inserted above this stretch
    scroll->setWidget(inner);
    layout->addWidget(scroll, 1);

    // Light / Dark switch, pinned under the (scrolling) menu.
    m_themeButton = new QPushButton("Dark mode", m_sidebar);
    m_themeButton->setCursor(Qt::PointingHandCursor);
    m_themeButton->setMinimumHeight(34);
    m_themeButton->setToolTip("Switch the Dashboard between the light and dark appearance");
    m_themeButton->setStyleSheet(
        "QPushButton { background: transparent; color: white; border: 1px solid rgba(255,255,255,90);"
        " border-radius: 6px; margin: 6px 16px 0 16px; padding: 4px; font-size: 12px; }"
        "QPushButton:hover { background: rgba(255,255,255,40); }");
    connect(m_themeButton, &QPushButton::clicked, this, &MainWindow::onToggleTheme);
    layout->addWidget(m_themeButton);

    for (const auto &entry : kSidebarEntries)
        addSidebarButton(entry.label, entry.iconFile, entry.pageIndex);
}

void MainWindow::onLogoutClicked()
{
    const auto choice = QMessageBox::question(
        this, "Logout", "Are you sure you want to log out?",
        QMessageBox::Yes | QMessageBox::No);

    if (choice == QMessageBox::Yes) {
        auditLog("Logout");
        // main.cpp runs a login → MainWindow loop, so closing this window
        // is enough: control returns there and a fresh LoginWindow appears.
        close();
    }
}

// ---------------------------------------------------------------------
// Light / Dark appearance
// ---------------------------------------------------------------------

namespace {

// Rules for the dark appearance. Scoped to the Dashboard page only, so the
// sidebar and every other page keep the normal light look.
const char *kDarkPagesSheet =
    "#gmsDashPage { background-color: #0F172A; }"
    "QLabel { color: #E2E8F0; }"
    "QCheckBox, QRadioButton, QGroupBox { color: #E2E8F0; }"
    "QTableWidget, QTableView { background-color: #1E293B; alternate-background-color: #243247;"
    " color: #E2E8F0; gridline-color: #334155; selection-background-color: #16A34A; selection-color: white; }"
    "QHeaderView::section { background-color: #334155; color: #E2E8F0; border: none; padding: 5px; }"
    "QTableCornerButton::section { background-color: #334155; border: none; }"
    "QLineEdit, QTextEdit, QPlainTextEdit, QSpinBox, QDoubleSpinBox, QDateEdit, QTimeEdit, QComboBox {"
    " background-color: #1E293B; color: #E2E8F0; border: 1px solid #475569; border-radius: 4px; padding: 3px; }"
    "QComboBox QAbstractItemView { background-color: #1E293B; color: #E2E8F0;"
    " selection-background-color: #16A34A; selection-color: white; }"
    "QScrollArea { background-color: #0F172A; border: none; }"
    "QScrollBar:vertical { background: #0F172A; width: 10px; }"
    "QScrollBar::handle:vertical { background: #475569; border-radius: 5px; min-height: 24px; }"
    "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
    "QScrollBar:horizontal { background: #0F172A; height: 10px; }"
    "QScrollBar::handle:horizontal { background: #475569; border-radius: 5px; min-width: 24px; }"
    "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }";

// Rewrites the light colours used in this file's inline stylesheets to
// their dark equivalents. White TEXT (on green cards and buttons) is left
// alone: only backgrounds, borders and the dark-on-light text colours move.
QString darkenStyleSheet(QString css)
{
    const auto ci = QRegularExpression::CaseInsensitiveOption;
    css.replace(QRegularExpression(R"((background(?:-color)?\s*:\s*)(?:white|#fff(?:fff)?)\b)", ci),
                QStringLiteral("\\1#1E293B"));
    css.replace(QRegularExpression(R"((background(?:-color)?\s*:\s*)#F3F4F6)", ci),
                QStringLiteral("\\1#334155"));
    css.replace(QRegularExpression(R"((background(?:-color)?\s*:\s*)#FEE2E2)", ci),
                QStringLiteral("\\1#7F1D1D"));
    css.replace(QRegularExpression(R"((?<![-\w])(color\s*:\s*)#14532D)", ci),
                QStringLiteral("\\1#4ADE80"));
    css.replace(QRegularExpression(R"(#E5E7EB)", ci), QStringLiteral("#334155"));
    css.replace(QRegularExpression(R"(#D1D5DB)", ci), QStringLiteral("#475569"));
    css.replace(QRegularExpression(R"(#374151)", ci), QStringLiteral("#CBD5E1"));
    css.replace(QRegularExpression(R"(#6B7280)", ci), QStringLiteral("#94A3B8"));
    return css;
}

} // namespace

void MainWindow::restyleWidgetForTheme(QWidget *w)
{
    const QString css = w->styleSheet();
    const QVariant lastDark = w->property("gmsDarkCss");
    const bool isOurs = lastDark.isValid() && css == lastDark.toString();

    if (!m_darkMode) {
        if (isOurs) {
            const QString light = w->property("gmsLightCss").toString();
            w->setProperty("gmsDarkCss", QVariant());
            w->setProperty("gmsLightCss", QVariant());
            w->setStyleSheet(light);
        }
        return;
    }

    if (css.isEmpty() || isOurs)
        return;
    const QString dark = darkenStyleSheet(css);
    if (dark == css)
        return;
    w->setProperty("gmsLightCss", css);
    w->setProperty("gmsDarkCss", dark);   // set first: setStyleSheet re-enters the event filter
    w->setStyleSheet(dark);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (m_darkMode && m_pages
        && (event->type() == QEvent::Polish || event->type() == QEvent::StyleChange)) {
        QWidget *dash = m_pages->widget(0);   // the Dashboard page
        if (auto *w = qobject_cast<QWidget*>(watched)) {
            if (dash && w != dash && dash->isAncestorOf(w))
                restyleWidgetForTheme(w);
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::applyTheme(bool dark, bool persist)
{
    m_darkMode = dark;
    g_darkTheme = dark;

    // Only the Dashboard page changes appearance; its palette and stylesheet
    // are set on that page alone, so dialogs and other pages stay light.
    QWidget *dash = m_pages ? m_pages->widget(0) : nullptr;
    if (dash) {
        dash->setObjectName("gmsDashPage");
        if (dark) {
            QPalette p;
            p.setColor(QPalette::Window,          QColor("#0F172A"));
            p.setColor(QPalette::WindowText,      QColor("#E2E8F0"));
            p.setColor(QPalette::Base,            QColor("#1E293B"));
            p.setColor(QPalette::AlternateBase,   QColor("#243247"));
            p.setColor(QPalette::Text,            QColor("#E2E8F0"));
            p.setColor(QPalette::Button,          QColor("#334155"));
            p.setColor(QPalette::ButtonText,      QColor("#E2E8F0"));
            p.setColor(QPalette::PlaceholderText, QColor("#94A3B8"));
            p.setColor(QPalette::Highlight,       QColor("#16A34A"));
            p.setColor(QPalette::HighlightedText, QColor("#FFFFFF"));
            dash->setPalette(p);
            dash->setStyleSheet(QString::fromLatin1(kDarkPagesSheet));
        } else {
            dash->setPalette(QPalette());   // back to inheriting the normal palette
            dash->setStyleSheet(QString());
        }

        // Rewrite (or restore) the inline styles of everything already built.
        const auto widgets = dash->findChildren<QWidget*>();
        for (QWidget *w : widgets)
            restyleWidgetForTheme(w);

        // The chart classes have no Q_OBJECT, so findChildren<T> can't be used.
        for (QWidget *w : widgets) {
            if (dynamic_cast<LineChartWidget*>(w) || dynamic_cast<DonutChartWidget*>(w))
                w->update();
        }
        dash->update();
    }

    if (m_themeButton)
        m_themeButton->setText(dark ? "Light mode" : "Dark mode");

    if (persist) {
        DatabaseManager::instance().setSetting("theme", dark ? "dark" : "light");
        auditLog("Theme", dark ? "Dashboard switched to dark mode" : "Dashboard switched to light mode");
    }
}

void MainWindow::onToggleTheme()
{
    applyTheme(!m_darkMode, true);
}

// ---------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------

void MainWindow::buildPages()
{
    m_pages->addWidget(buildDashboardPage()); // 0
    m_pages->addWidget(buildProductsPage());   // 1
    m_pages->addWidget(buildCategoriesPage()); // 2
    m_pages->addWidget(buildSalesPage()); // 3
    m_pages->addWidget(buildPurchasesPage());  // 4
    m_pages->addWidget(buildSuppliersPage());  // 5
    m_pages->addWidget(buildCustomersPage());  // 6
    m_pages->addWidget(buildEmployeesPage());  // 7
    m_pages->addWidget(buildAttendancePage()); // 8
    m_pages->addWidget(buildPayrollPage());    // 9
    m_pages->addWidget(buildExpensesPage()); // 10
    m_pages->addWidget(buildReportsPage());  // 11
    m_pages->addWidget(buildSettingsPage()); // 12
    m_pages->addWidget(buildCashUpPage());   // 13
    m_pages->addWidget(buildExpiryPage());   // 14
    m_pages->addWidget(buildRestockPage());  // 15
    m_pages->addWidget(buildPaymentsPage()); // 16
    m_pages->addWidget(buildActivityLogPage()); // 17
}

QWidget* MainWindow::buildStubPage(const QString &title)
{
    auto *page = new QWidget(m_pages);
    auto *layout = new QVBoxLayout(page);
    auto *label = new QLabel(title + " — coming in a later build phase", page);
    label->setStyleSheet("font-size: 16px; color: gray;");
    layout->addStretch();
    layout->addWidget(label, 0, Qt::AlignCenter);
    layout->addStretch();
    return page;
}

QWidget* MainWindow::buildDashboardPage()
{
    // Wrap the whole page in a scroll area — with the header, four
    // summary cards, two analytics rows, and the bottom tables, the
    // Dashboard is taller than the window on most screens, so it needs
    // to scroll rather than squeeze or clip its content.
    auto *page = new QWidget(m_pages);
    auto *outerLayout = new QVBoxLayout(page);
    outerLayout->setContentsMargins(0, 0, 0, 0);

    auto *scrollArea = new QScrollArea(page);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    outerLayout->addWidget(scrollArea);

    auto *content = new QWidget(scrollArea);
    scrollArea->setWidget(content);

    auto *mainLayout = new QVBoxLayout(content);
    mainLayout->setContentsMargins(16, 16, 16, 16);
    mainLayout->setSpacing(14);

    // ---- Header: title/subtitle on the left, search + notifications +
    // clock + avatar on the right ----
    auto *headerRow = new QHBoxLayout();

    auto *titleColumn = new QVBoxLayout();
    auto *heading = new QLabel("Dashboard", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    auto *subheading = new QLabel(QString("Overview for %1").arg(QDate::currentDate().toString("MMMM yyyy")), page);
    subheading->setStyleSheet("color: gray;");
    titleColumn->addWidget(heading);
    titleColumn->addWidget(subheading);
    headerRow->addLayout(titleColumn);
    headerRow->addStretch();

    m_dashSearchEdit = new QLineEdit(page);
    m_dashSearchEdit->setPlaceholderText("Search dashboard tables...");
    m_dashSearchEdit->setMinimumWidth(220);
    headerRow->addWidget(m_dashSearchEdit);
    // FIX: filter the dashboard tables as the user types.
    connect(m_dashSearchEdit, &QLineEdit::textChanged, this, [page](const QString &text) {
        for (auto *table : page->findChildren<QTableWidget*>()) {
            for (int r = 0; r < table->rowCount(); ++r) {
                bool match = text.isEmpty();
                for (int c = 0; !match && c < table->columnCount(); ++c) {
                    const auto *item = table->item(r, c);
                    match = item && item->text().contains(text, Qt::CaseInsensitive);
                }
                table->setRowHidden(r, !match);
            }
        }
    });

    // Reuses the Reports icon as a stand-in bell — there's no dedicated
    // bell icon in resources.qrc yet.
    m_dashNotifButton = new QPushButton(page);
    m_dashNotifButton->setIcon(whiteTintedIcon(":/icons/reports.png"));
    m_dashNotifButton->setIconSize(QSize(16, 16));
    m_dashNotifButton->setFixedSize(36, 36);
    m_dashNotifButton->setStyleSheet(
        "QPushButton { background-color: #DCFCE7; border-radius: 18px; padding: 0; }"
        "QPushButton:hover { background-color: #BBF7D0; }"
        );
    m_dashNotifButton->setToolTip("Low stock alerts");
    headerRow->addWidget(m_dashNotifButton);

    m_dashDateTimeLabel = new QLabel(page);
    m_dashDateTimeLabel->setStyleSheet("color: #374151; font-size: 11px;");
    m_dashDateTimeLabel->setAlignment(Qt::AlignCenter);
    headerRow->addWidget(m_dashDateTimeLabel);

    auto *avatar = new QLabel(page);
    avatar->setFixedSize(32, 32);
    avatar->setAlignment(Qt::AlignCenter);
    avatar->setStyleSheet("background-color: #14532D; color: white; border-radius: 16px; font-weight: bold;");
    const QString initial = m_currentUser.value("username").toString().left(1).toUpper();
    avatar->setText(initial.isEmpty() ? "?" : initial);
    headerRow->addWidget(avatar);

    auto *userColumn = new QVBoxLayout();
    userColumn->setSpacing(0);
    auto *userNameLabel = new QLabel(m_currentUser.value("username").toString(), page);
    userNameLabel->setStyleSheet("font-weight: 600; font-size: 12px;");
    auto *userRoleLabel = new QLabel(m_currentUser.value("role").toString(), page);
    userRoleLabel->setStyleSheet("color: gray; font-size: 11px;");
    userColumn->addWidget(userNameLabel);
    userColumn->addWidget(userRoleLabel);
    headerRow->addLayout(userColumn);

    mainLayout->addLayout(headerRow);

    // Live clock, refreshed every 30 seconds.
    m_dashClockTimer = new QTimer(this);
    connect(m_dashClockTimer, &QTimer::timeout, this, [this]() {
        if (m_dashDateTimeLabel)
            m_dashDateTimeLabel->setText(QDateTime::currentDateTime().toString("ddd, d MMM yyyy\nHH:mm"));
    });
    m_dashClockTimer->start(30000);
    m_dashDateTimeLabel->setText(QDateTime::currentDateTime().toString("ddd, d MMM yyyy\nHH:mm"));

    // ---- Summary cards ----
    auto *cardsRow = new QHBoxLayout();
    auto makeCard = [page](const QString &title, QLabel *&valueLabel, QLabel *&deltaLabel,
                           const QString &iconResource, const QString &bgColor) {
        auto *card = new QFrame(page);
        card->setStyleSheet(QString(
                                "QFrame { background-color: %1; border: none; border-radius: 12px; }"
                                ).arg(bgColor));
        card->setMinimumHeight(96);

        auto *outer = new QVBoxLayout(card);
        outer->setContentsMargins(16, 14, 16, 12);
        outer->setSpacing(4);

        auto *topRow = new QHBoxLayout();
        auto *titleLabel = new QLabel(title, card);
        titleLabel->setStyleSheet("color: rgba(255,255,255,220); font-size: 12px; font-weight: 500;");
        topRow->addWidget(titleLabel);
        topRow->addStretch();
        auto *iconBadge = new QLabel(card);
        iconBadge->setFixedSize(28, 28);
        iconBadge->setAlignment(Qt::AlignCenter);
        iconBadge->setStyleSheet("background-color: rgba(255,255,255,60); border-radius: 14px;");
        iconBadge->setPixmap(whiteTintedIcon(":/icons/" + iconResource).pixmap(15, 15));
        topRow->addWidget(iconBadge);
        outer->addLayout(topRow);

        valueLabel = new QLabel("—", card);
        valueLabel->setStyleSheet("color: white; font-size: 21px; font-weight: bold;");
        outer->addWidget(valueLabel);

        deltaLabel = new QLabel(card);
        deltaLabel->setStyleSheet("color: rgba(255,255,255,225); font-size: 11px;");
        deltaLabel->setWordWrap(true);
        outer->addWidget(deltaLabel);

        return card;
    };

    cardsRow->addWidget(makeCard("Total Sales", m_dashSalesValueLabel, m_dashSalesDeltaLabel, "sales.png", "#2563EB"));
    cardsRow->addWidget(makeCard("Total Products", m_dashProductsValueLabel, m_dashProductsDeltaLabel, "inventory.png", "#16A34A"));
    cardsRow->addWidget(makeCard("Active Employees", m_dashEmployeesValueLabel, m_dashEmployeesDeltaLabel, "employees.png", "#7C3AED"));
    cardsRow->addWidget(makeCard("Low Stock Items", m_dashLowStockValueLabel, m_dashLowStockDeltaLabel, "reports.png", "#EA580C"));
    cardsRow->addWidget(makeCard("Expiring Soon", m_dashExpiryValueLabel, m_dashExpiryDeltaLabel, "attendance.png", "#E11D48"));
    mainLayout->addLayout(cardsRow);

    // ---- Sales Overview (line chart) + Sales by Category (donut) ----
    auto *analyticsRow1 = new QHBoxLayout();

    auto *salesCard = new QFrame(page);
    salesCard->setStyleSheet("QFrame { background-color: white; border: 1px solid #E5E7EB; border-radius: 10px; }");
    auto *salesCardLayout = new QVBoxLayout(salesCard);

    auto *salesHeaderRow = new QHBoxLayout();
    auto *salesTitle = new QLabel("Sales Overview", salesCard);
    salesTitle->setStyleSheet("font-size: 15px; font-weight: bold;");
    salesHeaderRow->addWidget(salesTitle);
    salesHeaderRow->addStretch();

    const QStringList rangeLabels = {"Today", "This Week", "This Month", "This Year"};
    m_dashRangeButtons.clear();
    for (int i = 0; i < rangeLabels.size(); ++i) {
        auto *btn = new QPushButton(rangeLabels.at(i), salesCard);
        btn->setCheckable(true);
        btn->setAutoExclusive(true);
        btn->setChecked(i == m_dashSalesRangeMode);
        btn->setStyleSheet(
            "QPushButton { background-color: #F3F4F6; color: #374151; border: none; border-radius: 6px; padding: 5px 10px; font-size: 11px; font-weight: 500; }"
            "QPushButton:checked { background-color: #16A34A; color: white; font-weight: 600; }"
            );
        connect(btn, &QPushButton::clicked, this, [this, i]() { applyDashboardRange(i); });
        m_dashRangeButtons.append(btn);
        salesHeaderRow->addWidget(btn);
    }
    salesCardLayout->addLayout(salesHeaderRow);

    m_dashLineChart = new LineChartWidget(salesCard);
    salesCardLayout->addWidget(m_dashLineChart, 1);
    analyticsRow1->addWidget(salesCard, 2);

    auto *categoryCard = new QFrame(page);
    categoryCard->setStyleSheet("QFrame { background-color: white; border: 1px solid #E5E7EB; border-radius: 10px; }");
    categoryCard->setMinimumWidth(260);
    categoryCard->setMaximumWidth(300);
    auto *categoryCardLayout = new QVBoxLayout(categoryCard);

    auto *categoryTitle = new QLabel("Sales by Category", categoryCard);
    categoryTitle->setStyleSheet("font-size: 15px; font-weight: bold;");
    categoryCardLayout->addWidget(categoryTitle);

    m_dashCategoryDonut = new DonutChartWidget(categoryCard);
    categoryCardLayout->addWidget(m_dashCategoryDonut, 0, Qt::AlignHCenter);

    m_dashCategoryLegend = new QWidget(categoryCard);
    auto *legendLayout = new QVBoxLayout(m_dashCategoryLegend);
    legendLayout->setContentsMargins(0, 4, 0, 0);
    legendLayout->setSpacing(6);
    categoryCardLayout->addWidget(m_dashCategoryLegend);
    categoryCardLayout->addStretch();

    analyticsRow1->addWidget(categoryCard, 1);
    mainLayout->addLayout(analyticsRow1, 1);

    // ---- Top Selling Products + Inventory Status + Quick Actions ----
    auto *analyticsRow2 = new QHBoxLayout();

    auto *topProductsCard = new QFrame(page);
    topProductsCard->setStyleSheet("QFrame { background-color: white; border: 1px solid #E5E7EB; border-radius: 10px; }");
    auto *topProductsLayout = new QVBoxLayout(topProductsCard);
    auto *topProductsTitle = new QLabel("Top Selling Products", topProductsCard);
    topProductsTitle->setStyleSheet("font-size: 15px; font-weight: bold;");
    topProductsLayout->addWidget(topProductsTitle);

    m_dashTopProductsContainer = new QWidget(topProductsCard);
    auto *topProductsRows = new QVBoxLayout(m_dashTopProductsContainer);
    topProductsRows->setContentsMargins(0, 6, 0, 0);
    topProductsRows->setSpacing(10);
    topProductsLayout->addWidget(m_dashTopProductsContainer);
    topProductsLayout->addStretch();
    analyticsRow2->addWidget(topProductsCard, 2);

    auto *inventoryCard = new QFrame(page);
    inventoryCard->setStyleSheet("QFrame { background-color: white; border: 1px solid #E5E7EB; border-radius: 10px; }");
    inventoryCard->setMinimumWidth(240);
    inventoryCard->setMaximumWidth(280);
    auto *inventoryLayout = new QVBoxLayout(inventoryCard);
    auto *inventoryTitle = new QLabel("Inventory Status", inventoryCard);
    inventoryTitle->setStyleSheet("font-size: 15px; font-weight: bold;");
    inventoryLayout->addWidget(inventoryTitle);

    auto *inventoryRow = new QHBoxLayout();
    m_dashInventoryDonut = new DonutChartWidget(inventoryCard);
    inventoryRow->addWidget(m_dashInventoryDonut);

    auto *inventoryLegend = new QVBoxLayout();
    auto makeInventoryLegendRow = [inventoryCard](const QString &label, const QString &color, QLabel *&countLabel) {
        auto *row = new QHBoxLayout();
        auto *dot = new QLabel(inventoryCard);
        dot->setFixedSize(9, 9);
        dot->setStyleSheet(QString("background-color: %1; border-radius: 4px;").arg(color));
        row->addWidget(dot);
        auto *textLabel = new QLabel(label, inventoryCard);
        textLabel->setStyleSheet("font-size: 11px; color: #374151;");
        row->addWidget(textLabel);
        row->addStretch();
        countLabel = new QLabel("0", inventoryCard);
        countLabel->setStyleSheet("font-size: 11px; font-weight: 600;");
        row->addWidget(countLabel);
        return row;
    };
    inventoryLegend->addLayout(makeInventoryLegendRow("In Stock", "#16A34A", m_dashInStockCountLabel));
    inventoryLegend->addLayout(makeInventoryLegendRow("Low Stock", "#F59E0B", m_dashLowStockCountLabel));
    inventoryLegend->addLayout(makeInventoryLegendRow("Out of Stock", "#DC2626", m_dashOutOfStockCountLabel));
    inventoryLegend->addStretch();
    inventoryRow->addLayout(inventoryLegend, 1);
    inventoryLayout->addLayout(inventoryRow);
    inventoryLayout->addStretch();
    analyticsRow2->addWidget(inventoryCard, 1);

    auto *quickActionsCard = new QFrame(page);
    quickActionsCard->setStyleSheet("QFrame { background-color: white; border: 1px solid #E5E7EB; border-radius: 10px; }");
    quickActionsCard->setMinimumWidth(200);
    quickActionsCard->setMaximumWidth(230);
    auto *quickActionsLayout = new QVBoxLayout(quickActionsCard);
    auto *quickActionsTitle = new QLabel("Quick Actions", quickActionsCard);
    quickActionsTitle->setStyleSheet("font-size: 15px; font-weight: bold;");
    quickActionsLayout->addWidget(quickActionsTitle);

    auto makeQuickActionBtn = [this, quickActionsCard](const QString &text, const QString &bgColor,
                                                       const QString &textColor, int pageIndex) {
        auto *btn = new QPushButton(text, quickActionsCard);
        btn->setMinimumHeight(34);
        btn->setStyleSheet(QString(
                               "QPushButton { background-color: %1; color: %2; text-align: left; padding-left: 10px; font-size: 12px; }"
                               ).arg(bgColor, textColor));
        connect(btn, &QPushButton::clicked, this, [this, pageIndex]() {
            m_pages->setCurrentIndex(pageIndex);
            for (const auto &entry : kSidebarEntries) {
                if (entry.pageIndex == pageIndex) {
                    if (auto *sideBtn = m_sidebarButtons.value(entry.label))
                        sideBtn->setChecked(true);
                    break;
                }
            }
        });
        return btn;
    };

    quickActionsLayout->addWidget(makeQuickActionBtn(QString::fromUtf8("+  New Sale"), "#16A34A", "white", 3));
    quickActionsLayout->addWidget(makeQuickActionBtn(QString::fromUtf8("+  Add Product"), "#14532D", "white", 1));
    quickActionsLayout->addWidget(makeQuickActionBtn(QString::fromUtf8("+  New Purchase"), "#2563EB", "white", 4));
    quickActionsLayout->addWidget(makeQuickActionBtn(QString::fromUtf8("+  Add Employee"), "#7C3AED", "white", 7));
    quickActionsLayout->addWidget(makeQuickActionBtn(QString::fromUtf8("View Reports  \u203A"), "#F3F4F6", "#374151", 11));
    quickActionsLayout->addStretch();
    analyticsRow2->addWidget(quickActionsCard, 1);

    mainLayout->addLayout(analyticsRow2, 1);

    // ---- Recent Sales + Needs Restocking ----
    auto *bottomRow = new QHBoxLayout();

    auto *recentSalesCard = new QFrame(page);
    recentSalesCard->setStyleSheet("QFrame { background-color: white; border: 1px solid #E5E7EB; border-radius: 10px; }");
    auto *recentSalesLayout = new QVBoxLayout(recentSalesCard);
    auto *recentSalesTitle = new QLabel("Recent Sales", recentSalesCard);
    recentSalesTitle->setStyleSheet("font-size: 15px; font-weight: bold;");
    recentSalesLayout->addWidget(recentSalesTitle);

    m_dashRecentSalesTable = new QTableWidget(recentSalesCard);
    m_dashRecentSalesTable->setAlternatingRowColors(true);
    m_dashRecentSalesTable->setColumnCount(7);
    m_dashRecentSalesTable->setHorizontalHeaderLabels(
        {"Invoice No.", "Customer", "Items", "Payment Method", "Amount", "Date", "Status"});
    m_dashRecentSalesTable->horizontalHeader()->setStretchLastSection(true);
    m_dashRecentSalesTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_dashRecentSalesTable->verticalHeader()->setVisible(false);
    recentSalesLayout->addWidget(m_dashRecentSalesTable);
    bottomRow->addWidget(recentSalesCard, 3);

    auto *restockCard = new QFrame(page);
    restockCard->setStyleSheet("QFrame { background-color: white; border: 1px solid #E5E7EB; border-radius: 10px; }");
    auto *restockLayout = new QVBoxLayout(restockCard);
    auto *restockTitle = new QLabel("Needs Restocking", restockCard);
    restockTitle->setStyleSheet("font-size: 15px; font-weight: bold;");
    restockLayout->addWidget(restockTitle);

    m_dashLowStockTable = new QTableWidget(restockCard);
    m_dashLowStockTable->setAlternatingRowColors(true);
    m_dashLowStockTable->setColumnCount(6);
    m_dashLowStockTable->setHorizontalHeaderLabels(
        {"Product", "Current Stock", "Reorder Level", "Supplier", "Status", "Action"});
    m_dashLowStockTable->horizontalHeader()->setStretchLastSection(false);
    m_dashLowStockTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_dashLowStockTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_dashLowStockTable->verticalHeader()->setVisible(false);
    restockLayout->addWidget(m_dashLowStockTable);
    bottomRow->addWidget(restockCard, 3);

    mainLayout->addLayout(bottomRow, 1);

    return page;
}

void MainWindow::refreshDashboard()
{
    if (!m_dashSalesValueLabel)
        return; // page not built yet

    const QDate today = QDate::currentDate();

    // ---- Summary cards ----
    int salesCount = 0;
    const double totalSalesThisMonth = DatabaseManager::instance().getTotalSalesForMonth(
        today.year(), today.month(), salesCount);

    int prevMonth = today.month() - 1;
    int prevYear = today.year();
    if (prevMonth < 1) { prevMonth = 12; prevYear -= 1; }
    int prevSalesCount = 0;
    const double totalSalesLastMonth = DatabaseManager::instance().getTotalSalesForMonth(
        prevYear, prevMonth, prevSalesCount);

    m_dashSalesValueLabel->setText(QString(currencySymbol() + " %1").arg(totalSalesThisMonth, 0, 'f', 2));
    if (totalSalesLastMonth > 0) {
        const double pctChange = ((totalSalesThisMonth - totalSalesLastMonth) / totalSalesLastMonth) * 100.0;
        const QString arrow = pctChange >= 0 ? QString::fromUtf8("\u2191") : QString::fromUtf8("\u2193");
        m_dashSalesDeltaLabel->setText(
            QString("%1 %2% compared with last month").arg(arrow).arg(std::abs(pctChange), 0, 'f', 1));
    } else {
        m_dashSalesDeltaLabel->setText(QString("%1 sale(s) this month").arg(salesCount));
    }

    const auto products = DatabaseManager::instance().getAllProducts();
    const int newProductsThisMonth = DatabaseManager::instance().getNewProductCountForMonth(today.year(), today.month());
    m_dashProductsValueLabel->setText(QString::number(products.size()));
    m_dashProductsDeltaLabel->setText(newProductsThisMonth > 0
                                          ? QString::fromUtf8("\u2191 +%1 new products").arg(newProductsThisMonth)
                                          : QString("No new products this month"));

    const auto activeEmployees = DatabaseManager::instance().getAllEmployees(/*activeOnly*/ true);
    const int presentToday = DatabaseManager::instance().getPresentEmployeeCount(today.toString("yyyy-MM-dd"));
    m_dashEmployeesValueLabel->setText(QString::number(activeEmployees.size()));
    m_dashEmployeesDeltaLabel->setText(QString("%1 present today").arg(presentToday));

    const auto lowStock = DatabaseManager::instance().getLowStockProductsWithSupplier();
    m_dashLowStockValueLabel->setText(QString::number(lowStock.size()));
    m_dashLowStockDeltaLabel->setText(lowStock.isEmpty() ? "All stocked up" : "Requires attention");

    const auto expiring = DatabaseManager::instance().getExpiryWatchlist(expiryWarnDays());
    int expiredCount = 0;
    double atRisk = 0.0;
    for (const auto &item : expiring) {
        if (item.value("days_left").toInt() < 0)
            ++expiredCount;
        atRisk += item.value("cost_value").toDouble();
    }
    m_dashExpiryValueLabel->setText(QString::number(expiring.size()));
    m_dashExpiryDeltaLabel->setText(expiring.isEmpty()
                                        ? QString("Nothing near expiry")
                                        : QString("%1 expired, %2 %3 at risk")
                                              .arg(expiredCount).arg(currencySymbol()).arg(atRisk, 0, 'f', 2));

    if (m_dashNotifButton)
        m_dashNotifButton->setToolTip(QString("%1 product(s) need restocking, %2 near expiry")
                                          .arg(lowStock.size()).arg(expiring.size()));

    // ---- Sales Overview line chart ----
    applyDashboardRange(m_dashSalesRangeMode);

    // ---- Sales by Category donut + legend ----
    const auto categorySales = DatabaseManager::instance().getSalesByCategoryForMonth(today.year(), today.month());
    static const QVector<QColor> categoryPalette = {
        QColor("#2563EB"), QColor("#16A34A"), QColor("#F59E0B"),
        QColor("#7C3AED"), QColor("#EC4899"), QColor("#0EA5E9"), QColor("#DC2626")
    };
    QVector<DonutChartWidget::Segment> categorySegments;
    double categoryTotal = 0.0;
    for (const auto &row : categorySales)
        categoryTotal += row.value("total").toDouble();

    // Clear old legend rows (each is a QHBoxLayout wrapped in the QVBoxLayout).
    QLayout *legendLayout = m_dashCategoryLegend->layout();
    QLayoutItem *item;
    while ((item = legendLayout->takeAt(0)) != nullptr) {
        if (item->layout()) {
            QLayoutItem *sub;
            while ((sub = item->layout()->takeAt(0)) != nullptr) {
                if (sub->widget()) sub->widget()->deleteLater();
                delete sub;
            }
        }
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }

    for (int i = 0; i < categorySales.size(); ++i) {
        const auto &row = categorySales.at(i);
        const double value = row.value("total").toDouble();
        const QColor color = categoryPalette.at(i % categoryPalette.size());
        categorySegments.append({row.value("category_name").toString(), value, color});

        auto *legendRow = new QHBoxLayout();
        auto *dot = new QLabel(m_dashCategoryLegend);
        dot->setFixedSize(9, 9);
        dot->setStyleSheet(QString("background-color: %1; border-radius: 4px;").arg(color.name()));
        legendRow->addWidget(dot);
        auto *nameLabel = new QLabel(row.value("category_name").toString(), m_dashCategoryLegend);
        nameLabel->setStyleSheet("font-size: 11px; color: #374151;");
        legendRow->addWidget(nameLabel);
        legendRow->addStretch();
        const double pct = categoryTotal > 0 ? (value / categoryTotal * 100.0) : 0.0;
        auto *pctLabel = new QLabel(QString("%1%").arg(pct, 0, 'f', 0), m_dashCategoryLegend);
        pctLabel->setStyleSheet("font-size: 11px; font-weight: 600;");
        legendRow->addWidget(pctLabel);
        static_cast<QVBoxLayout*>(legendLayout)->addLayout(legendRow);
    }
    if (categorySales.isEmpty()) {
        auto *emptyLabel = new QLabel("No sales recorded this month yet.", m_dashCategoryLegend);
        emptyLabel->setStyleSheet("font-size: 11px; color: gray;");
        emptyLabel->setWordWrap(true);
        static_cast<QVBoxLayout*>(legendLayout)->addWidget(emptyLabel);
    }

    m_dashCategoryDonut->setSegments(categorySegments,
                                     QString(currencySymbol() + " %1").arg(categoryTotal, 0, 'f', 2), "Total Sales");

    // ---- Top Selling Products ----
    const auto topProducts = DatabaseManager::instance().getTopSellingProducts(today.year(), today.month(), 5);
    QLayout *topLayout = m_dashTopProductsContainer->layout();
    while ((item = topLayout->takeAt(0)) != nullptr) {
        if (item->layout()) {
            QLayoutItem *sub;
            while ((sub = item->layout()->takeAt(0)) != nullptr) {
                if (sub->widget()) sub->widget()->deleteLater();
                delete sub;
            }
        }
        if (item->widget()) item->widget()->deleteLater();
        delete item;
    }
    int maxQuantity = 1;
    for (const auto &row : topProducts)
        maxQuantity = std::max(maxQuantity, row.value("quantity").toInt());

    for (const auto &row : topProducts) {
        const QString name = row.value("name").toString();
        const int quantity = row.value("quantity").toInt();

        auto *rowLayout = new QVBoxLayout();
        auto *labelRow = new QHBoxLayout();
        auto *nameLabel = new QLabel(name, m_dashTopProductsContainer);
        nameLabel->setStyleSheet("font-size: 12px;");
        labelRow->addWidget(nameLabel);
        labelRow->addStretch();
        auto *qtyLabel = new QLabel(QString::number(quantity), m_dashTopProductsContainer);
        qtyLabel->setStyleSheet("font-size: 12px; font-weight: 600; color: #14532D;");
        labelRow->addWidget(qtyLabel);
        rowLayout->addLayout(labelRow);

        auto *bar = new QProgressBar(m_dashTopProductsContainer);
        bar->setRange(0, maxQuantity);
        bar->setValue(quantity);
        bar->setTextVisible(false);
        bar->setFixedHeight(8);
        bar->setStyleSheet(
            "QProgressBar { background-color: #F3F4F6; border: none; border-radius: 4px; }"
            "QProgressBar::chunk { background-color: #16A34A; border-radius: 4px; }"
            );
        rowLayout->addWidget(bar);

        static_cast<QVBoxLayout*>(topLayout)->addLayout(rowLayout);
    }
    if (topProducts.isEmpty()) {
        auto *emptyLabel = new QLabel("No sales recorded this month yet.", m_dashTopProductsContainer);
        emptyLabel->setStyleSheet("font-size: 11px; color: gray;");
        static_cast<QVBoxLayout*>(topLayout)->addWidget(emptyLabel);
    }

    // ---- Inventory Status donut ----
    const auto invCounts = DatabaseManager::instance().getInventoryStatusCounts();
    m_dashInStockCountLabel->setText(QString::number(invCounts.inStock));
    m_dashLowStockCountLabel->setText(QString::number(invCounts.lowStock));
    m_dashOutOfStockCountLabel->setText(QString::number(invCounts.outOfStock));

    QVector<DonutChartWidget::Segment> invSegments;
    if (invCounts.inStock > 0) invSegments.append({"In Stock", double(invCounts.inStock), QColor("#16A34A")});
    if (invCounts.lowStock > 0) invSegments.append({"Low Stock", double(invCounts.lowStock), QColor("#F59E0B")});
    if (invCounts.outOfStock > 0) invSegments.append({"Out of Stock", double(invCounts.outOfStock), QColor("#DC2626")});
    const int totalProducts = invCounts.inStock + invCounts.lowStock + invCounts.outOfStock;
    m_dashInventoryDonut->setSegments(invSegments, QString::number(totalProducts), "Total Products");

    // ---- Recent Sales ----
    const auto recentSales = DatabaseManager::instance().getRecentSales(8);
    m_dashRecentSalesTable->setRowCount(recentSales.size());
    for (int row = 0; row < recentSales.size(); ++row) {
        const auto &sale = recentSales.at(row);
        const QString invoiceNo = QString("INV-%1").arg(sale.value("sale_id").toInt() + 100000);
        m_dashRecentSalesTable->setItem(row, 0, new QTableWidgetItem(invoiceNo));
        m_dashRecentSalesTable->setItem(row, 1, new QTableWidgetItem(sale.value("customer_name").toString()));
        m_dashRecentSalesTable->setItem(row, 2, new QTableWidgetItem(sale.value("item_count").toString()));
        m_dashRecentSalesTable->setItem(row, 3, new QTableWidgetItem(sale.value("payment_method").toString()));
        m_dashRecentSalesTable->setItem(row, 4, new QTableWidgetItem(
                                                    QString(currencySymbol() + " %1").arg(sale.value("total_amount").toDouble(), 0, 'f', 2)));
        m_dashRecentSalesTable->setItem(row, 5, new QTableWidgetItem(sale.value("sale_date").toString()));

        // Status badge. Every sale recorded through the POS is completed
        // and paid at the point of sale — there's currently no partial-
        // or pending-payment workflow — so every row reads "Paid".
        const bool onCredit = sale.value("payment_method").toString() == "Credit";
        auto *badge = new QLabel(onCredit ? "Credit" : "Paid", m_dashRecentSalesTable);
        badge->setAlignment(Qt::AlignCenter);
        badge->setStyleSheet(onCredit
            ? "background-color: #EDE9FE; color: #6D28D9; border-radius: 9px; "
              "padding: 2px 10px; font-size: 11px; font-weight: 600;"
            : "background-color: #DCFCE7; color: #15803D; border-radius: 9px; "
              "padding: 2px 10px; font-size: 11px; font-weight: 600;");
        auto *badgeWrap = new QWidget(m_dashRecentSalesTable);
        auto *badgeLayout = new QHBoxLayout(badgeWrap);
        badgeLayout->setContentsMargins(4, 2, 4, 2);
        badgeLayout->addWidget(badge);
        badgeLayout->addStretch();
        m_dashRecentSalesTable->setCellWidget(row, 6, badgeWrap);
    }
    m_dashRecentSalesTable->resizeColumnsToContents();

    // ---- Needs Restocking ----
    m_dashLowStockTable->setRowCount(lowStock.size());
    for (int row = 0; row < lowStock.size(); ++row) {
        const auto &prod = lowStock.at(row);
        const int productId = prod.value("product_id").toInt();
        const QString productName = prod.value("name").toString();
        const int currentStock = prod.value("quantity_in_stock").toInt();
        const int reorderLevel = prod.value("reorder_level").toInt();
        const QString supplier = prod.value("last_supplier").toString();

        m_dashLowStockTable->setItem(row, 0, new QTableWidgetItem(productName));
        m_dashLowStockTable->setItem(row, 1, new QTableWidgetItem(QString::number(currentStock)));
        m_dashLowStockTable->setItem(row, 2, new QTableWidgetItem(QString::number(reorderLevel)));
        m_dashLowStockTable->setItem(row, 3, new QTableWidgetItem(supplier.isEmpty() ? QString::fromUtf8("\u2014") : supplier));

        const bool critical = (currentStock == 0);
        auto *statusBadge = new QLabel(critical ? "Critical" : "Low", m_dashLowStockTable);
        statusBadge->setAlignment(Qt::AlignCenter);
        statusBadge->setStyleSheet(QString(
                                       "background-color: %1; color: %2; border-radius: 9px; padding: 2px 10px; font-size: 11px; font-weight: 600;"
                                       ).arg(critical ? "#FEE2E2" : "#FEF3C7", critical ? "#DC2626" : "#B45309"));
        auto *statusWrap = new QWidget(m_dashLowStockTable);
        auto *statusLayout = new QHBoxLayout(statusWrap);
        statusLayout->setContentsMargins(4, 2, 4, 2);
        statusLayout->addWidget(statusBadge);
        statusLayout->addStretch();
        m_dashLowStockTable->setCellWidget(row, 4, statusWrap);

        auto *orderBtn = new QPushButton("Order", m_dashLowStockTable);
        orderBtn->setStyleSheet("padding: 3px 10px; font-size: 11px;");
        const int suggestedQty = std::max(1, (reorderLevel - currentStock) + reorderLevel);
        connect(orderBtn, &QPushButton::clicked, this, [this, productId, supplier, suggestedQty]() {
            goToPurchasesForReorder(productId, supplier, suggestedQty);
        });
        m_dashLowStockTable->setCellWidget(row, 5, orderBtn);
    }
    m_dashLowStockTable->resizeColumnsToContents();
}

void MainWindow::applyDashboardRange(int rangeMode)
{
    if (!m_dashLineChart)
        return;

    m_dashSalesRangeMode = rangeMode;
    if (rangeMode >= 0 && rangeMode < m_dashRangeButtons.size())
        m_dashRangeButtons.at(rangeMode)->setChecked(true);

    QVector<double> values;
    QVector<QString> labels;
    const QDate today = QDate::currentDate();

    switch (rangeMode) {
    case 0: { // Today — hourly, business hours
        const auto hourly = DatabaseManager::instance().getHourlySalesForDate(today.toString("yyyy-MM-dd"));
        for (const auto &row : hourly) {
            values.append(row.value("total").toDouble());
            labels.append(QString("%1:00").arg(row.value("hour").toInt()));
        }
        break;
    }
    case 2: { // This Month — daily so far
        const auto daily = DatabaseManager::instance().getDailySalesForMonth(today.year(), today.month());
        for (const auto &row : daily) {
            values.append(row.value("total").toDouble());
            labels.append(QDate::fromString(row.value("date").toString(), "yyyy-MM-dd").toString("d"));
        }
        break;
    }
    case 3: { // This Year — monthly
        const auto monthly = DatabaseManager::instance().getMonthlySalesForYear(today.year());
        static const QStringList monthLabels = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
        for (const auto &row : monthly) {
            values.append(row.value("total").toDouble());
            labels.append(monthLabels.at(row.value("month").toInt() - 1));
        }
        break;
    }
    default: { // This Week — last 7 days
        const auto daily = DatabaseManager::instance().getDailySalesForLastDays(7);
        for (const auto &row : daily) {
            values.append(row.value("total").toDouble());
            const QDate d = QDate::fromString(row.value("date").toString(), "yyyy-MM-dd");
            labels.append(d.toString("ddd"));
        }
        break;
    }
    }

    m_dashLineChart->setData(values, labels);
}

void MainWindow::goToPurchasesForReorder(int productId, const QString &supplierName, int suggestedQuantity)
{
    m_pages->setCurrentIndex(4); // Purchases
    for (const auto &entry : kSidebarEntries) {
        if (entry.pageIndex == 4) {
            if (auto *sideBtn = m_sidebarButtons.value(entry.label))
                sideBtn->setChecked(true);
            break;
        }
    }

    if (m_purProduct) {
        const int index = m_purProduct->findData(productId);
        if (index != -1)
            m_purProduct->setCurrentIndex(index);
    }
    if (m_purSupplier && !supplierName.isEmpty()) {
        const int index = m_purSupplier->findText(supplierName);
        if (index != -1)
            m_purSupplier->setCurrentIndex(index);
    }
    if (m_purQuantity)
        m_purQuantity->setValue(std::max(1, suggestedQuantity));
}


// ---------------------------------------------------------------------
// Employees page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildEmployeesPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Employees", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *splitLayout = new QHBoxLayout();
    mainLayout->addLayout(splitLayout, 1);

    // ---- Left: add-employee form ----
    auto *formFrame = new QFrame(page);
    formFrame->setFrameShape(QFrame::StyledPanel);
    formFrame->setFixedWidth(320);
    auto *form = new QFormLayout(formFrame);

    m_empFullName = new QLineEdit(formFrame);
    m_empNationalId = new QLineEdit(formFrame);
    m_empPhone = new QLineEdit(formFrame);
    m_empEmail = new QLineEdit(formFrame);
    m_empPosition = new QLineEdit(formFrame);

    m_empEmploymentType = new QComboBox(formFrame);
    m_empEmploymentType->addItems({"Full-Time", "Part-Time", "Contract"});

    m_empPayBasis = new QComboBox(formFrame);
    m_empPayBasis->addItems({"Salaried", "Hourly"});
    connect(m_empPayBasis, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onEmployeePayBasisChanged);

    m_empBasicSalary = new QDoubleSpinBox(formFrame);
    m_empBasicSalary->setRange(0, 1000000);
    m_empBasicSalary->setPrefix(currencySymbol() + " ");
    m_empBasicSalary->setDecimals(2);

    m_empHourlyRate = new QDoubleSpinBox(formFrame);
    m_empHourlyRate->setRange(0, 100000);
    m_empHourlyRate->setPrefix(currencySymbol() + " ");
    m_empHourlyRate->setDecimals(2);
    m_empHourlyRate->setEnabled(false); // Salaried is the default selection

    m_empDateHired = new QDateEdit(QDate::currentDate(), formFrame);
    m_empDateHired->setCalendarPopup(true);
    m_empDateHired->setDisplayFormat("yyyy-MM-dd");

    form->addRow("Full name", m_empFullName);
    form->addRow("National ID", m_empNationalId);
    form->addRow("Phone", m_empPhone);
    form->addRow("Email", m_empEmail);
    form->addRow("Position", m_empPosition);
    form->addRow("Employment type", m_empEmploymentType);
    form->addRow("Pay basis", m_empPayBasis);
    form->addRow("Basic salary", m_empBasicSalary);
    form->addRow("Hourly rate", m_empHourlyRate);
    form->addRow("Date hired", m_empDateHired);

    auto *addBtn = new QPushButton("Add Employee", formFrame);
    connect(addBtn, &QPushButton::clicked, this, &MainWindow::onAddEmployeeClicked);
    form->addRow(addBtn);

    splitLayout->addWidget(formFrame);

    // ---- Right: employee table ----
    m_employeeTable = new QTableWidget(page);
    m_employeeTable->setAlternatingRowColors(true);
    m_employeeTable->setColumnCount(7);
    m_employeeTable->setHorizontalHeaderLabels(
        {"No.", "Full Name", "Position", "Type", "Pay Basis", "Basic Salary", "Hourly Rate"});
    m_employeeTable->horizontalHeader()->setStretchLastSection(true);
    m_employeeTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_employeeTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    splitLayout->addWidget(m_employeeTable, 1);

    return page;
}

void MainWindow::onEmployeePayBasisChanged(int /*index*/)
{
    const bool isHourly = (m_empPayBasis->currentText() == "Hourly");
    m_empHourlyRate->setEnabled(isHourly);
    m_empBasicSalary->setEnabled(!isHourly);
}

void MainWindow::onAddEmployeeClicked()
{
    if (m_empFullName->text().trimmed().isEmpty() || m_empPosition->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, "Missing information", "Full name and position are required.");
        return;
    }

    const int newId = DatabaseManager::instance().addEmployee(
        m_empFullName->text().trimmed(),
        m_empNationalId->text().trimmed(),
        m_empPhone->text().trimmed(),
        m_empEmail->text().trimmed(),
        m_empPosition->text().trimmed(),
        m_empEmploymentType->currentText(),
        m_empPayBasis->currentText(),
        m_empBasicSalary->value(),
        m_empHourlyRate->value(),
        m_empDateHired->date().toString("yyyy-MM-dd"));

    if (newId == -1) {
        QMessageBox::critical(this, "Error", "Could not add employee. Check for a duplicate National ID.");
        return;
    }

    m_empFullName->clear();
    m_empNationalId->clear();
    m_empPhone->clear();
    m_empEmail->clear();
    m_empPosition->clear();
    m_empBasicSalary->setValue(0);
    m_empHourlyRate->setValue(0);

    refreshEmployeeTable();
    refreshEmployeeComboBoxes();
    refreshDashboard();
}

void MainWindow::refreshEmployeeTable()
{
    const auto employees = DatabaseManager::instance().getAllEmployees(/*activeOnly*/ false);
    m_employeeTable->setRowCount(employees.size());

    for (int row = 0; row < employees.size(); ++row) {
        const auto &emp = employees.at(row);
        auto *numberItem = new QTableWidgetItem(QString::number(row + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, emp.value("employee_id")); // real ID kept for later use
        m_employeeTable->setItem(row, 0, numberItem);
        m_employeeTable->setItem(row, 1, new QTableWidgetItem(emp.value("full_name").toString()));
        m_employeeTable->setItem(row, 2, new QTableWidgetItem(emp.value("position").toString()));
        m_employeeTable->setItem(row, 3, new QTableWidgetItem(emp.value("employment_type").toString()));
        m_employeeTable->setItem(row, 4, new QTableWidgetItem(emp.value("pay_basis").toString()));
        m_employeeTable->setItem(row, 5, new QTableWidgetItem(
                                             QString::number(emp.value("basic_salary").toDouble(), 'f', 2)));
        m_employeeTable->setItem(row, 6, new QTableWidgetItem(
                                             QString::number(emp.value("hourly_rate").toDouble(), 'f', 2)));
    }
    m_employeeTable->resizeColumnsToContents();
}

void MainWindow::refreshEmployeeComboBoxes()
{
    const auto employees = DatabaseManager::instance().getAllEmployees(/*activeOnly*/ true);

    for (QComboBox *combo : {m_attEmployee, m_payEmployee, m_posEmployee, m_purEmployee, m_expEmployee, m_cuEmployee}) {
        if (!combo)
            continue;
        combo->clear();
        for (const auto &emp : employees) {
            combo->addItem(emp.value("full_name").toString(), emp.value("employee_id"));
        }
    }

    // A cashier whose login is linked to an employee can only cash up as themselves.
    if (m_cuEmployee && m_currentUser.value("role").toString() == "Cashier") {
        const int ownId = m_currentUser.value("employee_id").toInt();
        const int idx = ownId > 0 ? m_cuEmployee->findData(ownId) : -1;
        if (idx >= 0) {
            m_cuEmployee->setCurrentIndex(idx);
            m_cuEmployee->setEnabled(false);
        }
    }
    refreshCashUpSummary();

    // m_userLinkedEmployee keeps a leading "(none)" entry, since linking a
    // user account to an employee record is optional.
    if (m_userLinkedEmployee) {
        m_userLinkedEmployee->clear();
        m_userLinkedEmployee->addItem("(none)", -1);
        for (const auto &emp : employees)
            m_userLinkedEmployee->addItem(emp.value("full_name").toString(), emp.value("employee_id"));
    }
}

// ---------------------------------------------------------------------
// Attendance page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildAttendancePage()
{
    auto *page = new QWidget(m_pages);
    auto *layout = new QVBoxLayout(page);

    auto *heading = new QLabel("Attendance", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    layout->addWidget(heading);

    auto *form = new QFormLayout();

    m_attEmployee = new QComboBox(page);
    m_attDate = new QDateEdit(QDate::currentDate(), page);
    m_attDate->setCalendarPopup(true);
    m_attDate->setDisplayFormat("yyyy-MM-dd");

    m_attTimeIn = new QTimeEdit(QTime(8, 0), page);
    m_attTimeOut = new QTimeEdit(QTime(17, 0), page);

    m_attStatus = new QComboBox(page);
    m_attStatus->addItems({"Present", "Absent", "Late", "Half-Day", "On Leave"});

    m_attRemarks = new QLineEdit(page);

    m_attComputedHours = new QLabel("Hours worked: 9.00", page);
    auto updateComputedHours = [this]() {
        const double hours = m_attTimeIn->time().secsTo(m_attTimeOut->time()) / 3600.0;
        m_attComputedHours->setText(QString("Hours worked: %1").arg(hours, 0, 'f', 2));
    };
    connect(m_attTimeIn, &QTimeEdit::timeChanged, this, updateComputedHours);
    connect(m_attTimeOut, &QTimeEdit::timeChanged, this, updateComputedHours);

    form->addRow("Employee", m_attEmployee);
    form->addRow("Date", m_attDate);
    form->addRow("Time in", m_attTimeIn);
    form->addRow("Time out", m_attTimeOut);
    form->addRow("Status", m_attStatus);
    form->addRow("Remarks", m_attRemarks);
    form->addRow(m_attComputedHours);

    auto *saveBtn = new QPushButton("Save Attendance", page);
    connect(saveBtn, &QPushButton::clicked, this, &MainWindow::onSaveAttendanceClicked);
    form->addRow(saveBtn);

    layout->addLayout(form);
    layout->addStretch();
    return page;
}

void MainWindow::onSaveAttendanceClicked()
{
    if (m_attEmployee->count() == 0) {
        QMessageBox::warning(this, "No employees", "Add an employee first.");
        return;
    }

    const int employeeId = m_attEmployee->currentData().toInt();
    const QString status = m_attStatus->currentText();

    // For Absent / On Leave, time in/out don't apply and hours are 0.
    const bool tracksTime = (status == "Present" || status == "Late" || status == "Half-Day");
    const QString timeIn = tracksTime ? m_attTimeIn->time().toString("HH:mm") : QString();
    const QString timeOut = tracksTime ? m_attTimeOut->time().toString("HH:mm") : QString();
    const double hours = tracksTime
                             ? m_attTimeIn->time().secsTo(m_attTimeOut->time()) / 3600.0
                             : 0.0;

    // FIX: time out must be after time in.
    if (tracksTime && hours <= 0.0) {
        QMessageBox::warning(this, "Check times", "Time out must be later than time in.");
        return;
    }

    const bool ok = DatabaseManager::instance().recordAttendance(
        employeeId,
        m_attDate->date().toString("yyyy-MM-dd"),
        timeIn, timeOut, hours, status,
        m_attRemarks->text().trimmed());

    if (!ok) {
        QMessageBox::critical(this, "Error", "Could not save attendance record.");
        return;
    }

    QMessageBox::information(this, "Saved", "Attendance recorded.");
    m_attRemarks->clear();
}

// ---------------------------------------------------------------------
// Payroll page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildPayrollPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Payroll", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *splitLayout = new QHBoxLayout();
    mainLayout->addLayout(splitLayout, 1);

    auto *formFrame = new QFrame(page);
    formFrame->setFrameShape(QFrame::StyledPanel);
    formFrame->setFixedWidth(320);
    auto *form = new QFormLayout(formFrame);

    m_payEmployee = new QComboBox(formFrame);

    m_payMonth = new QSpinBox(formFrame);
    m_payMonth->setRange(1, 12);
    m_payMonth->setValue(QDate::currentDate().month());

    m_payYear = new QSpinBox(formFrame);
    m_payYear->setRange(2020, 2100);
    m_payYear->setValue(QDate::currentDate().year());

    m_payAllowances = new QDoubleSpinBox(formFrame);
    m_payAllowances->setRange(0, 1000000);
    m_payAllowances->setPrefix(currencySymbol() + " ");

    m_payNapsa = new QDoubleSpinBox(formFrame);
    m_payNapsa->setRange(0, 1000000);
    m_payNapsa->setPrefix(currencySymbol() + " ");

    m_payNhima = new QDoubleSpinBox(formFrame);
    m_payNhima->setRange(0, 1000000);
    m_payNhima->setPrefix(currencySymbol() + " ");

    m_payPaye = new QDoubleSpinBox(formFrame);
    m_payPaye->setRange(0, 1000000);
    m_payPaye->setPrefix(currencySymbol() + " ");

    m_payOtherDeductions = new QDoubleSpinBox(formFrame);
    m_payOtherDeductions->setRange(0, 1000000);
    m_payOtherDeductions->setPrefix(currencySymbol() + " ");

    m_payStandardDays = new QSpinBox(formFrame);
    m_payStandardDays->setRange(1, 31);
    m_payStandardDays->setValue(22);

    form->addRow("Employee", m_payEmployee);
    form->addRow("Month", m_payMonth);
    form->addRow("Year", m_payYear);
    form->addRow("Allowances", m_payAllowances);
    form->addRow("NAPSA", m_payNapsa);
    form->addRow("NHIMA", m_payNhima);
    form->addRow("PAYE tax", m_payPaye);
    form->addRow("Other deductions", m_payOtherDeductions);
    form->addRow("Standard working days", m_payStandardDays);

    auto *generateBtn = new QPushButton("Generate Payroll", formFrame);
    connect(generateBtn, &QPushButton::clicked, this, &MainWindow::onGeneratePayrollClicked);
    form->addRow(generateBtn);

    splitLayout->addWidget(formFrame);

    m_payrollTable = new QTableWidget(page);
    m_payrollTable->setAlternatingRowColors(true);
    m_payrollTable->setColumnCount(9);
    m_payrollTable->setHorizontalHeaderLabels(
        {"No.", "Employee", "Basis", "Days", "Hours", "Gross", "Deductions", "Net", "Generated"});
    m_payrollTable->horizontalHeader()->setStretchLastSection(true);
    m_payrollTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_payrollTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    splitLayout->addWidget(m_payrollTable, 1);

    // FIX: reload the table when the month or year changes.
    connect(m_payMonth, QOverload<int>::of(&QSpinBox::valueChanged), this, [this]() { refreshPayrollTable(); });
    connect(m_payYear, QOverload<int>::of(&QSpinBox::valueChanged), this, [this]() { refreshPayrollTable(); });

    return page;
}

void MainWindow::onGeneratePayrollClicked()
{
    if (m_payEmployee->count() == 0) {
        QMessageBox::warning(this, "No employees", "Add an employee first.");
        return;
    }

    const int employeeId = m_payEmployee->currentData().toInt();

    const int payrollId = DatabaseManager::instance().generatePayroll(
        employeeId,
        m_payYear->value(),
        m_payMonth->value(),
        m_payAllowances->value(),
        m_payNapsa->value(),
        m_payNhima->value(),
        m_payPaye->value(),
        m_payOtherDeductions->value(),
        m_payStandardDays->value());

    if (payrollId == -1) {
        QMessageBox::critical(this, "Error", "Could not generate payroll for that employee/month.");
        return;
    }

    auditLog("Payroll generated", QString("%1, %2/%3").arg(m_payEmployee->currentText()).arg(m_payMonth->value()).arg(m_payYear->value()));
    QMessageBox::information(this, "Payroll generated", "Payslip saved.");
    refreshPayrollTable();
}

void MainWindow::refreshPayrollTable()
{
    const auto rows = DatabaseManager::instance().getPayrollForMonth(
        m_payYear ? m_payYear->value() : QDate::currentDate().year(),
        m_payMonth ? m_payMonth->value() : QDate::currentDate().month());

    m_payrollTable->setRowCount(rows.size());

    for (int r = 0; r < rows.size(); ++r) {
        const auto &row = rows.at(r);
        const double totalDeductions = row.value("napsa").toDouble()
                                       + row.value("nhima").toDouble()
                                       + row.value("paye_tax").toDouble()
                                       + row.value("other_deductions").toDouble();

        auto *numberItem = new QTableWidgetItem(QString::number(r + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, row.value("payroll_id"));
        m_payrollTable->setItem(r, 0, numberItem);
        m_payrollTable->setItem(r, 1, new QTableWidgetItem(row.value("full_name").toString()));
        m_payrollTable->setItem(r, 2, new QTableWidgetItem(row.value("pay_basis").toString()));
        m_payrollTable->setItem(r, 3, new QTableWidgetItem(row.value("days_present").toString()));
        m_payrollTable->setItem(r, 4, new QTableWidgetItem(
                                          QString::number(row.value("total_hours").toDouble(), 'f', 2)));
        m_payrollTable->setItem(r, 5, new QTableWidgetItem(
                                          QString::number(row.value("gross_salary").toDouble(), 'f', 2)));
        m_payrollTable->setItem(r, 6, new QTableWidgetItem(
                                          QString::number(totalDeductions, 'f', 2)));
        m_payrollTable->setItem(r, 7, new QTableWidgetItem(
                                          QString::number(row.value("net_salary").toDouble(), 'f', 2)));
        m_payrollTable->setItem(r, 8, new QTableWidgetItem(
                                          row.value("generated_on").toString()));
    }
    m_payrollTable->resizeColumnsToContents();
}

// ---------------------------------------------------------------------
// Categories page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildCategoriesPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Categories", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *splitLayout = new QHBoxLayout();
    mainLayout->addLayout(splitLayout, 1);

    auto *formFrame = new QFrame(page);
    formFrame->setFrameShape(QFrame::StyledPanel);
    formFrame->setFixedWidth(300);
    auto *form = new QFormLayout(formFrame);

    m_catName = new QLineEdit(formFrame);
    m_catDescription = new QLineEdit(formFrame);

    form->addRow("Name", m_catName);
    form->addRow("Description", m_catDescription);

    auto *addBtn = new QPushButton("Add Category", formFrame);
    connect(addBtn, &QPushButton::clicked, this, &MainWindow::onAddCategoryClicked);
    form->addRow(addBtn);

    splitLayout->addWidget(formFrame);

    m_categoryTable = new QTableWidget(page);
    m_categoryTable->setAlternatingRowColors(true);
    m_categoryTable->setColumnCount(3);
    m_categoryTable->setHorizontalHeaderLabels({"No.", "Name", "Description"});
    m_categoryTable->horizontalHeader()->setStretchLastSection(true);
    m_categoryTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_categoryTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    splitLayout->addWidget(m_categoryTable, 1);

    return page;
}

void MainWindow::onAddCategoryClicked()
{
    if (m_catName->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, "Missing information", "Category name is required.");
        return;
    }

    const int newId = DatabaseManager::instance().addCategory(
        m_catName->text().trimmed(), m_catDescription->text().trimmed());

    if (newId == -1) {
        QMessageBox::critical(this, "Error", "Could not add category. It may already exist.");
        return;
    }

    m_catName->clear();
    m_catDescription->clear();

    refreshCategoryTable();
    refreshCategoryComboBoxes();
}

void MainWindow::refreshCategoryTable()
{
    const auto categories = DatabaseManager::instance().getAllCategories();
    m_categoryTable->setRowCount(categories.size());

    for (int row = 0; row < categories.size(); ++row) {
        const auto &cat = categories.at(row);
        auto *numberItem = new QTableWidgetItem(QString::number(row + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, cat.value("category_id"));
        m_categoryTable->setItem(row, 0, numberItem);
        m_categoryTable->setItem(row, 1, new QTableWidgetItem(cat.value("name").toString()));
        m_categoryTable->setItem(row, 2, new QTableWidgetItem(cat.value("description").toString()));
    }
    m_categoryTable->resizeColumnsToContents();
}

void MainWindow::refreshCategoryComboBoxes()
{
    if (!m_prodCategory)
        return;

    const auto categories = DatabaseManager::instance().getAllCategories();
    m_prodCategory->clear();
    for (const auto &cat : categories)
        m_prodCategory->addItem(cat.value("name").toString(), cat.value("category_id"));
}

// ---------------------------------------------------------------------
// Products page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildProductsPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Products", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *splitLayout = new QHBoxLayout();
    mainLayout->addLayout(splitLayout, 1);

    auto *formFrame = new QFrame(page);
    formFrame->setFrameShape(QFrame::StyledPanel);
    formFrame->setFixedWidth(320);
    auto *form = new QFormLayout(formFrame);

    m_prodName = new QLineEdit(formFrame);
    m_prodSku = new QLineEdit(formFrame);
    m_prodCategory = new QComboBox(formFrame);

    m_prodCostPrice = new QDoubleSpinBox(formFrame);
    m_prodCostPrice->setRange(0, 1000000);
    m_prodCostPrice->setPrefix(currencySymbol() + " ");
    m_prodCostPrice->setDecimals(2);

    m_prodSellingPrice = new QDoubleSpinBox(formFrame);
    m_prodSellingPrice->setRange(0, 1000000);
    m_prodSellingPrice->setPrefix(currencySymbol() + " ");
    m_prodSellingPrice->setDecimals(2);

    m_prodQuantity = new QSpinBox(formFrame);
    m_prodQuantity->setRange(0, 1000000);

    m_prodReorderLevel = new QSpinBox(formFrame);
    m_prodReorderLevel->setRange(0, 100000);
    m_prodReorderLevel->setValue(5);

    m_prodUnit = new QLineEdit(formFrame);
    m_prodUnit->setPlaceholderText("each / kg / litre ...");

    form->addRow("Name", m_prodName);
    form->addRow("SKU / Barcode", m_prodSku);
    form->addRow("Category", m_prodCategory);
    form->addRow("Cost price", m_prodCostPrice);
    form->addRow("Selling price", m_prodSellingPrice);
    form->addRow("Quantity in stock", m_prodQuantity);
    form->addRow("Reorder level", m_prodReorderLevel);
    form->addRow("Unit", m_prodUnit);

    m_prodExpiry = new QDateEdit(formFrame);
    m_prodExpiry->setCalendarPopup(true);
    m_prodExpiry->setDisplayFormat("yyyy-MM-dd");
    m_prodExpiry->setMinimumDate(QDate(2000, 1, 1));
    m_prodExpiry->setSpecialValueText("No expiry");
    m_prodExpiry->setDate(m_prodExpiry->minimumDate()); // minimum = "No expiry"
    m_prodExpiry->setToolTip("Leave on 'No expiry' for items that don't spoil.");
    form->addRow("Expiry date", m_prodExpiry);

    auto *addBtn = new QPushButton("Add Product", formFrame);
    connect(addBtn, &QPushButton::clicked, this, &MainWindow::onAddProductClicked);
    form->addRow(addBtn);

    splitLayout->addWidget(formFrame);

    m_productTable = new QTableWidget(page);
    m_productTable->setAlternatingRowColors(true);
    m_productTable->setColumnCount(9);
    m_productTable->setHorizontalHeaderLabels(
        {"No.", "Name", "Category", "SKU", "Cost", "Selling Price", "Stock", "Reorder Level", "Expiry"});
    m_productTable->horizontalHeader()->setStretchLastSection(true);
    m_productTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_productTable->setSelectionBehavior(QAbstractItemView::SelectRows);

    auto *tableColumn = new QVBoxLayout();
    tableColumn->addWidget(m_productTable, 1);
    auto *expiryBtnRow = new QHBoxLayout();
    expiryBtnRow->addStretch();
    auto *editBtn = new QPushButton("Edit Selected...", page);
    connect(editBtn, &QPushButton::clicked, this, &MainWindow::onEditProductClicked);
    expiryBtnRow->addWidget(editBtn);
    connect(m_productTable, &QTableWidget::cellDoubleClicked, this, [this](int, int) { onEditProductClicked(); });

    auto *setExpiryBtn = new QPushButton("Set Expiry for Selected...", page);
    connect(setExpiryBtn, &QPushButton::clicked, this, &MainWindow::onSetProductExpiryClicked);
    expiryBtnRow->addWidget(setExpiryBtn);
    tableColumn->addLayout(expiryBtnRow);
    splitLayout->addLayout(tableColumn, 1);

    return page;
}

void MainWindow::onAddProductClicked()
{
    if (m_prodName->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, "Missing information", "Product name is required.");
        return;
    }

    const int categoryId = m_prodCategory->count() > 0 ? m_prodCategory->currentData().toInt() : -1;

    const int newId = DatabaseManager::instance().addProduct(
        m_prodName->text().trimmed(),
        m_prodSku->text().trimmed(),
        categoryId,
        m_prodCostPrice->value(),
        m_prodSellingPrice->value(),
        m_prodQuantity->value(),
        m_prodReorderLevel->value(),
        m_prodUnit->text().trimmed(),
        m_prodExpiry->date() == m_prodExpiry->minimumDate()
            ? QString() : m_prodExpiry->date().toString("yyyy-MM-dd"));

    if (newId == -1) {
        QMessageBox::critical(this, "Error", "Could not add product. Check for a duplicate SKU.");
        return;
    }
    auditLog("Product added", QString("%1, price %2 %3")
                                  .arg(m_prodName->text().trimmed(), currencySymbol())
                                  .arg(m_prodSellingPrice->value(), 0, 'f', 2));

    m_prodName->clear();
    m_prodSku->clear();
    m_prodCostPrice->setValue(0);
    m_prodSellingPrice->setValue(0);
    m_prodQuantity->setValue(0);
    m_prodReorderLevel->setValue(5);
    m_prodUnit->clear();
    m_prodExpiry->setDate(m_prodExpiry->minimumDate());

    refreshProductTable();
}

void MainWindow::onEditProductClicked()
{
    const int row = m_productTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "Select a product", "Click a product in the list first.");
        return;
    }

    const int productId = m_productTable->item(row, 0)->data(Qt::UserRole).toInt();
    const QVariantMap prod = DatabaseManager::instance().getProductById(productId);
    if (prod.isEmpty()) {
        QMessageBox::critical(this, "Error", "Could not load that product.");
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle("Edit product");
    dialog.setMinimumWidth(380);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout();
    layout->addLayout(form);

    auto *nameEdit = new QLineEdit(prod.value("name").toString(), &dialog);
    auto *skuEdit = new QLineEdit(prod.value("sku").toString(), &dialog);
    skuEdit->setPlaceholderText("Click here, then scan the barcode");

    auto *categoryBox = new QComboBox(&dialog);
    categoryBox->addItem("(none)", -1);
    for (const auto &cat : DatabaseManager::instance().getAllCategories())
        categoryBox->addItem(cat.value("name").toString(), cat.value("category_id"));
    const int catIndex = categoryBox->findData(prod.value("category_id").toInt());
    categoryBox->setCurrentIndex(catIndex >= 0 ? catIndex : 0);

    auto *costSpin = new QDoubleSpinBox(&dialog);
    costSpin->setRange(0, 1000000);
    costSpin->setDecimals(2);
    costSpin->setPrefix(currencySymbol() + " ");
    costSpin->setValue(prod.value("cost_price").toDouble());

    auto *priceSpin = new QDoubleSpinBox(&dialog);
    priceSpin->setRange(0, 1000000);
    priceSpin->setDecimals(2);
    priceSpin->setPrefix(currencySymbol() + " ");
    priceSpin->setValue(prod.value("selling_price").toDouble());

    auto *reorderSpin = new QSpinBox(&dialog);
    reorderSpin->setRange(0, 100000);
    reorderSpin->setValue(prod.value("reorder_level").toInt());

    auto *unitEdit = new QLineEdit(prod.value("unit").toString(), &dialog);

    auto *expiryEdit = new QDateEdit(&dialog);
    expiryEdit->setCalendarPopup(true);
    expiryEdit->setDisplayFormat("yyyy-MM-dd");
    expiryEdit->setMinimumDate(QDate(2000, 1, 1));
    expiryEdit->setSpecialValueText("No expiry");
    const QDate currentExpiry = QDate::fromString(prod.value("expiry_date").toString(), "yyyy-MM-dd");
    expiryEdit->setDate(currentExpiry.isValid() ? currentExpiry : expiryEdit->minimumDate());

    form->addRow("Name", nameEdit);
    form->addRow("SKU / Barcode", skuEdit);
    form->addRow("Category", categoryBox);
    form->addRow("Cost price", costSpin);
    form->addRow("Selling price", priceSpin);
    form->addRow("Reorder level", reorderSpin);
    form->addRow("Unit", unitEdit);
    form->addRow("Expiry date", expiryEdit);

    auto *note = new QLabel(
        QString("In stock: %1. Stock changes through Sales, Purchases and Expiry write-offs.")
            .arg(prod.value("quantity_in_stock").toInt()), &dialog);
    note->setStyleSheet("color: gray; font-size: 11px;");
    note->setWordWrap(true);
    layout->addWidget(note);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    // A barcode scanner presses Enter after each scan. Make sure that can't
    // trigger Save and close the window by accident.
    for (auto *b : buttons->buttons()) {
        if (auto *pb = qobject_cast<QPushButton*>(b)) {
            pb->setAutoDefault(false);
            pb->setDefault(false);
        }
    }
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    while (dialog.exec() == QDialog::Accepted) {
        if (nameEdit->text().trimmed().isEmpty()) {
            QMessageBox::warning(this, "Missing information", "Product name is required.");
            continue;
        }

        const bool ok = DatabaseManager::instance().updateProduct(
            productId,
            nameEdit->text().trimmed(),
            skuEdit->text().trimmed(),
            categoryBox->currentData().toInt(),
            costSpin->value(),
            priceSpin->value(),
            reorderSpin->value(),
            unitEdit->text().trimmed(),
            expiryEdit->date() == expiryEdit->minimumDate()
                ? QString() : expiryEdit->date().toString("yyyy-MM-dd"));

        if (!ok) {
            QMessageBox::critical(this, "Could not save",
                                  "Another product may already use that SKU/barcode. Each barcode can belong to one product only.");
            continue; // keep the dialog's values so they can fix the barcode
        }

        // Log what actually changed.
        QStringList changes;
        auto note = [&changes](const QString &label, const QString &before, const QString &after) {
            if (before != after)
                changes << QString("%1: %2 -> %3").arg(label, before.isEmpty() ? "(none)" : before,
                                                       after.isEmpty() ? "(none)" : after);
        };
        note("name", prod.value("name").toString(), nameEdit->text().trimmed());
        note("barcode", prod.value("sku").toString(), skuEdit->text().trimmed());
        note("cost", QString::number(prod.value("cost_price").toDouble(), 'f', 2), QString::number(costSpin->value(), 'f', 2));
        note("price", QString::number(prod.value("selling_price").toDouble(), 'f', 2), QString::number(priceSpin->value(), 'f', 2));
        note("reorder level", QString::number(prod.value("reorder_level").toInt()), QString::number(reorderSpin->value()));
        note("unit", prod.value("unit").toString(), unitEdit->text().trimmed());
        note("expiry", prod.value("expiry_date").toString(),
             expiryEdit->date() == expiryEdit->minimumDate() ? QString() : expiryEdit->date().toString("yyyy-MM-dd"));
        if (prod.value("category_id").toInt() != categoryBox->currentData().toInt())
            changes << "category changed";
        if (!changes.isEmpty())
            auditLog("Product edited", QString("%1 - %2").arg(nameEdit->text().trimmed(), changes.join("; ")));

        refreshProductTable();
        return;
    }
}

void MainWindow::onSetProductExpiryClicked()
{
    const int row = m_productTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "Select a product", "Click a product in the list first.");
        return;
    }

    const int productId = m_productTable->item(row, 0)->data(Qt::UserRole).toInt();
    const QString name = m_productTable->item(row, 1)->text();
    const QDate current = QDate::fromString(m_productTable->item(row, 8)->text(), "yyyy-MM-dd");

    QDialog dialog(this);
    dialog.setWindowTitle("Set expiry date");
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QString("Expiry date for %1:").arg(name), &dialog));

    auto *dateEdit = new QDateEdit(&dialog);
    dateEdit->setCalendarPopup(true);
    dateEdit->setDisplayFormat("yyyy-MM-dd");
    dateEdit->setMinimumDate(QDate(2000, 1, 1));
    dateEdit->setSpecialValueText("No expiry");
    dateEdit->setDate(current.isValid() ? current : dateEdit->minimumDate());
    layout->addWidget(dateEdit);

    auto *hint = new QLabel("Choose 'No expiry' (the earliest date) to clear it.", &dialog);
    hint->setStyleSheet("color: gray; font-size: 11px;");
    layout->addWidget(hint);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return;

    const QString expiry = dateEdit->date() == dateEdit->minimumDate()
                               ? QString() : dateEdit->date().toString("yyyy-MM-dd");
    if (!DatabaseManager::instance().setProductExpiry(productId, expiry)) {
        QMessageBox::critical(this, "Error", "Could not save the expiry date.");
        return;
    }
    auditLog("Expiry date set", QString("%1: %2").arg(name, expiry.isEmpty() ? "(cleared)" : expiry));
    refreshProductTable();
}

void MainWindow::refreshProductTable()
{
    const auto products = DatabaseManager::instance().getAllProducts();
    m_productTable->setRowCount(products.size());

    for (int row = 0; row < products.size(); ++row) {
        const auto &prod = products.at(row);
        auto *numberItem = new QTableWidgetItem(QString::number(row + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, prod.value("product_id"));
        m_productTable->setItem(row, 0, numberItem);
        m_productTable->setItem(row, 1, new QTableWidgetItem(prod.value("name").toString()));
        m_productTable->setItem(row, 2, new QTableWidgetItem(prod.value("category_name").toString()));
        m_productTable->setItem(row, 3, new QTableWidgetItem(prod.value("sku").toString()));
        m_productTable->setItem(row, 4, new QTableWidgetItem(
                                            QString::number(prod.value("cost_price").toDouble(), 'f', 2)));
        m_productTable->setItem(row, 5, new QTableWidgetItem(
                                            QString::number(prod.value("selling_price").toDouble(), 'f', 2)));

        auto *stockItem = new QTableWidgetItem(prod.value("quantity_in_stock").toString());
        const int qty = prod.value("quantity_in_stock").toInt();
        const int reorderLevel = prod.value("reorder_level").toInt();
        if (qty <= reorderLevel) {
            // Flag low stock so it's obvious at a glance without opening Reports.
            stockItem->setForeground(Qt::red);
            stockItem->setToolTip("At or below reorder level");
        }
        m_productTable->setItem(row, 6, stockItem);

        m_productTable->setItem(row, 7, new QTableWidgetItem(prod.value("reorder_level").toString()));

        // Expiry date, coloured by urgency.
        const QString expiryText = prod.value("expiry_date").toString();
        auto *expiryItem = new QTableWidgetItem(expiryText);
        const QDate expiryDate = QDate::fromString(expiryText, "yyyy-MM-dd");
        if (expiryDate.isValid()) {
            const int daysLeft = static_cast<int>(QDate::currentDate().daysTo(expiryDate));
            if (daysLeft < 0) {
                expiryItem->setForeground(QColor("#DC2626"));
                expiryItem->setToolTip("Expired");
            } else if (daysLeft <= 7) {
                expiryItem->setForeground(QColor("#EA580C"));
                expiryItem->setToolTip(QString("%1 day(s) left").arg(daysLeft));
            } else if (daysLeft <= expiryWarnDays()) {
                expiryItem->setForeground(QColor("#B45309"));
                expiryItem->setToolTip(QString("%1 day(s) left").arg(daysLeft));
            }
        }
        m_productTable->setItem(row, 8, expiryItem);
    }
    m_productTable->resizeColumnsToContents();
    refreshPosProductGrid();

    if (m_purProduct) {
        const int previousProductId = m_purProduct->currentData().toInt();
        m_purProduct->clear();
        for (const auto &prod : products)
            m_purProduct->addItem(prod.value("name").toString(), prod.value("product_id"));
        const int restoreIndex = m_purProduct->findData(previousProductId);
        if (restoreIndex != -1)
            m_purProduct->setCurrentIndex(restoreIndex);
    }

    refreshExpiryPage();
    refreshDashboard();
}

// ---------------------------------------------------------------------
// Sales / POS page
// ---------------------------------------------------------------------

namespace {
// Payment methods and their brand colors for the POS checkout buttons.
struct PaymentOption { QString label; QString bgColor; QString textColor; };
const QVector<PaymentOption> kPaymentOptions = {
    {"Cash",          "#16A34A", "white"},
    {"Airtel Money",  "#ED1C24", "white"},
    {"MTN Money",     "#FFCC00", "#4A3A00"},
    {"Zamtel Money",  "#00A651", "white"},
    {"Card",          "#1F2937", "white"},
    {"Credit",        "#7C3AED", "white"},
    };

// A small rotating palette for product-card image placeholders, since
// products don't have real photos — keeps the grid visually varied
// rather than every card looking identical.
const QVector<QString> kCardPlaceholderColors = {
    "#EAF3DE", "#FAEEDA", "#E6F1FB", "#FBEAF0", "#E1F5EE", "#FCEBEB"
};
}

QWidget* MainWindow::buildSalesPage()
{
    auto *page = new QWidget(m_pages);
    auto *outerLayout = new QVBoxLayout(page);

    // ---- Top bar: heading, barcode scan, search, cashier, customer ----
    auto *topRow = new QHBoxLayout();
    auto *heading = new QLabel("Point of Sale (POS)", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    topRow->addWidget(heading);
    topRow->addStretch();

    // Dedicated barcode field: handheld/USB scanners behave like a
    // keyboard, typing the barcode digits then an Enter keystroke, so
    // returnPressed is the trigger — no extra hardware integration needed.
    m_posBarcodeInput = new QLineEdit(page);
    m_posBarcodeInput->setPlaceholderText("Scan barcode...");
    m_posBarcodeInput->setMaximumWidth(180);
    m_posBarcodeInput->setClearButtonEnabled(true);
    connect(m_posBarcodeInput, &QLineEdit::returnPressed, this, &MainWindow::onScanBarcodeClicked);
    topRow->addWidget(m_posBarcodeInput);

    m_posSearch = new QLineEdit(page);
    m_posSearch->setPlaceholderText("Search products...");
    m_posSearch->setMaximumWidth(220);
    connect(m_posSearch, &QLineEdit::textChanged, this, &MainWindow::refreshPosProductGrid);
    topRow->addWidget(m_posSearch);

    m_posEmployee = new QComboBox(page);
    m_posEmployee->setToolTip("Cashier");
    topRow->addWidget(m_posEmployee);

    m_posCustomer = new QComboBox(page);
    m_posCustomer->setToolTip("Customer (optional, saved with the sale)");
    m_posCustomer->addItem("Walk-in customer", -1);
    topRow->addWidget(m_posCustomer);

    outerLayout->addLayout(topRow);

    // ---- Main split: product browser (left) + cart/checkout (right) ----
    auto *splitLayout = new QHBoxLayout();
    outerLayout->addLayout(splitLayout, 1);

    // ===== Left: category chips + product grid =====
    auto *leftColumn = new QVBoxLayout();

    m_posCategoryChipRow = new QWidget(page);
    auto *chipLayout = new QHBoxLayout(m_posCategoryChipRow);
    chipLayout->setContentsMargins(0, 0, 0, 0);
    chipLayout->addStretch(); // chips get inserted before this stretch
    leftColumn->addWidget(m_posCategoryChipRow);

    auto *scrollArea = new QScrollArea(page);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    m_posProductGrid = new QWidget(scrollArea);
    m_posProductGridLayout = new QGridLayout(m_posProductGrid);
    m_posProductGridLayout->setSpacing(10);
    scrollArea->setWidget(m_posProductGrid);
    leftColumn->addWidget(scrollArea, 1);

    splitLayout->addLayout(leftColumn, 3);

    // ===== Right: current sale cart + checkout =====
    auto *cartPanel = new QFrame(page);
    cartPanel->setStyleSheet("QFrame { background-color: white; border: 1px solid #E5E7EB; border-radius: 10px; }");
    cartPanel->setMinimumWidth(300);
    cartPanel->setMaximumWidth(340);
    auto *cartLayout = new QVBoxLayout(cartPanel);

    auto *cartHeading = new QLabel("Current Sale", cartPanel);
    cartHeading->setStyleSheet("font-size: 16px; font-weight: bold;");
    cartLayout->addWidget(cartHeading);

    m_posCartTable = new QTableWidget(cartPanel);
    m_posCartTable->setAlternatingRowColors(true);
    m_posCartTable->setColumnCount(4);
    m_posCartTable->setHorizontalHeaderLabels({"Product", "Qty", "Price", ""});
    m_posCartTable->horizontalHeader()->setStretchLastSection(false);
    m_posCartTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_posCartTable->setColumnWidth(1, 32);
    m_posCartTable->setColumnWidth(2, 55);
    m_posCartTable->setColumnWidth(3, 26);
    m_posCartTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_posCartTable->verticalHeader()->setVisible(false);
    cartLayout->addWidget(m_posCartTable, 1);

    // ---- Totals breakdown ----
    auto *totalsForm = new QFormLayout();
    m_posSubtotalLabel = new QLabel(currencySymbol() + " 0.00", cartPanel);
    totalsForm->addRow("Subtotal", m_posSubtotalLabel);

    m_posDiscountPercent = new QDoubleSpinBox(cartPanel);
    m_posDiscountPercent->setRange(0, 100);
    m_posDiscountPercent->setSuffix(" %");
    m_posDiscountPercent->setDecimals(1);
    connect(m_posDiscountPercent, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, &MainWindow::updatePosTotals);
    totalsForm->addRow("Discount", m_posDiscountPercent);

    m_posTaxLabel = new QLabel(currencySymbol() + " 0.00", cartPanel);
    totalsForm->addRow("Tax", m_posTaxLabel);
    cartLayout->addLayout(totalsForm);

    m_posTotalLabel = new QLabel("Total: " + currencySymbol() + " 0.00", cartPanel);
    m_posTotalLabel->setStyleSheet("font-size: 20px; font-weight: bold; color: #14532D;");
    cartLayout->addWidget(m_posTotalLabel);

    // ---- Payment method buttons ----
    auto *payHeading = new QLabel("Payment Method", cartPanel);
    payHeading->setStyleSheet("font-size: 11px; color: #6B7280; margin-top: 6px;");
    cartLayout->addWidget(payHeading);

    auto *payGrid = new QGridLayout();
    payGrid->setSpacing(6);
    m_posPaymentButtons.clear();
    for (int i = 0; i < kPaymentOptions.size(); ++i) {
        const auto &opt = kPaymentOptions.at(i);
        auto *btn = new QPushButton(opt.label, cartPanel);
        btn->setCheckable(true);
        btn->setAutoExclusive(true);
        btn->setProperty("paymentLabel", opt.label);
        btn->setStyleSheet(QString(
                               "QPushButton { background-color: %1; color: %2; border: none; border-radius: 6px; padding: 6px; font-size: 11px; }"
                               "QPushButton:checked { border: 2px solid #14532D; font-weight: bold; }"
                               ).arg(opt.bgColor, opt.textColor));
        m_posPaymentButtons.append(btn);
        // Three buttons per row: Cash / Airtel / MTN, then Zamtel / Card / Credit.
        payGrid->addWidget(btn, i / 3, (i % 3) * 2, 1, 2);
        connect(btn, &QPushButton::clicked, this, &MainWindow::updatePosChange);
    }
    m_posPaymentButtons.first()->setChecked(true); // default to Cash
    cartLayout->addLayout(payGrid);

    // ---- Amount paid / change ----
    auto *payRow = new QHBoxLayout();
    m_posAmountPaid = new QDoubleSpinBox(cartPanel);
    m_posAmountPaid->setRange(0, 10000000);
    m_posAmountPaid->setPrefix(currencySymbol() + " ");
    m_posAmountPaid->setDecimals(2);
    connect(m_posAmountPaid, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, &MainWindow::updatePosChange);
    m_posChangeDisplay = new QLineEdit(cartPanel);
    m_posChangeDisplay->setReadOnly(true);
    m_posChangeDisplay->setPlaceholderText("Change");
    payRow->addWidget(m_posAmountPaid);
    payRow->addWidget(m_posChangeDisplay);
    cartLayout->addLayout(payRow);

    // ---- Hold / Resume / Clear ----
    auto *cartActionsRow = new QHBoxLayout();
    m_posHoldBtn = new QPushButton("Hold Sale", cartPanel);
    connect(m_posHoldBtn, &QPushButton::clicked, this, &MainWindow::onHoldSaleClicked);
    m_posResumeBtn = new QPushButton("Resume Sale", cartPanel);
    m_posResumeBtn->setEnabled(false);
    connect(m_posResumeBtn, &QPushButton::clicked, this, &MainWindow::onResumeSaleClicked);
    auto *clearBtn = new QPushButton("Clear Cart", cartPanel);
    connect(clearBtn, &QPushButton::clicked, this, &MainWindow::onClearCartClicked);
    cartActionsRow->addWidget(m_posHoldBtn);
    cartActionsRow->addWidget(m_posResumeBtn);
    cartActionsRow->addWidget(clearBtn);
    cartLayout->addLayout(cartActionsRow);

    // ---- Complete sale / print receipt ----
    auto *completeBtn = new QPushButton("Complete Sale", cartPanel);
    completeBtn->setMinimumHeight(40);
    completeBtn->setStyleSheet("font-size: 14px;");
    connect(completeBtn, &QPushButton::clicked, this, &MainWindow::onCompleteSaleClicked);
    cartLayout->addWidget(completeBtn);

    auto *printBtn = new QPushButton("Print Receipt", cartPanel);
    connect(printBtn, &QPushButton::clicked, this, &MainWindow::onPrintReceiptClicked);
    cartLayout->addWidget(printBtn);

    splitLayout->addWidget(cartPanel);

    return page;
}

void MainWindow::onCategoryChipClicked(int categoryId)
{
    m_posSelectedCategoryId = categoryId;
    refreshPosProductGrid();
}

void MainWindow::refreshPosProductGrid()
{
    if (!m_posProductGrid)
        return;

    // Rebuild the category chip row (cheap — there are only a handful).
    auto *chipLayout = qobject_cast<QHBoxLayout*>(m_posCategoryChipRow->layout());
    for (auto *btn : m_posCategoryChips) {
        chipLayout->removeWidget(btn);
        btn->deleteLater();
    }
    m_posCategoryChips.clear();

    auto makeChip = [this, chipLayout](const QString &label, int categoryId) {
        auto *chip = new QPushButton(label, m_posCategoryChipRow);
        chip->setCheckable(true);
        chip->setAutoExclusive(true);
        chip->setChecked(categoryId == m_posSelectedCategoryId);
        chip->setStyleSheet(
            "QPushButton { background-color: white; border: 1px solid #D1D5DB; border-radius: 12px; "
            "padding: 4px 12px; font-size: 11px; color: #374151; }"
            "QPushButton:checked { background-color: #16A34A; color: white; border: none; }"
            );
        connect(chip, &QPushButton::clicked, this, [this, categoryId]() {
            onCategoryChipClicked(categoryId);
        });
        chipLayout->insertWidget(chipLayout->count() - 1, chip);
        m_posCategoryChips.append(chip);
    };

    makeChip("All", -1);
    const auto categories = DatabaseManager::instance().getAllCategories();
    for (const auto &cat : categories)
        makeChip(cat.value("name").toString(), cat.value("category_id").toInt());

    // Rebuild the product card grid, filtered by category + search text.
    QLayoutItem *item;
    while ((item = m_posProductGridLayout->takeAt(0)) != nullptr) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }

    const auto products = DatabaseManager::instance().getAllProducts();
    const QString searchText = m_posSearch ? m_posSearch->text().trimmed().toLower() : QString();

    int row = 0, col = 0;
    const int columns = 4;
    int colorIndex = 0;

    for (const auto &prod : products) {
        if (m_posSelectedCategoryId != -1 && prod.value("category_id").toInt() != m_posSelectedCategoryId)
            continue;
        if (!searchText.isEmpty() && !prod.value("name").toString().toLower().contains(searchText))
            continue;

        const int productId = prod.value("product_id").toInt();
        const QString name = prod.value("name").toString();
        const double price = prod.value("selling_price").toDouble();
        const int stock = prod.value("quantity_in_stock").toInt();
        const int reorderLevel = prod.value("reorder_level").toInt();

        auto *card = new QFrame(m_posProductGrid);
        card->setStyleSheet("QFrame { background-color: white; border: 1px solid #E5E7EB; border-radius: 10px; }");
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(10, 10, 10, 10);
        cardLayout->setSpacing(4);

        auto *imagePlaceholder = new QLabel(card);
        imagePlaceholder->setFixedHeight(56);
        imagePlaceholder->setStyleSheet(QString(
                                            "background-color: %1; border-radius: 6px;"
                                            ).arg(kCardPlaceholderColors.at(colorIndex % kCardPlaceholderColors.size())));
        colorIndex++;
        cardLayout->addWidget(imagePlaceholder);

        auto *nameLabel = new QLabel(name, card);
        nameLabel->setWordWrap(true);
        nameLabel->setStyleSheet("font-size: 12px; font-weight: 500;");
        cardLayout->addWidget(nameLabel);

        auto *priceLabel = new QLabel(QString(currencySymbol() + " %1").arg(price, 0, 'f', 2), card);
        priceLabel->setStyleSheet("font-size: 13px; font-weight: bold; color: #14532D;");
        cardLayout->addWidget(priceLabel);

        auto *bottomRow = new QHBoxLayout();
        auto *stockLabel = new QLabel(QString("Stock: %1").arg(stock), card);
        stockLabel->setStyleSheet(stock <= reorderLevel
                                      ? "font-size: 10px; color: #DC2626;"
                                      : "font-size: 10px; color: #6B7280;");
        bottomRow->addWidget(stockLabel);
        bottomRow->addStretch();

        auto *addBtn = new QPushButton("+", card);
        addBtn->setFixedSize(26, 26);
        addBtn->setStyleSheet("border-radius: 6px; padding: 0; font-size: 14px;");
        connect(addBtn, &QPushButton::clicked, this, [this, productId, name, price]() {
            onAddToCartClicked(productId, name, price);
        });
        bottomRow->addWidget(addBtn);
        cardLayout->addLayout(bottomRow);

        m_posProductGridLayout->addWidget(card, row, col);
        col++;
        if (col >= columns) { col = 0; row++; }
    }
    m_posProductGridLayout->setRowStretch(row + 1, 1); // push cards to the top
}

void MainWindow::onAddToCartClicked(int productId, const QString &productName, double unitPrice)
{
    // Guard against adding more than is in stock, checked against the
    // live product record (not just what's already sitting in the cart).
    const QVariantMap product = DatabaseManager::instance().getProductById(productId);
    const int inStock = product.value("quantity_in_stock").toInt();

    int alreadyInCart = 0;
    for (const auto &line : m_cart)
        if (line.productId == productId)
            alreadyInCart += line.quantity;

    if (alreadyInCart + 1 > inStock) {
        QMessageBox::warning(this, "Insufficient stock",
                             QString("Only %1 in stock (%2 already in cart).").arg(inStock).arg(alreadyInCart));
        return;
    }

    // Expiry check: don't sell expired stock by accident.
    const QDate expiry = QDate::fromString(product.value("expiry_date").toString(), "yyyy-MM-dd");
    if (expiry.isValid() && expiry < QDate::currentDate()) {
        const auto choice = QMessageBox::question(
            this, "Expired product",
            QString("%1 expired on %2.\nAdd it to the sale anyway?").arg(productName, expiry.toString("yyyy-MM-dd")),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (choice != QMessageBox::Yes)
            return;
    }

    bool merged = false;
    for (auto &line : m_cart) {
        if (line.productId == productId) {
            line.quantity += 1;
            merged = true;
            break;
        }
    }
    if (!merged)
        m_cart.append({productId, productName, 1, unitPrice});

    refreshCartTable();
}

void MainWindow::onScanBarcodeClicked()
{
    if (!m_posBarcodeInput)
        return;

    const QString code = m_posBarcodeInput->text().trimmed();
    m_posBarcodeInput->clear();

    if (code.isEmpty())
        return;

    // No dedicated barcode column exists yet — SKU doubles as the
    // barcode/lookup key, matching what's shown on the Products page.
    // Matched case-insensitively so scanners/keyboards that send
    // different letter case still find the product.
    const auto products = DatabaseManager::instance().getAllProducts();

    QVariantMap match;
    for (const auto &prod : products) {
        if (prod.value("sku").toString().compare(code, Qt::CaseInsensitive) == 0) {
            match = prod;
            break;
        }
    }

    if (match.isEmpty()) {
        QMessageBox::warning(this, "Product not found",
                             QString("No product matches barcode/SKU \"%1\".").arg(code));
        m_posBarcodeInput->setFocus();
        return;
    }

    onAddToCartClicked(
        match.value("product_id").toInt(),
        match.value("name").toString(),
        match.value("selling_price").toDouble());

    // Keep focus in the barcode field so the next scan can go straight in.
    m_posBarcodeInput->setFocus();
}

void MainWindow::refreshCartTable()
{
    m_posCartTable->setRowCount(m_cart.size());

    for (int row = 0; row < m_cart.size(); ++row) {
        const auto &line = m_cart.at(row);
        m_posCartTable->setItem(row, 0, new QTableWidgetItem(line.productName));
        m_posCartTable->setItem(row, 1, new QTableWidgetItem(QString::number(line.quantity)));
        m_posCartTable->setItem(row, 2, new QTableWidgetItem(
                                            QString::number(line.quantity * line.unitPrice, 'f', 2)));

        auto *deleteBtn = new QPushButton("x", m_posCartTable);
        deleteBtn->setFixedSize(22, 22);
        deleteBtn->setStyleSheet("background-color: #FEE2E2; color: #DC2626; border-radius: 4px; padding: 0;");
        const int productId = line.productId;
        connect(deleteBtn, &QPushButton::clicked, this, [this, productId]() {
            for (int i = 0; i < m_cart.size(); ++i) {
                if (m_cart.at(i).productId == productId) {
                    m_cart.removeAt(i);
                    break;
                }
            }
            refreshCartTable();
        });
        m_posCartTable->setCellWidget(row, 3, deleteBtn);
    }

    updatePosTotals();
}

void MainWindow::updatePosTotals()
{
    double subtotal = 0.0;
    for (const auto &line : m_cart)
        subtotal += line.quantity * line.unitPrice;

    const double discountPercent = m_posDiscountPercent ? m_posDiscountPercent->value() : 0.0;
    const double discountAmount = subtotal * (discountPercent / 100.0);
    const double taxRatePercent = DatabaseManager::instance().getSetting("tax_rate_percent", "16").toDouble();
    const double taxAmount = (subtotal - discountAmount) * (taxRatePercent / 100.0);
    const double total = subtotal - discountAmount + taxAmount;

    if (m_posSubtotalLabel)
        m_posSubtotalLabel->setText(QString(currencySymbol() + " %1").arg(subtotal, 0, 'f', 2));
    if (m_posTaxLabel)
        m_posTaxLabel->setText(QString(currencySymbol() + " %1").arg(taxAmount, 0, 'f', 2));
    if (m_posTotalLabel)
        m_posTotalLabel->setText(QString(QString("Total: ") + currencySymbol() + " %1").arg(total, 0, 'f', 2));

    updatePosChange();
}

void MainWindow::updatePosChange()
{
    if (!m_posTotalLabel || !m_posAmountPaid || !m_posChangeDisplay)
        return;

    // FIX: calculate from the cart instead of parsing the label text.
    double subtotal = 0.0;
    for (const auto &line : m_cart)
        subtotal += line.quantity * line.unitPrice;
    const double discount = subtotal * (m_posDiscountPercent->value() / 100.0);
    const double taxRate = DatabaseManager::instance().getSetting("tax_rate_percent", "16").toDouble();
    const double total = (subtotal - discount) * (1.0 + taxRate / 100.0);
    const double change = m_posAmountPaid->value() - total;

    bool creditSelected = false;
    for (auto *btn : m_posPaymentButtons) {
        if (btn->isChecked() && btn->property("paymentLabel").toString() == "Credit")
            creditSelected = true;
    }

    if (creditSelected) {
        // On credit, whatever isn't paid now goes on the customer's account.
        const double owed = std::max(0.0, total - m_posAmountPaid->value());
        m_posChangeDisplay->setText(QString("On credit: " + currencySymbol() + " %1").arg(owed, 0, 'f', 2));
        m_posChangeDisplay->setStyleSheet("color: #7C3AED;");
        return;
    }

    m_posChangeDisplay->setText(QString(currencySymbol() + " %1").arg(change, 0, 'f', 2));
    m_posChangeDisplay->setStyleSheet(change < 0 ? "color: #DC2626;" : "color: #16A34A;");
}

void MainWindow::onHoldSaleClicked()
{
    if (m_cart.isEmpty()) {
        QMessageBox::information(this, "Nothing to hold", "The cart is already empty.");
        return;
    }
    m_heldSales.append(m_cart);
    m_cart.clear();
    refreshCartTable();
    m_posResumeBtn->setEnabled(!m_heldSales.isEmpty());
    QMessageBox::information(this, "Sale held", "The cart has been held. Use Resume Sale to bring it back.");
}

void MainWindow::onResumeSaleClicked()
{
    if (m_heldSales.isEmpty())
        return;

    if (!m_cart.isEmpty()) {
        const auto choice = QMessageBox::question(this, "Replace current cart?",
                                                  "Resuming a held sale will replace what's currently in the cart. Continue?",
                                                  QMessageBox::Yes | QMessageBox::No);
        if (choice != QMessageBox::Yes)
            return;
    }

    m_cart = m_heldSales.takeLast();
    refreshCartTable();
    m_posResumeBtn->setEnabled(!m_heldSales.isEmpty());
}

void MainWindow::onClearCartClicked()
{
    if (m_cart.isEmpty())
        return;
    m_cart.clear();
    refreshCartTable();
}

void MainWindow::onCompleteSaleClicked()
{
    if (m_cart.isEmpty()) {
        QMessageBox::warning(this, "Empty cart", "Add at least one product before completing the sale.");
        return;
    }
    if (m_posEmployee->count() == 0) {
        QMessageBox::warning(this, "No cashier", "Add an employee first so a cashier can be selected.");
        return;
    }

    const int employeeId = m_posEmployee->currentData().toInt();

    QString paymentMethod = "Cash";
    for (auto *btn : m_posPaymentButtons) {
        if (btn->isChecked()) {
            paymentMethod = btn->property("paymentLabel").toString();
            break;
        }
    }

    double subtotal = 0.0;
    for (const auto &line : m_cart)
        subtotal += line.quantity * line.unitPrice;

    const double discountPercent = m_posDiscountPercent->value();
    const double discountAmount = subtotal * (discountPercent / 100.0);
    const double taxRatePercent = DatabaseManager::instance().getSetting("tax_rate_percent", "16").toDouble();
    const double taxAmount = (subtotal - discountAmount) * (taxRatePercent / 100.0);
    const double extraCharge = taxAmount - discountAmount; // net adjustment to the recorded total
    const double total = subtotal + extraCharge;

    // Credit sales: need a named customer, and must stay within their limit.
    const double amountPaidNow = m_posAmountPaid->value();
    const int saleCustomerId = m_posCustomer->currentData().toInt();
    if (paymentMethod == "Credit") {
        if (saleCustomerId <= 0) {
            QMessageBox::warning(this, "Customer required",
                                 "Select a named customer to sell on credit. Walk-in customers can't buy on credit.");
            return;
        }
        if (amountPaidNow >= total - 0.005) {
            QMessageBox::information(this, "Fully paid",
                                     "The customer is paying the full amount now. Choose Cash or another payment method instead of Credit.");
            return;
        }
        double creditLimit = 0.0;
        for (const auto &cust : DatabaseManager::instance().getAllCustomersWithBalance()) {
            if (cust.value("customer_id").toInt() == saleCustomerId) {
                creditLimit = cust.value("credit_limit").toDouble();
                break;
            }
        }
        const double owedBefore = DatabaseManager::instance().getCustomerBalance(saleCustomerId);
        const double addedNow = total - amountPaidNow;
        if (owedBefore + addedNow > creditLimit + 0.005) {
            QMessageBox::warning(this, "Credit limit exceeded",
                                 QString("%1 already owes %2 %3. This sale would add %2 %4.\n"
                                         "Their credit limit is %2 %5.\n\n"
                                         "Take more money now, reduce the cart, or raise the limit on the Customers page.")
                                     .arg(m_posCustomer->currentText(), currencySymbol())
                                     .arg(owedBefore, 0, 'f', 2).arg(addedNow, 0, 'f', 2).arg(creditLimit, 0, 'f', 2));
            return;
        }
    }

    // FIX: block underpaid cash sales.
    if (paymentMethod == "Cash" && m_posAmountPaid->value() < total - 0.005) {
        QMessageBox::warning(this, "Not enough paid",
                             QString("The amount paid is less than the total of %1 %2.")
                                 .arg(currencySymbol()).arg(total, 0, 'f', 2));
        return;
    }

    // Mobile money: record the transaction ID so the payment can be matched later.
    QString paymentReference;
    if (isMobileMoney(paymentMethod)) {
        paymentReference = askMobileMoneyReference(this, paymentMethod, total);
        if (paymentReference.isEmpty())
            return; // cancelled: the sale stays in the cart
    }

    QList<DatabaseManager::SaleLineInput> items;
    for (const auto &line : m_cart)
        items.append({line.productId, line.quantity, line.unitPrice});

    const int saleId = DatabaseManager::instance().recordSale(
        employeeId,
        QDate::currentDate().toString("yyyy-MM-dd"),
        QTime::currentTime().toString("HH:mm:ss"),
        paymentMethod,
        items,
        extraCharge,
        m_posCustomer->currentData().toInt(), // -1 for walk-in, else the selected customer_id
        paymentReference);

    if (saleId != -1 && paymentMethod == "Credit" && amountPaidNow > 0.0) {
        // Money handed over at the till is recorded as a first repayment.
        DatabaseManager::instance().recordCreditPayment(
            saleCustomerId, amountPaidNow, QDate::currentDate().toString("yyyy-MM-dd"),
            "Cash", employeeId, QString("Paid at sale #%1").arg(saleId));
    }

    if (saleId == -1) {
        QMessageBox::critical(this, "Sale failed",
                              "Could not complete the sale. Stock may have changed — please review the cart and try again.");
        return;
    }

    if (paymentMethod == "Credit") {
        auditLog("Credit sale", QString("Sale #%1 to %2, total %3 %4, paid now %3 %5")
                                    .arg(saleId).arg(m_posCustomer->currentText(), currencySymbol())
                                    .arg(total, 0, 'f', 2).arg(amountPaidNow, 0, 'f', 2));
    }

    // Build a simple text receipt for the Print Receipt button / preview.
    const QString customerName = m_posCustomer->currentData().toInt() == -1
                                     ? "Walk-in customer" : m_posCustomer->currentText();
    const QString storeName = DatabaseManager::instance().getSetting("store_name", "GMS Grocery");

    QString receipt;
    receipt += storeName + "\n";
    receipt += QString("Sale #%1   %2 %3\n").arg(saleId)
                   .arg(QDate::currentDate().toString("yyyy-MM-dd"), QTime::currentTime().toString("HH:mm"));
    receipt += QString("Customer: %1\n").arg(customerName);
    receipt += "----------------------------------\n";
    for (const auto &line : m_cart) {
        receipt += QString("%1 x%2  " + currencySymbol() + "%3\n")
        .arg(line.productName, -18).arg(line.quantity)
            .arg(line.quantity * line.unitPrice, 0, 'f', 2);
    }
    receipt += "----------------------------------\n";
    receipt += QString(QString("Subtotal:  ") + currencySymbol() + " %1\n").arg(subtotal, 0, 'f', 2);
    receipt += QString(QString("Discount:  ") + currencySymbol() + " %1\n").arg(discountAmount, 0, 'f', 2);
    receipt += QString(QString("Tax:       ") + currencySymbol() + " %1\n").arg(taxAmount, 0, 'f', 2);
    receipt += QString(QString("TOTAL:     ") + currencySymbol() + " %1\n").arg(total, 0, 'f', 2);
    receipt += QString("Paid via:  %1\n").arg(paymentMethod);
    if (!paymentReference.isEmpty())
        receipt += QString("Ref:       %1\n").arg(paymentReference);
    if (paymentMethod == "Credit") {
        receipt += QString("Paid now:  %1 %2\n").arg(currencySymbol()).arg(amountPaidNow, 0, 'f', 2);
        receipt += QString("Balance owed: %1 %2\n").arg(currencySymbol())
                       .arg(DatabaseManager::instance().getCustomerBalance(saleCustomerId), 0, 'f', 2);
    }
    m_lastReceiptText = receipt;

    QMessageBox::information(this, "Sale complete", receipt);

    m_cart.clear();
    m_posDiscountPercent->setValue(0);
    m_posAmountPaid->setValue(0);
    m_posCustomer->setCurrentIndex(0);
    refreshCustomerTable(); // balances changed
    refreshCartTable();
    refreshProductTable(); // stock levels changed (also refreshes the dashboard)
}

void MainWindow::onPrintReceiptClicked()
{
    if (m_lastReceiptText.isEmpty()) {
        QMessageBox::information(this, "No receipt yet", "Complete a sale first to generate a receipt.");
        return;
    }

    QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dialog(&printer, this);
    dialog.setWindowTitle("Print Receipt");
    // Opens Windows' print dialog — pick a physical receipt printer, or
    // "Microsoft Print to PDF" to save it as a PDF file instead.
    if (dialog.exec() != QDialog::Accepted)
        return;

    QTextDocument doc;
    doc.setDefaultFont(QFont("Consolas", 10));
    doc.setPlainText(m_lastReceiptText);
    doc.print(&printer);
}

// ---------------------------------------------------------------------
// Suppliers page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildSuppliersPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Suppliers", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *splitLayout = new QHBoxLayout();
    mainLayout->addLayout(splitLayout, 1);

    auto *formFrame = new QFrame(page);
    formFrame->setFrameShape(QFrame::StyledPanel);
    formFrame->setFixedWidth(300);
    auto *form = new QFormLayout(formFrame);

    m_supName = new QLineEdit(formFrame);
    m_supContactPerson = new QLineEdit(formFrame);
    m_supPhone = new QLineEdit(formFrame);
    m_supEmail = new QLineEdit(formFrame);
    m_supAddress = new QLineEdit(formFrame);

    form->addRow("Name", m_supName);
    form->addRow("Contact person", m_supContactPerson);
    form->addRow("Phone", m_supPhone);
    form->addRow("Email", m_supEmail);
    form->addRow("Address", m_supAddress);

    auto *addBtn = new QPushButton("Add Supplier", formFrame);
    connect(addBtn, &QPushButton::clicked, this, &MainWindow::onAddSupplierClicked);
    form->addRow(addBtn);

    splitLayout->addWidget(formFrame);

    m_supplierTable = new QTableWidget(page);
    m_supplierTable->setAlternatingRowColors(true);
    m_supplierTable->setColumnCount(5);
    m_supplierTable->setHorizontalHeaderLabels({"No.", "Name", "Contact Person", "Phone", "Email"});
    m_supplierTable->horizontalHeader()->setStretchLastSection(true);
    m_supplierTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_supplierTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    splitLayout->addWidget(m_supplierTable, 1);

    return page;
}

void MainWindow::onAddSupplierClicked()
{
    if (m_supName->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, "Missing information", "Supplier name is required.");
        return;
    }

    const int newId = DatabaseManager::instance().addSupplier(
        m_supName->text().trimmed(),
        m_supContactPerson->text().trimmed(),
        m_supPhone->text().trimmed(),
        m_supEmail->text().trimmed(),
        m_supAddress->text().trimmed());

    if (newId == -1) {
        QMessageBox::critical(this, "Error", "Could not add supplier.");
        return;
    }

    m_supName->clear();
    m_supContactPerson->clear();
    m_supPhone->clear();
    m_supEmail->clear();
    m_supAddress->clear();

    refreshSupplierTable();
    refreshSupplierComboBoxes();
}

void MainWindow::refreshSupplierTable()
{
    const auto suppliers = DatabaseManager::instance().getAllSuppliers();
    m_supplierTable->setRowCount(suppliers.size());

    for (int row = 0; row < suppliers.size(); ++row) {
        const auto &sup = suppliers.at(row);
        auto *numberItem = new QTableWidgetItem(QString::number(row + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, sup.value("supplier_id"));
        m_supplierTable->setItem(row, 0, numberItem);
        m_supplierTable->setItem(row, 1, new QTableWidgetItem(sup.value("name").toString()));
        m_supplierTable->setItem(row, 2, new QTableWidgetItem(sup.value("contact_person").toString()));
        m_supplierTable->setItem(row, 3, new QTableWidgetItem(sup.value("phone").toString()));
        m_supplierTable->setItem(row, 4, new QTableWidgetItem(sup.value("email").toString()));
    }
    m_supplierTable->resizeColumnsToContents();
}

void MainWindow::refreshSupplierComboBoxes()
{
    if (!m_purSupplier)
        return;

    const auto suppliers = DatabaseManager::instance().getAllSuppliers();
    m_purSupplier->clear();
    for (const auto &sup : suppliers)
        m_purSupplier->addItem(sup.value("name").toString(), sup.value("supplier_id"));
}

// ---------------------------------------------------------------------
// Purchases page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildPurchasesPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Purchases", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    // ---- Top row: supplier + received-by employee ----
    auto *topForm = new QFormLayout();
    m_purSupplier = new QComboBox(page);
    m_purEmployee = new QComboBox(page);
    topForm->addRow("Supplier", m_purSupplier);
    topForm->addRow("Received by", m_purEmployee);
    mainLayout->addLayout(topForm);

    // ---- Add-to-cart row ----
    auto *addRow = new QHBoxLayout();
    m_purProduct = new QComboBox(page);
    m_purProduct->setMinimumWidth(220);
    m_purQuantity = new QSpinBox(page);
    m_purQuantity->setRange(1, 1000000);
    m_purUnitCost = new QDoubleSpinBox(page);
    m_purUnitCost->setRange(0, 1000000);
    m_purUnitCost->setPrefix(currencySymbol() + " ");
    m_purUnitCost->setDecimals(2);

    auto *addToCartBtn = new QPushButton("Add to Purchase", page);
    connect(addToCartBtn, &QPushButton::clicked, this, &MainWindow::onAddToPurchaseCartClicked);

    addRow->addWidget(new QLabel("Product:", page));
    addRow->addWidget(m_purProduct);
    addRow->addWidget(new QLabel("Qty:", page));
    addRow->addWidget(m_purQuantity);
    addRow->addWidget(new QLabel("Unit cost:", page));
    addRow->addWidget(m_purUnitCost);
    addRow->addWidget(addToCartBtn);
    addRow->addStretch();
    mainLayout->addLayout(addRow);

    // ---- Cart table ----
    m_purCartTable = new QTableWidget(page);
    m_purCartTable->setAlternatingRowColors(true);
    m_purCartTable->setColumnCount(5);
    m_purCartTable->setHorizontalHeaderLabels({"No.", "Product", "Qty", "Unit Cost", "Subtotal"});
    m_purCartTable->horizontalHeader()->setStretchLastSection(true);
    m_purCartTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mainLayout->addWidget(m_purCartTable, 1);

    // ---- Total + complete ----
    auto *bottomRow = new QHBoxLayout();
    m_purTotalLabel = new QLabel("Total: " + currencySymbol() + " 0.00", page);
    m_purTotalLabel->setStyleSheet("font-size: 18px; font-weight: bold;");
    auto *completeBtn = new QPushButton("Complete Purchase", page);
    completeBtn->setMinimumHeight(36);
    connect(completeBtn, &QPushButton::clicked, this, &MainWindow::onCompletePurchaseClicked);

    bottomRow->addWidget(m_purTotalLabel);
    bottomRow->addStretch();
    bottomRow->addWidget(completeBtn);
    mainLayout->addLayout(bottomRow);

    return page;
}

void MainWindow::onAddToPurchaseCartClicked()
{
    if (m_purProduct->count() == 0) {
        QMessageBox::warning(this, "No products", "Add a product first.");
        return;
    }

    const int productId = m_purProduct->currentData().toInt();
    const QString productName = m_purProduct->currentText();
    const int quantity = m_purQuantity->value();
    const double unitCost = m_purUnitCost->value();

    bool merged = false;
    for (auto &line : m_purchaseCart) {
        if (line.productId == productId) {
            line.quantity += quantity;
            merged = true;
            break;
        }
    }
    if (!merged)
        m_purchaseCart.append({productId, productName, quantity, unitCost});

    refreshPurchaseCartTable();
}

void MainWindow::refreshPurchaseCartTable()
{
    m_purCartTable->setRowCount(m_purchaseCart.size());
    double total = 0.0;

    for (int row = 0; row < m_purchaseCart.size(); ++row) {
        const auto &line = m_purchaseCart.at(row);
        const double subtotal = line.quantity * line.unitCost;
        total += subtotal;

        auto *numberItem = new QTableWidgetItem(QString::number(row + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        m_purCartTable->setItem(row, 0, numberItem);
        m_purCartTable->setItem(row, 1, new QTableWidgetItem(line.productName));
        m_purCartTable->setItem(row, 2, new QTableWidgetItem(QString::number(line.quantity)));
        m_purCartTable->setItem(row, 3, new QTableWidgetItem(QString::number(line.unitCost, 'f', 2)));
        m_purCartTable->setItem(row, 4, new QTableWidgetItem(QString::number(subtotal, 'f', 2)));
    }
    m_purCartTable->resizeColumnsToContents();
    m_purTotalLabel->setText(QString(QString("Total: ") + currencySymbol() + " %1").arg(total, 0, 'f', 2));
}

void MainWindow::onCompletePurchaseClicked()
{
    if (m_purchaseCart.isEmpty()) {
        QMessageBox::warning(this, "Empty cart", "Add at least one product before completing the purchase.");
        return;
    }
    if (m_purSupplier->count() == 0) {
        QMessageBox::warning(this, "No supplier", "Add a supplier first.");
        return;
    }
    if (m_purEmployee->count() == 0) {
        QMessageBox::warning(this, "No employee", "Add an employee first so you can record who received the stock.");
        return;
    }

    const int supplierId = m_purSupplier->currentData().toInt();
    const int employeeId = m_purEmployee->currentData().toInt();

    QList<DatabaseManager::PurchaseLineInput> items;
    for (const auto &line : m_purchaseCart)
        items.append({line.productId, line.quantity, line.unitCost});

    const int purchaseId = DatabaseManager::instance().recordPurchase(
        supplierId, employeeId, QDate::currentDate().toString("yyyy-MM-dd"), items);

    if (purchaseId == -1) {
        QMessageBox::critical(this, "Purchase failed", "Could not record the purchase. Please try again.");
        return;
    }

    auditLog("Purchase recorded", QString("Purchase #%1, %2").arg(purchaseId).arg(m_purTotalLabel->text()));
    QMessageBox::information(this, "Purchase recorded",
                             QString("Purchase #%1 saved.\n%2").arg(purchaseId).arg(m_purTotalLabel->text()));

    m_purchaseCart.clear();
    refreshPurchaseCartTable();
    refreshProductTable(); // stock levels increased (also refreshes the dashboard)
}

// ---------------------------------------------------------------------
// Reports page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildReportsPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Reports", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    // ---- Month/year selector ----
    auto *selectorRow = new QHBoxLayout();
    m_repMonth = new QSpinBox(page);
    m_repMonth->setRange(1, 12);
    m_repMonth->setValue(QDate::currentDate().month());
    m_repYear = new QSpinBox(page);
    m_repYear->setRange(2020, 2100);
    m_repYear->setValue(QDate::currentDate().year());

    auto *generateBtn = new QPushButton("Generate Report", page);
    connect(generateBtn, &QPushButton::clicked, this, &MainWindow::onGenerateReportClicked);

    selectorRow->addWidget(new QLabel("Month:", page));
    selectorRow->addWidget(m_repMonth);
    selectorRow->addWidget(new QLabel("Year:", page));
    selectorRow->addWidget(m_repYear);
    selectorRow->addWidget(generateBtn);
    selectorRow->addStretch();
    mainLayout->addLayout(selectorRow);

    // ---- Summary cards ----
    auto *cardsRow = new QHBoxLayout();
    auto makeCard = [page](const QString &title, QLabel *&valueLabel,
                           const QString &iconResource, const QString &bgColor) {
        auto *card = new QFrame(page);
        card->setStyleSheet(QString(
                                "QFrame { background-color: %1; border: none; border-radius: 12px; }"
                                ).arg(bgColor));
        card->setMinimumHeight(90);

        auto *outer = new QHBoxLayout(card);
        outer->setContentsMargins(16, 14, 16, 14);
        outer->setSpacing(12);

        auto *iconBadge = new QLabel(card);
        iconBadge->setFixedSize(44, 44);
        iconBadge->setAlignment(Qt::AlignCenter);
        iconBadge->setStyleSheet("background-color: rgba(255,255,255,60); border-radius: 22px;");
        iconBadge->setPixmap(whiteTintedIcon(":/icons/" + iconResource).pixmap(24, 24));
        outer->addWidget(iconBadge);

        auto *textLayout = new QVBoxLayout();
        textLayout->setSpacing(2);
        auto *titleLabel = new QLabel(title, card);
        titleLabel->setStyleSheet("color: rgba(255,255,255,220); font-size: 12px; font-weight: 500;");
        valueLabel = new QLabel(currencySymbol() + " 0.00", card);
        valueLabel->setStyleSheet("color: white; font-size: 18px; font-weight: bold;");
        textLayout->addWidget(titleLabel);
        textLayout->addWidget(valueLabel);
        outer->addLayout(textLayout, 1);

        return card;
    };

    cardsRow->addWidget(makeCard("Total Sales", m_repSalesLabel, "sales.png", "#2563EB"));
    cardsRow->addWidget(makeCard("Total Purchases", m_repPurchasesLabel, "purchases.png", "#EA580C"));
    cardsRow->addWidget(makeCard("Total Payroll (Net)", m_repPayrollLabel, "payroll.png", "#7C3AED"));
    cardsRow->addWidget(makeCard("Total Expenses", m_repExpensesLabel, "expenses.png", "#DC2626"));
    m_repNetCard = makeCard("Net Position", m_repNetLabel, "reports.png", "#16A34A");
    cardsRow->addWidget(m_repNetCard);
    cardsRow->addWidget(makeCard("Owed by Customers", m_repCreditLabel, "customers.png", "#7C3AED"));
    mainLayout->addLayout(cardsRow);

    // ---- Low stock table ----
    auto *lowStockHeading = new QLabel("Low Stock Products (at or below reorder level)", page);
    lowStockHeading->setStyleSheet("font-size: 15px; font-weight: bold; margin-top: 10px;");
    mainLayout->addWidget(lowStockHeading);

    m_repLowStockTable = new QTableWidget(page);
    m_repLowStockTable->setAlternatingRowColors(true);
    m_repLowStockTable->setColumnCount(5);
    m_repLowStockTable->setHorizontalHeaderLabels(
        {"No.", "Product", "Category", "In Stock", "Reorder Level"});
    m_repLowStockTable->horizontalHeader()->setStretchLastSection(true);
    m_repLowStockTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mainLayout->addWidget(m_repLowStockTable, 1);

    return page;
}

void MainWindow::onGenerateReportClicked()
{
    const int year = m_repYear->value();
    const int month = m_repMonth->value();

    int salesCount = 0, purchasesCount = 0;
    const double totalSales = DatabaseManager::instance().getTotalSalesForMonth(year, month, salesCount);
    const double totalPurchases = DatabaseManager::instance().getTotalPurchasesForMonth(year, month, purchasesCount);
    const double totalPayroll = DatabaseManager::instance().getTotalPayrollForMonth(year, month);
    const double totalExpenses = DatabaseManager::instance().getTotalExpensesForMonth(year, month);
    const double netPosition = totalSales - totalPurchases - totalPayroll - totalExpenses;

    m_repSalesLabel->setText(QString(currencySymbol() + " %1\n(%2 sales)").arg(totalSales, 0, 'f', 2).arg(salesCount));
    m_repPurchasesLabel->setText(QString(currencySymbol() + " %1\n(%2 purchases)").arg(totalPurchases, 0, 'f', 2).arg(purchasesCount));
    m_repPayrollLabel->setText(QString(currencySymbol() + " %1").arg(totalPayroll, 0, 'f', 2));
    m_repExpensesLabel->setText(QString(currencySymbol() + " %1").arg(totalExpenses, 0, 'f', 2));
    m_repNetLabel->setText(QString(currencySymbol() + " %1").arg(netPosition, 0, 'f', 2));
    m_repCreditLabel->setText(QString(currencySymbol() + " %1\n(collected this month: %2)")
                                  .arg(DatabaseManager::instance().getTotalOutstandingCredit(), 0, 'f', 2)
                                  .arg(DatabaseManager::instance().getCreditCollectedForMonth(year, month), 0, 'f', 2));
    m_repNetCard->setStyleSheet(QString(
                                    "QFrame { background-color: %1; border: none; border-radius: 12px; }"
                                    ).arg(netPosition >= 0 ? "#16A34A" : "#DC2626"));

    const auto lowStock = DatabaseManager::instance().getLowStockProducts();
    m_repLowStockTable->setRowCount(lowStock.size());
    for (int row = 0; row < lowStock.size(); ++row) {
        const auto &prod = lowStock.at(row);
        auto *numberItem = new QTableWidgetItem(QString::number(row + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        m_repLowStockTable->setItem(row, 0, numberItem);
        m_repLowStockTable->setItem(row, 1, new QTableWidgetItem(prod.value("name").toString()));
        m_repLowStockTable->setItem(row, 2, new QTableWidgetItem(prod.value("category_name").toString()));
        m_repLowStockTable->setItem(row, 3, new QTableWidgetItem(prod.value("quantity_in_stock").toString()));
        m_repLowStockTable->setItem(row, 4, new QTableWidgetItem(prod.value("reorder_level").toString()));
    }
    m_repLowStockTable->resizeColumnsToContents();
}

// ---------------------------------------------------------------------
// Customers page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildCustomersPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Customers", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *splitLayout = new QHBoxLayout();
    mainLayout->addLayout(splitLayout, 1);

    auto *formFrame = new QFrame(page);
    formFrame->setFrameShape(QFrame::StyledPanel);
    formFrame->setFixedWidth(300);
    auto *form = new QFormLayout(formFrame);

    m_custName = new QLineEdit(formFrame);
    m_custPhone = new QLineEdit(formFrame);
    m_custEmail = new QLineEdit(formFrame);
    m_custAddress = new QLineEdit(formFrame);
    m_custCreditLimit = new QDoubleSpinBox(formFrame);
    m_custCreditLimit->setRange(0, 10000000);
    m_custCreditLimit->setDecimals(2);
    m_custCreditLimit->setPrefix(currencySymbol() + " ");
    m_custCreditLimit->setToolTip("The most this customer may owe at one time. 0 means no credit allowed.");

    form->addRow("Name", m_custName);
    form->addRow("Phone", m_custPhone);
    form->addRow("Email", m_custEmail);
    form->addRow("Address", m_custAddress);
    form->addRow("Credit limit", m_custCreditLimit);

    auto *addBtn = new QPushButton("Add Customer", formFrame);
    connect(addBtn, &QPushButton::clicked, this, &MainWindow::onAddCustomerClicked);
    form->addRow(addBtn);

    splitLayout->addWidget(formFrame);

    // ---- Right side: customer list + credit actions ----
    auto *rightColumn = new QVBoxLayout();

    m_customerTable = new QTableWidget(page);
    m_customerTable->setAlternatingRowColors(true);
    m_customerTable->setColumnCount(6);
    m_customerTable->setHorizontalHeaderLabels({"No.", "Name", "Phone", "Email", "Credit Limit", "Owes"});
    m_customerTable->horizontalHeader()->setStretchLastSection(true);
    m_customerTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_customerTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_customerTable->setSelectionMode(QAbstractItemView::SingleSelection);
    rightColumn->addWidget(m_customerTable, 1);

    auto *actionRow = new QHBoxLayout();
    m_custTotalOwedLabel = new QLabel(page);
    m_custTotalOwedLabel->setStyleSheet("font-weight: bold; color: #6D28D9;");
    actionRow->addWidget(m_custTotalOwedLabel);
    actionRow->addStretch();

    auto *limitBtn = new QPushButton("Set Credit Limit", page);
    connect(limitBtn, &QPushButton::clicked, this, [this]() {
        const int row = m_customerTable->currentRow();
        if (row < 0) {
            QMessageBox::information(this, "Select a customer", "Click a customer in the list first.");
            return;
        }
        const int customerId = m_customerTable->item(row, 0)->data(Qt::UserRole).toInt();
        const double current = m_customerTable->item(row, 4)->data(Qt::UserRole).toDouble();
        bool ok = false;
        const double limit = QInputDialog::getDouble(
            this, "Credit limit", QString("Credit limit for %1:").arg(m_customerTable->item(row, 1)->text()),
            current, 0, 10000000, 2, &ok);
        if (ok && DatabaseManager::instance().setCustomerCreditLimit(customerId, limit)) {
            auditLog("Credit limit changed", QString("%1: %2 -> %3")
                                                 .arg(m_customerTable->item(row, 1)->text())
                                                 .arg(current, 0, 'f', 2).arg(limit, 0, 'f', 2));
            refreshCustomerTable();
        }
    });
    actionRow->addWidget(limitBtn);

    auto *statementBtn = new QPushButton("View Statement", page);
    connect(statementBtn, &QPushButton::clicked, this, &MainWindow::onViewStatementClicked);
    actionRow->addWidget(statementBtn);

    auto *payBtn = new QPushButton("Record Payment", page);
    connect(payBtn, &QPushButton::clicked, this, &MainWindow::onRecordCreditPaymentClicked);
    actionRow->addWidget(payBtn);

    rightColumn->addLayout(actionRow);
    splitLayout->addLayout(rightColumn, 1);

    return page;
}

void MainWindow::onAddCustomerClicked()
{
    if (m_custName->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, "Missing information", "Customer name is required.");
        return;
    }

    const int newId = DatabaseManager::instance().addCustomer(
        m_custName->text().trimmed(),
        m_custPhone->text().trimmed(),
        m_custEmail->text().trimmed(),
        m_custAddress->text().trimmed(),
        m_custCreditLimit->value());

    if (newId == -1) {
        QMessageBox::critical(this, "Error", "Could not add customer.");
        return;
    }

    m_custName->clear();
    m_custPhone->clear();
    m_custEmail->clear();
    m_custAddress->clear();
    m_custCreditLimit->setValue(0);

    refreshCustomerTable();
}

void MainWindow::refreshCustomerTable()
{
    const auto customers = DatabaseManager::instance().getAllCustomersWithBalance();
    m_customerTable->setRowCount(customers.size());

    double totalOwed = 0.0;
    for (int row = 0; row < customers.size(); ++row) {
        const auto &cust = customers.at(row);
        const double limit = cust.value("credit_limit").toDouble();
        const double balance = cust.value("balance").toDouble();
        totalOwed += balance;

        auto *numberItem = new QTableWidgetItem(QString::number(row + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, cust.value("customer_id"));
        m_customerTable->setItem(row, 0, numberItem);
        m_customerTable->setItem(row, 1, new QTableWidgetItem(cust.value("name").toString()));
        m_customerTable->setItem(row, 2, new QTableWidgetItem(cust.value("phone").toString()));
        m_customerTable->setItem(row, 3, new QTableWidgetItem(cust.value("email").toString()));

        auto *limitItem = new QTableWidgetItem(QString("%1 %2").arg(currencySymbol()).arg(limit, 0, 'f', 2));
        limitItem->setData(Qt::UserRole, limit);
        m_customerTable->setItem(row, 4, limitItem);

        auto *owesItem = new QTableWidgetItem(QString("%1 %2").arg(currencySymbol()).arg(balance, 0, 'f', 2));
        if (balance > 0.0) {
            owesItem->setForeground(QColor("#DC2626"));
            QFont f = owesItem->font();
            f.setBold(true);
            owesItem->setFont(f);
        }
        m_customerTable->setItem(row, 5, owesItem);
    }
    m_customerTable->resizeColumnsToContents();

    if (m_custTotalOwedLabel)
        m_custTotalOwedLabel->setText(QString("Total owed by customers: %1 %2")
                                          .arg(currencySymbol()).arg(totalOwed, 0, 'f', 2));

    if (m_posCustomer) {
        m_posCustomer->clear();
        m_posCustomer->addItem("Walk-in customer", -1);
        for (const auto &cust : customers)
            m_posCustomer->addItem(cust.value("name").toString(), cust.value("customer_id"));
    }
}

void MainWindow::onRecordCreditPaymentClicked()
{
    const int row = m_customerTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "Select a customer", "Click a customer in the list first.");
        return;
    }

    const int customerId = m_customerTable->item(row, 0)->data(Qt::UserRole).toInt();
    const QString name = m_customerTable->item(row, 1)->text();
    const double balance = DatabaseManager::instance().getCustomerBalance(customerId);

    if (balance <= 0.0) {
        QMessageBox::information(this, "Nothing owed", QString("%1 doesn't owe anything.").arg(name));
        return;
    }

    bool ok = false;
    const double amount = QInputDialog::getDouble(
        this, "Record payment",
        QString("%1 owes %2 %3.\nAmount received:").arg(name, currencySymbol()).arg(balance, 0, 'f', 2),
        balance, 0.01, balance, 2, &ok);
    if (!ok)
        return;

    const QStringList methods = {"Cash", "Airtel Money", "MTN Money", "Zamtel Money", "Card"};
    const QString method = QInputDialog::getItem(this, "Payment method", "Received by:", methods, 0, false, &ok);
    if (!ok)
        return;

    QString reference;
    if (isMobileMoney(method)) {
        reference = askMobileMoneyReference(this, method, amount);
        if (reference.isEmpty())
            return;
    }

    const int employeeId = m_currentUser.value("employee_id").toInt(); // 0 if the user isn't linked
    const int paymentId = DatabaseManager::instance().recordCreditPayment(
        customerId, amount, QDate::currentDate().toString("yyyy-MM-dd"), method, employeeId,
        QString(), reference);

    if (paymentId == -1) {
        QMessageBox::critical(this, "Error", "Could not record the payment.");
        return;
    }
    auditLog("Credit payment received", QString("%1: %2 %3 via %4%5")
                                            .arg(name, currencySymbol()).arg(amount, 0, 'f', 2).arg(method,
                                            reference.isEmpty() ? QString() : QString(" (ref %1)").arg(reference)));

    const double remaining = DatabaseManager::instance().getCustomerBalance(customerId);
    QMessageBox::information(this, "Payment recorded",
                             QString("Received %1 %2 from %3.\nBalance remaining: %1 %4")
                                 .arg(currencySymbol()).arg(amount, 0, 'f', 2).arg(name).arg(remaining, 0, 'f', 2));
    refreshCustomerTable();
}

void MainWindow::onViewStatementClicked()
{
    const int row = m_customerTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "Select a customer", "Click a customer in the list first.");
        return;
    }

    const int customerId = m_customerTable->item(row, 0)->data(Qt::UserRole).toInt();
    const QString name = m_customerTable->item(row, 1)->text();
    const auto entries = DatabaseManager::instance().getCustomerStatement(customerId);

    QDialog dialog(this);
    dialog.setWindowTitle(QString("Statement - %1").arg(name));
    dialog.resize(640, 420);
    auto *layout = new QVBoxLayout(&dialog);

    auto *table = new QTableWidget(&dialog);
    table->setAlternatingRowColors(true);
    table->setColumnCount(5);
    table->setHorizontalHeaderLabels({"Date", "Type", "Details", "Amount", "Balance"});
    table->horizontalHeader()->setStretchLastSection(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setRowCount(entries.size());

    double running = 0.0;
    for (int r = 0; r < entries.size(); ++r) {
        const auto &e = entries.at(r);
        const bool isPayment = e.value("type").toString() == "Payment";
        const double amount = e.value("amount").toDouble();
        running += isPayment ? -amount : amount;

        table->setItem(r, 0, new QTableWidgetItem(e.value("txn_date").toString()));
        table->setItem(r, 1, new QTableWidgetItem(e.value("type").toString()));
        table->setItem(r, 2, new QTableWidgetItem(e.value("reference").toString()));
        auto *amountItem = new QTableWidgetItem(
            QString("%1%2 %3").arg(QString(isPayment ? "-" : "+"), currencySymbol()).arg(amount, 0, 'f', 2));
        amountItem->setForeground(QColor(isPayment ? "#16A34A" : "#DC2626"));
        table->setItem(r, 3, amountItem);
        table->setItem(r, 4, new QTableWidgetItem(QString("%1 %2").arg(currencySymbol()).arg(running, 0, 'f', 2)));
    }
    table->resizeColumnsToContents();
    layout->addWidget(table, 1);

    auto *totalLabel = new QLabel(QString("Currently owes: %1 %2")
                                      .arg(currencySymbol())
                                      .arg(DatabaseManager::instance().getCustomerBalance(customerId), 0, 'f', 2), &dialog);
    totalLabel->setStyleSheet("font-weight: bold; font-size: 14px;");
    layout->addWidget(totalLabel);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    dialog.exec();
}

// ---------------------------------------------------------------------
// Expenses page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildExpensesPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Expenses", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *splitLayout = new QHBoxLayout();
    mainLayout->addLayout(splitLayout, 1);

    auto *formFrame = new QFrame(page);
    formFrame->setFrameShape(QFrame::StyledPanel);
    formFrame->setFixedWidth(300);
    auto *form = new QFormLayout(formFrame);

    m_expDescription = new QLineEdit(formFrame);

    m_expCategory = new QComboBox(formFrame);
    m_expCategory->addItems({"Rent", "Utilities", "Transport", "Repairs & Maintenance", "Supplies", "Other"});

    m_expAmount = new QDoubleSpinBox(formFrame);
    m_expAmount->setRange(0, 1000000);
    m_expAmount->setPrefix(currencySymbol() + " ");
    m_expAmount->setDecimals(2);

    m_expDate = new QDateEdit(QDate::currentDate(), formFrame);
    m_expDate->setCalendarPopup(true);
    m_expDate->setDisplayFormat("yyyy-MM-dd");

    m_expEmployee = new QComboBox(formFrame);

    form->addRow("Description", m_expDescription);
    form->addRow("Category", m_expCategory);
    form->addRow("Amount", m_expAmount);
    form->addRow("Date", m_expDate);
    form->addRow("Recorded by", m_expEmployee);

    m_expFromDrawer = new QCheckBox("Paid with cash from the drawer", formFrame);
    m_expFromDrawer->setToolTip("Tick this if the money came out of the till. The end-of-day cash-up will subtract it.");
    form->addRow(m_expFromDrawer);

    auto *addBtn = new QPushButton("Add Expense", formFrame);
    connect(addBtn, &QPushButton::clicked, this, &MainWindow::onAddExpenseClicked);
    form->addRow(addBtn);

    splitLayout->addWidget(formFrame);

    m_expenseTable = new QTableWidget(page);
    m_expenseTable->setAlternatingRowColors(true);
    m_expenseTable->setColumnCount(7);
    m_expenseTable->setHorizontalHeaderLabels(
        {"No.", "Description", "Category", "Amount", "Date", "Recorded By", "From Drawer"});
    m_expenseTable->horizontalHeader()->setStretchLastSection(true);
    m_expenseTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_expenseTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    splitLayout->addWidget(m_expenseTable, 1);

    return page;
}

void MainWindow::onAddExpenseClicked()
{
    if (m_expDescription->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, "Missing information", "A description is required.");
        return;
    }

    const int employeeId = m_expEmployee->count() > 0 ? m_expEmployee->currentData().toInt() : -1;

    const int newId = DatabaseManager::instance().addExpense(
        m_expDescription->text().trimmed(),
        m_expCategory->currentText(),
        m_expAmount->value(),
        m_expDate->date().toString("yyyy-MM-dd"),
        employeeId,
        m_expFromDrawer->isChecked());

    if (newId == -1) {
        QMessageBox::critical(this, "Error", "Could not add expense.");
        return;
    }
    auditLog("Expense added", QString("%1: %2 %3%4").arg(m_expDescription->text().trimmed(), currencySymbol())
                                  .arg(m_expAmount->value(), 0, 'f', 2)
                                  .arg(QString(m_expFromDrawer->isChecked() ? " (from drawer)" : "")));

    m_expDescription->clear();
    m_expAmount->setValue(0);
    m_expFromDrawer->setChecked(false);

    refreshExpenseTable();
    refreshDashboard();
}

void MainWindow::refreshExpenseTable()
{
    const QDate today = QDate::currentDate();
    const auto expenses = DatabaseManager::instance().getExpensesForMonth(today.year(), today.month());
    m_expenseTable->setRowCount(expenses.size());

    for (int row = 0; row < expenses.size(); ++row) {
        const auto &exp = expenses.at(row);
        auto *numberItem = new QTableWidgetItem(QString::number(row + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, exp.value("expense_id"));
        m_expenseTable->setItem(row, 0, numberItem);
        m_expenseTable->setItem(row, 1, new QTableWidgetItem(exp.value("description").toString()));
        m_expenseTable->setItem(row, 2, new QTableWidgetItem(exp.value("category").toString()));
        m_expenseTable->setItem(row, 3, new QTableWidgetItem(
                                            QString::number(exp.value("amount").toDouble(), 'f', 2)));
        m_expenseTable->setItem(row, 4, new QTableWidgetItem(exp.value("expense_date").toString()));
        m_expenseTable->setItem(row, 5, new QTableWidgetItem(exp.value("recorded_by").toString()));
        m_expenseTable->setItem(row, 6, new QTableWidgetItem(exp.value("paid_from_drawer").toInt() == 1 ? "Yes" : ""));
    }
    m_expenseTable->resizeColumnsToContents();
}

// ---------------------------------------------------------------------
// Activity log page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildActivityLogPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Activity Log", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *subheading = new QLabel(
        "Who did what and when: logins, price changes, stock write-offs, credit, cash-ups and more. "
        "Shows the latest 500 entries.", page);
    subheading->setStyleSheet("color: gray;");
    mainLayout->addWidget(subheading);

    auto *topRow = new QHBoxLayout();
    m_alSearch = new QLineEdit(page);
    m_alSearch->setPlaceholderText("Filter by user, action or details...");
    m_alSearch->setClearButtonEnabled(true);
    connect(m_alSearch, &QLineEdit::textChanged, this, [this](const QString &text) {
        for (int r = 0; r < m_alTable->rowCount(); ++r) {
            bool match = text.isEmpty();
            for (int c = 0; !match && c < m_alTable->columnCount(); ++c) {
                const auto *item = m_alTable->item(r, c);
                match = item && item->text().contains(text, Qt::CaseInsensitive);
            }
            m_alTable->setRowHidden(r, !match);
        }
    });
    topRow->addWidget(m_alSearch, 1);

    auto *refreshBtn = new QPushButton("Refresh", page);
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshActivityLog);
    topRow->addWidget(refreshBtn);
    mainLayout->addLayout(topRow);

    m_alTable = new QTableWidget(page);
    m_alTable->setAlternatingRowColors(true);
    m_alTable->setColumnCount(4);
    m_alTable->setHorizontalHeaderLabels({"Time", "User", "Action", "Details"});
    m_alTable->horizontalHeader()->setStretchLastSection(true);
    m_alTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_alTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    mainLayout->addWidget(m_alTable, 1);

    return page;
}

void MainWindow::refreshActivityLog()
{
    if (!m_alTable)
        return;

    const auto rows = DatabaseManager::instance().getAuditLog(500);
    m_alTable->setRowCount(rows.size());
    for (int r = 0; r < rows.size(); ++r) {
        const auto &row = rows.at(r);
        const QString action = row.value("action").toString();

        m_alTable->setItem(r, 0, new QTableWidgetItem(row.value("logged_at").toString()));
        m_alTable->setItem(r, 1, new QTableWidgetItem(row.value("username").toString()));

        auto *actionItem = new QTableWidgetItem(action);
        // Highlight the actions an owner most wants to notice.
        if (action == "Failed login" || action == "Stock written off" || action == "Password reset"
            || action == "User deactivated" || action == "Credit limit changed")
            actionItem->setForeground(QColor("#DC2626"));
        m_alTable->setItem(r, 2, actionItem);
        m_alTable->setItem(r, 3, new QTableWidgetItem(row.value("details").toString()));
    }
    m_alTable->resizeColumnsToContents();

    if (m_alSearch && !m_alSearch->text().isEmpty())
        m_alSearch->textChanged(m_alSearch->text()); // re-apply the filter
}

// ---------------------------------------------------------------------
// Payments page (channel totals and mobile money reconciliation)
// ---------------------------------------------------------------------

QWidget* MainWindow::buildPaymentsPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Payments & Mobile Money", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *subheading = new QLabel(
        "Check each day's takings by payment method and match mobile money against your phone statement.", page);
    subheading->setStyleSheet("color: gray;");
    mainLayout->addWidget(subheading);

    auto *topRow = new QHBoxLayout();
    topRow->addWidget(new QLabel("Date:", page));
    m_pmDate = new QDateEdit(QDate::currentDate(), page);
    m_pmDate->setCalendarPopup(true);
    m_pmDate->setDisplayFormat("yyyy-MM-dd");
    connect(m_pmDate, &QDateEdit::dateChanged, this, [this]() { refreshPaymentsPage(); });
    topRow->addWidget(m_pmDate);
    topRow->addStretch();

    topRow->addWidget(new QLabel("Look up a transaction ID:", page));
    m_pmLookupEdit = new QLineEdit(page);
    m_pmLookupEdit->setPlaceholderText("e.g. MP241206.1234.A12345");
    m_pmLookupEdit->setMinimumWidth(240);
    connect(m_pmLookupEdit, &QLineEdit::returnPressed, this, &MainWindow::onLookupReferenceClicked);
    topRow->addWidget(m_pmLookupEdit);
    auto *lookupBtn = new QPushButton("Find", page);
    connect(lookupBtn, &QPushButton::clicked, this, &MainWindow::onLookupReferenceClicked);
    topRow->addWidget(lookupBtn);
    mainLayout->addLayout(topRow);

    auto *channelHeading = new QLabel("Money by payment method", page);
    channelHeading->setStyleSheet("font-size: 15px; font-weight: bold; margin-top: 6px;");
    mainLayout->addWidget(channelHeading);

    m_pmChannelTable = new QTableWidget(page);
    m_pmChannelTable->setAlternatingRowColors(true);
    m_pmChannelTable->setColumnCount(4);
    m_pmChannelTable->setHorizontalHeaderLabels({"Method", "Transactions", "Total", "What this means"});
    m_pmChannelTable->horizontalHeader()->setStretchLastSection(true);
    m_pmChannelTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_pmChannelTable->setMaximumHeight(200);
    mainLayout->addWidget(m_pmChannelTable);

    auto *txnHeading = new QLabel("Mobile money transactions", page);
    txnHeading->setStyleSheet("font-size: 15px; font-weight: bold; margin-top: 6px;");
    mainLayout->addWidget(txnHeading);

    m_pmTxnTable = new QTableWidget(page);
    m_pmTxnTable->setAlternatingRowColors(true);
    m_pmTxnTable->setColumnCount(7);
    m_pmTxnTable->setHorizontalHeaderLabels(
        {"Time", "Type", "Channel", "Transaction ID", "Customer", "Cashier", "Amount"});
    m_pmTxnTable->horizontalHeader()->setStretchLastSection(true);
    m_pmTxnTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mainLayout->addWidget(m_pmTxnTable, 1);

    m_pmMobileTotalLabel = new QLabel(page);
    m_pmMobileTotalLabel->setStyleSheet("font-weight: bold; font-size: 14px;");
    mainLayout->addWidget(m_pmMobileTotalLabel);

    return page;
}

void MainWindow::refreshPaymentsPage()
{
    if (!m_pmDate)
        return;

    const QString cur = currencySymbol();
    const QString date = m_pmDate->date().toString("yyyy-MM-dd");

    const auto channels = DatabaseManager::instance().getPaymentChannelTotalsForDate(date);
    m_pmChannelTable->setRowCount(channels.size());
    for (int r = 0; r < channels.size(); ++r) {
        const QString method = channels.at(r).value("method").toString();
        QString meaning;
        if (method == "Cash")
            meaning = "Cash into the drawer (count it at Cash-Up)";
        else if (method == "Credit")
            meaning = "Put on customer accounts - not received yet";
        else if (isMobileMoney(method))
            meaning = "Check against your phone statement";
        else
            meaning = "Check against your card/bank records";

        m_pmChannelTable->setItem(r, 0, new QTableWidgetItem(method));
        m_pmChannelTable->setItem(r, 1, new QTableWidgetItem(channels.at(r).value("txn_count").toString()));
        m_pmChannelTable->setItem(r, 2, new QTableWidgetItem(
                                            QString("%1 %2").arg(cur).arg(channels.at(r).value("total").toDouble(), 0, 'f', 2)));
        m_pmChannelTable->setItem(r, 3, new QTableWidgetItem(meaning));
    }
    m_pmChannelTable->resizeColumnsToContents();

    const auto txns = DatabaseManager::instance().getMobileMoneyTransactionsForDate(date);
    m_pmTxnTable->setRowCount(txns.size());
    double mobileTotal = 0.0;
    int missingRefs = 0;
    for (int r = 0; r < txns.size(); ++r) {
        const auto &t = txns.at(r);
        const double amount = t.value("amount").toDouble();
        mobileTotal += amount;
        const QString ref = t.value("reference").toString();

        m_pmTxnTable->setItem(r, 0, new QTableWidgetItem(t.value("txn_time").toString()));
        m_pmTxnTable->setItem(r, 1, new QTableWidgetItem(t.value("kind").toString()));
        m_pmTxnTable->setItem(r, 2, new QTableWidgetItem(t.value("method").toString()));
        auto *refItem = new QTableWidgetItem(ref.isEmpty() ? "(none recorded)" : ref);
        if (ref.isEmpty()) {
            refItem->setForeground(QColor("#DC2626"));
            ++missingRefs;
        }
        m_pmTxnTable->setItem(r, 3, refItem);
        m_pmTxnTable->setItem(r, 4, new QTableWidgetItem(t.value("customer").toString()));
        m_pmTxnTable->setItem(r, 5, new QTableWidgetItem(t.value("cashier").toString()));
        m_pmTxnTable->setItem(r, 6, new QTableWidgetItem(QString("%1 %2").arg(cur).arg(amount, 0, 'f', 2)));
    }
    m_pmTxnTable->resizeColumnsToContents();

    QString summary = QString("Mobile money received: %1 %2 in %3 transaction(s)")
                          .arg(cur).arg(mobileTotal, 0, 'f', 2).arg(txns.size());
    if (missingRefs > 0)
        summary += QString("  -  %1 without a transaction ID (older sales)").arg(missingRefs);
    m_pmMobileTotalLabel->setText(summary);
}

void MainWindow::onLookupReferenceClicked()
{
    const QString ref = m_pmLookupEdit->text().trimmed();
    if (ref.isEmpty())
        return;

    const QVariantMap found = DatabaseManager::instance().findPaymentByReference(ref);
    if (found.isEmpty()) {
        QMessageBox::warning(this, "Not found",
                             QString("No sale or repayment has the transaction ID \"%1\".\n\n"
                                     "If a customer says they paid, check the ID with them before handing over goods.")
                                 .arg(ref));
        return;
    }

    QMessageBox::information(
        this, "Transaction found",
        QString("%1 #%2 on %3\nChannel: %4\nAmount: %5 %6\nCustomer: %7")
            .arg(found.value("kind").toString(), found.value("id").toString(), found.value("date").toString(),
                 found.value("method").toString(), currencySymbol())
            .arg(found.value("amount").toDouble(), 0, 'f', 2)
            .arg(found.value("customer").toString()));
}

// ---------------------------------------------------------------------
// Restock page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildRestockPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Smart Restock", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *subheading = new QLabel(
        "Suggested orders based on how fast each product has been selling. "
        "Change the settings under Settings.", page);
    subheading->setStyleSheet("color: gray;");
    mainLayout->addWidget(subheading);

    // ---- Summary cards ----
    auto *cardsRow = new QHBoxLayout();
    auto makeCard = [page](const QString &title, QLabel *&valueLabel, const QString &bgColor) {
        auto *card = new QFrame(page);
        card->setStyleSheet(QString(
                                "QFrame { background-color: %1; border: none; border-radius: 12px; }"
                                ).arg(bgColor));
        card->setMinimumHeight(78);
        auto *layout = new QVBoxLayout(card);
        layout->setContentsMargins(16, 10, 16, 10);
        auto *titleLabel = new QLabel(title, card);
        titleLabel->setStyleSheet("color: rgba(255,255,255,220); font-size: 12px; font-weight: 500;");
        valueLabel = new QLabel("0", card);
        valueLabel->setStyleSheet("color: white; font-size: 20px; font-weight: bold;");
        layout->addWidget(titleLabel);
        layout->addWidget(valueLabel);
        return card;
    };
    cardsRow->addWidget(makeCard("Products to reorder", m_rsItemsLabel, "#2563EB"));
    cardsRow->addWidget(makeCard("Out of stock", m_rsOutLabel, "#DC2626"));
    cardsRow->addWidget(makeCard("Critical (3 days or less)", m_rsCriticalLabel, "#EA580C"));
    cardsRow->addWidget(makeCard("Estimated cost of orders", m_rsCostLabel, "#16A34A"));
    mainLayout->addLayout(cardsRow);

    // ---- Suggestions table ----
    m_rsTable = new QTableWidget(page);
    m_rsTable->setAlternatingRowColors(true);
    m_rsTable->setColumnCount(11);
    m_rsTable->setHorizontalHeaderLabels(
        {"No.", "Product", "Category", "In Stock", "Sold", "Avg / Day", "Days Left",
         "Order Qty", "Last Supplier", "Est. Cost", "Status"});
    m_rsTable->horizontalHeader()->setStretchLastSection(true);
    m_rsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_rsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_rsTable->setSelectionMode(QAbstractItemView::SingleSelection);
    mainLayout->addWidget(m_rsTable, 1);

    auto *buttonRow = new QHBoxLayout();
    auto *note = new QLabel(
        "Order Qty covers the selling days set in Settings. Check it against your real shelf stock before ordering.", page);
    note->setStyleSheet("color: gray; font-size: 11px;");
    note->setWordWrap(true);
    buttonRow->addWidget(note, 1);

    auto *refreshBtn = new QPushButton("Refresh", page);
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshRestockPage);
    buttonRow->addWidget(refreshBtn);

    auto *exportBtn = new QPushButton("Export List...", page);
    connect(exportBtn, &QPushButton::clicked, this, &MainWindow::onExportRestockClicked);
    buttonRow->addWidget(exportBtn);

    auto *orderBtn = new QPushButton("Order Selected", page);
    orderBtn->setStyleSheet("QPushButton { background-color: #16A34A; color: white; padding: 6px 14px; }");
    connect(orderBtn, &QPushButton::clicked, this, &MainWindow::onOrderSelectedRestockClicked);
    buttonRow->addWidget(orderBtn);
    mainLayout->addLayout(buttonRow);

    return page;
}

void MainWindow::refreshRestockPage()
{
    if (!m_rsTable)
        return;

    const QString cur = currencySymbol();
    const auto items = DatabaseManager::instance().getRestockSuggestions(restockLookbackDays(), restockCoverDays());

    int outCount = 0, criticalCount = 0;
    double totalCost = 0.0;
    int windowDays = restockLookbackDays();

    m_rsTable->setRowCount(items.size());
    for (int r = 0; r < items.size(); ++r) {
        const auto &item = items.at(r);
        const QString status = item.value("status").toString();
        const double avgDaily = item.value("avg_daily").toDouble();
        const double daysLeft = item.value("days_left").toDouble();
        const double estCost = item.value("est_cost").toDouble();
        windowDays = item.value("window_days").toInt();
        totalCost += estCost;
        if (status == "Out of stock") ++outCount;
        else if (status == "Critical") ++criticalCount;

        auto *numberItem = new QTableWidgetItem(QString::number(r + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, item.value("product_id"));
        numberItem->setData(Qt::UserRole + 1, item.value("suggested_qty"));
        numberItem->setData(Qt::UserRole + 2, item.value("last_supplier"));
        m_rsTable->setItem(r, 0, numberItem);
        m_rsTable->setItem(r, 1, new QTableWidgetItem(item.value("name").toString()));
        m_rsTable->setItem(r, 2, new QTableWidgetItem(item.value("category_name").toString()));
        m_rsTable->setItem(r, 3, new QTableWidgetItem(item.value("quantity_in_stock").toString()));
        m_rsTable->setItem(r, 4, new QTableWidgetItem(item.value("sold").toString()));
        m_rsTable->setItem(r, 5, new QTableWidgetItem(QString::number(avgDaily, 'f', 1)));
        m_rsTable->setItem(r, 6, new QTableWidgetItem(avgDaily > 0.0 ? QString::number(daysLeft, 'f', 1)
                                                                      : QString::fromUtf8("—")));
        auto *qtyItem = new QTableWidgetItem(item.value("suggested_qty").toString());
        QFont qf = qtyItem->font();
        qf.setBold(true);
        qtyItem->setFont(qf);
        m_rsTable->setItem(r, 7, qtyItem);
        m_rsTable->setItem(r, 8, new QTableWidgetItem(item.value("last_supplier").toString()));
        m_rsTable->setItem(r, 9, new QTableWidgetItem(QString("%1 %2").arg(cur).arg(estCost, 0, 'f', 2)));

        auto *statusItem = new QTableWidgetItem(status);
        statusItem->setForeground(QColor(status == "Low" ? "#B45309" : status == "Critical" ? "#EA580C" : "#DC2626"));
        QFont sf = statusItem->font();
        sf.setBold(true);
        statusItem->setFont(sf);
        m_rsTable->setItem(r, 10, statusItem);
    }

    m_rsTable->setHorizontalHeaderItem(4, new QTableWidgetItem(QString("Sold (%1d)").arg(windowDays)));
    m_rsTable->resizeColumnsToContents();

    m_rsItemsLabel->setText(QString::number(items.size()));
    m_rsOutLabel->setText(QString::number(outCount));
    m_rsCriticalLabel->setText(QString::number(criticalCount));
    m_rsCostLabel->setText(QString("%1 %2").arg(cur).arg(totalCost, 0, 'f', 2));
}

void MainWindow::onOrderSelectedRestockClicked()
{
    const int row = m_rsTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "Select a product", "Click a product in the list first.");
        return;
    }

    const auto *first = m_rsTable->item(row, 0);
    goToPurchasesForReorder(first->data(Qt::UserRole).toInt(),
                            first->data(Qt::UserRole + 2).toString(),
                            first->data(Qt::UserRole + 1).toInt());
}

void MainWindow::onExportRestockClicked()
{
    if (m_rsTable->rowCount() == 0) {
        QMessageBox::information(this, "Nothing to export", "There are no restock suggestions right now.");
        return;
    }

    const QString path = QFileDialog::getSaveFileName(
        this, "Export restock list",
        QString("restock_%1.csv").arg(QDate::currentDate().toString("yyyy-MM-dd")),
        "CSV file (*.csv)");
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        QMessageBox::critical(this, "Export failed", "Could not write to that file. Is it open in another program?");
        return;
    }

    auto csv = [](QString text) {
        text.replace(QLatin1Char('"'), QLatin1String("\"\""));
        return QString("\"%1\"").arg(text);
    };

    QTextStream out(&file);
    out.setGenerateByteOrderMark(true); // so Excel reads it as UTF-8
    QStringList header;
    for (int c = 1; c < m_rsTable->columnCount(); ++c)
        header << csv(m_rsTable->horizontalHeaderItem(c)->text());
    out << header.join(",") << "\n";

    for (int r = 0; r < m_rsTable->rowCount(); ++r) {
        QStringList cells;
        for (int c = 1; c < m_rsTable->columnCount(); ++c)
            cells << csv(m_rsTable->item(r, c) ? m_rsTable->item(r, c)->text() : QString());
        out << cells.join(",") << "\n";
    }
    file.close();

    QMessageBox::information(this, "Exported", QString("Restock list saved to:\n%1").arg(path));
}

// ---------------------------------------------------------------------
// Expiry page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildExpiryPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Expiry Watch", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *subheading = new QLabel(
        "Products with an expiry date that is past or coming up. Set dates on the Products page.", page);
    subheading->setStyleSheet("color: gray;");
    mainLayout->addWidget(subheading);

    // ---- Summary cards ----
    auto *cardsRow = new QHBoxLayout();
    auto makeCard = [page](const QString &title, QLabel *&valueLabel, const QString &bgColor) {
        auto *card = new QFrame(page);
        card->setStyleSheet(QString(
                                "QFrame { background-color: %1; border: none; border-radius: 12px; }"
                                ).arg(bgColor));
        card->setMinimumHeight(78);
        auto *layout = new QVBoxLayout(card);
        layout->setContentsMargins(16, 10, 16, 10);
        auto *titleLabel = new QLabel(title, card);
        titleLabel->setStyleSheet("color: rgba(255,255,255,220); font-size: 12px; font-weight: 500;");
        valueLabel = new QLabel("0", card);
        valueLabel->setStyleSheet("color: white; font-size: 20px; font-weight: bold;");
        layout->addWidget(titleLabel);
        layout->addWidget(valueLabel);
        return card;
    };
    cardsRow->addWidget(makeCard("Expired (still in stock)", m_ewExpiredLabel, "#DC2626"));
    cardsRow->addWidget(makeCard("Expiring within 7 days", m_ewWeekLabel, "#EA580C"));
    cardsRow->addWidget(makeCard("Expiring later in the window", m_ewSoonLabel, "#B45309"));
    cardsRow->addWidget(makeCard("Cost of stock at risk", m_ewRiskLabel, "#7C3AED"));
    cardsRow->addWidget(makeCard("Written off this month", m_ewWrittenOffLabel, "#374151"));
    mainLayout->addLayout(cardsRow);

    // ---- Watch list ----
    m_ewTable = new QTableWidget(page);
    m_ewTable->setAlternatingRowColors(true);
    m_ewTable->setColumnCount(9);
    m_ewTable->setHorizontalHeaderLabels(
        {"No.", "Product", "Category", "Expiry", "Days Left", "In Stock", "Cost at Risk", "Status", "Suggested Price"});
    m_ewTable->horizontalHeader()->setStretchLastSection(true);
    m_ewTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_ewTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_ewTable->setSelectionMode(QAbstractItemView::SingleSelection);
    mainLayout->addWidget(m_ewTable, 1);

    auto *buttonRow = new QHBoxLayout();
    auto *note = new QLabel(
        "Suggested prices follow the markdown percentages in Settings. They are advice only; prices are not changed.", page);
    note->setStyleSheet("color: gray; font-size: 11px;");
    note->setWordWrap(true);
    buttonRow->addWidget(note, 1);

    auto *refreshBtn = new QPushButton("Refresh", page);
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshExpiryPage);
    buttonRow->addWidget(refreshBtn);

    auto *writeOffBtn = new QPushButton("Write Off Stock...", page);
    writeOffBtn->setStyleSheet("QPushButton { background-color: #DC2626; color: white; padding: 6px 14px; }");
    connect(writeOffBtn, &QPushButton::clicked, this, &MainWindow::onWriteOffStockClicked);
    buttonRow->addWidget(writeOffBtn);
    mainLayout->addLayout(buttonRow);

    return page;
}

void MainWindow::refreshExpiryPage()
{
    if (!m_ewTable)
        return;

    const QString cur = currencySymbol();
    const auto items = DatabaseManager::instance().getExpiryWatchlist(expiryWarnDays());

    int expired = 0, week = 0, later = 0;
    double atRisk = 0.0;

    m_ewTable->setRowCount(items.size());
    for (int r = 0; r < items.size(); ++r) {
        const auto &item = items.at(r);
        const int daysLeft = item.value("days_left").toInt();
        const double costValue = item.value("cost_value").toDouble();
        const double price = item.value("selling_price").toDouble();
        atRisk += costValue;

        QString status;
        QColor color;
        if (daysLeft < 0) {
            status = "Expired";
            color = QColor("#DC2626");
            ++expired;
        } else if (daysLeft == 0) {
            status = "Expires today";
            color = QColor("#DC2626");
            ++week;
        } else if (daysLeft <= 7) {
            status = "Within 7 days";
            color = QColor("#EA580C");
            ++week;
        } else {
            status = "Expiring soon";
            color = QColor("#B45309");
            ++later;
        }

        QString suggestion;
        if (daysLeft < 0) {
            suggestion = "Do not sell";
        } else {
            const double pct = suggestedMarkdownPercent(daysLeft);
            suggestion = pct > 0.0
                             ? QString("%1 %2 (-%3%)").arg(cur).arg(price * (1.0 - pct / 100.0), 0, 'f', 2).arg(pct, 0, 'f', 0)
                             : QString("%1 %2 (no markdown)").arg(cur).arg(price, 0, 'f', 2);
        }

        auto *numberItem = new QTableWidgetItem(QString::number(r + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, item.value("product_id"));
        numberItem->setData(Qt::UserRole + 1, item.value("quantity_in_stock"));
        m_ewTable->setItem(r, 0, numberItem);
        m_ewTable->setItem(r, 1, new QTableWidgetItem(item.value("name").toString()));
        m_ewTable->setItem(r, 2, new QTableWidgetItem(item.value("category_name").toString()));
        m_ewTable->setItem(r, 3, new QTableWidgetItem(item.value("expiry_date").toString()));
        m_ewTable->setItem(r, 4, new QTableWidgetItem(QString::number(daysLeft)));
        m_ewTable->setItem(r, 5, new QTableWidgetItem(item.value("quantity_in_stock").toString()));
        m_ewTable->setItem(r, 6, new QTableWidgetItem(QString("%1 %2").arg(cur).arg(costValue, 0, 'f', 2)));

        auto *statusItem = new QTableWidgetItem(status);
        statusItem->setForeground(color);
        QFont f = statusItem->font();
        f.setBold(true);
        statusItem->setFont(f);
        m_ewTable->setItem(r, 7, statusItem);
        m_ewTable->setItem(r, 8, new QTableWidgetItem(suggestion));
    }
    m_ewTable->resizeColumnsToContents();

    const QDate today = QDate::currentDate();
    m_ewExpiredLabel->setText(QString::number(expired));
    m_ewWeekLabel->setText(QString::number(week));
    m_ewSoonLabel->setText(QString::number(later));
    m_ewRiskLabel->setText(QString("%1 %2").arg(cur).arg(atRisk, 0, 'f', 2));
    m_ewWrittenOffLabel->setText(QString("%1 %2").arg(cur)
                                     .arg(DatabaseManager::instance().getTotalWriteOffsForMonth(today.year(), today.month()), 0, 'f', 2));
}

void MainWindow::onWriteOffStockClicked()
{
    const int row = m_ewTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "Select a product", "Click a product in the list first.");
        return;
    }

    const int productId = m_ewTable->item(row, 0)->data(Qt::UserRole).toInt();
    const int inStock = m_ewTable->item(row, 0)->data(Qt::UserRole + 1).toInt();
    const QString name = m_ewTable->item(row, 1)->text();

    bool ok = false;
    const int quantity = QInputDialog::getInt(
        this, "Write off stock",
        QString("Units of %1 to remove from stock (%2 in stock):").arg(name).arg(inStock),
        inStock, 1, inStock, 1, &ok);
    if (!ok)
        return;

    const QStringList reasons = {"Expired", "Damaged", "Other"};
    const QString reason = QInputDialog::getItem(this, "Reason", "Reason for write-off:", reasons, 0, false, &ok);
    if (!ok)
        return;

    const auto choice = QMessageBox::question(
        this, "Confirm write-off",
        QString("Remove %1 x %2 from stock as '%3'?\nThis cannot be undone.").arg(quantity).arg(name, reason),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes)
        return;

    const int employeeId = m_currentUser.value("employee_id").toInt();
    const int id = DatabaseManager::instance().writeOffStock(
        productId, quantity, reason, QDate::currentDate().toString("yyyy-MM-dd"), employeeId);
    if (id == -1) {
        QMessageBox::critical(this, "Error", "Could not write off the stock. Check the quantity.");
        return;
    }
    auditLog("Stock written off", QString("%1 x %2 (%3)").arg(quantity).arg(name, reason));

    refreshProductTable(); // also refreshes the expiry page, POS grid and dashboard
}

// ---------------------------------------------------------------------
// Cash-up page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildCashUpPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("End-of-Day Cash-Up", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *subheading = new QLabel(
        "Count the cash in the drawer and compare it with what the system expects.", page);
    subheading->setStyleSheet("color: gray;");
    mainLayout->addWidget(subheading);

    auto *topRow = new QHBoxLayout();
    mainLayout->addLayout(topRow);

    // ---- Left: the cash-up form ----
    auto *formFrame = new QFrame(page);
    formFrame->setFrameShape(QFrame::StyledPanel);
    formFrame->setFixedWidth(360);
    auto *form = new QFormLayout(formFrame);

    m_cuEmployee = new QComboBox(formFrame);
    m_cuDate = new QDateEdit(QDate::currentDate(), formFrame);
    m_cuDate->setCalendarPopup(true);
    m_cuDate->setDisplayFormat("yyyy-MM-dd");

    m_cuFloat = new QDoubleSpinBox(formFrame);
    m_cuFloat->setRange(0, 10000000);
    m_cuFloat->setDecimals(2);
    m_cuFloat->setPrefix(currencySymbol() + " ");
    m_cuFloat->setToolTip("Cash already in the drawer when the day started (change).");

    m_cuCashSalesLabel = new QLabel(page);
    m_cuRepaymentsLabel = new QLabel(page);
    m_cuExpensesLabel = new QLabel(page);
    m_cuExpectedLabel = new QLabel(page);
    m_cuExpectedLabel->setStyleSheet("font-weight: bold; font-size: 15px;");

    m_cuCounted = new QDoubleSpinBox(formFrame);
    m_cuCounted->setRange(0, 100000000);
    m_cuCounted->setDecimals(2);
    m_cuCounted->setPrefix(currencySymbol() + " ");

    m_cuDiffLabel = new QLabel(formFrame);
    m_cuDiffLabel->setStyleSheet("font-weight: bold; font-size: 15px;");

    m_cuNotes = new QLineEdit(formFrame);
    m_cuNotes->setPlaceholderText("Optional, e.g. reason for a shortage");

    form->addRow("Cashier", m_cuEmployee);
    form->addRow("Date", m_cuDate);
    form->addRow("Opening float", m_cuFloat);
    form->addRow("+ Cash sales", m_cuCashSalesLabel);
    form->addRow("+ Credit repayments in cash", m_cuRepaymentsLabel);
    form->addRow("- Expenses paid from drawer", m_cuExpensesLabel);
    form->addRow("Expected in drawer", m_cuExpectedLabel);
    form->addRow("Cash counted", m_cuCounted);
    form->addRow("Difference", m_cuDiffLabel);
    form->addRow("Notes", m_cuNotes);

    auto *saveBtn = new QPushButton("Save Cash-Up", formFrame);
    saveBtn->setMinimumHeight(36);
    connect(saveBtn, &QPushButton::clicked, this, &MainWindow::onSaveCashUpClicked);
    form->addRow(saveBtn);

    topRow->addWidget(formFrame);

    // ---- Right: today's sales by payment method ----
    auto *rightColumn = new QVBoxLayout();
    auto *breakdownHeading = new QLabel("This cashier's sales by payment method", page);
    breakdownHeading->setStyleSheet("font-size: 15px; font-weight: bold;");
    rightColumn->addWidget(breakdownHeading);

    m_cuBreakdownTable = new QTableWidget(page);
    m_cuBreakdownTable->setAlternatingRowColors(true);
    m_cuBreakdownTable->setColumnCount(4);
    m_cuBreakdownTable->setHorizontalHeaderLabels({"Method", "Sales", "Total", "Goes into drawer?"});
    m_cuBreakdownTable->horizontalHeader()->setStretchLastSection(true);
    m_cuBreakdownTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    rightColumn->addWidget(m_cuBreakdownTable, 1);
    topRow->addLayout(rightColumn, 1);

    // ---- History (Managers and Admins only) ----
    m_cuHistoryHeading = new QLabel("Recent cash-ups", page);
    m_cuHistoryHeading->setStyleSheet("font-size: 15px; font-weight: bold; margin-top: 10px;");
    mainLayout->addWidget(m_cuHistoryHeading);

    m_cuHistoryTable = new QTableWidget(page);
    m_cuHistoryTable->setAlternatingRowColors(true);
    m_cuHistoryTable->setColumnCount(7);
    m_cuHistoryTable->setHorizontalHeaderLabels(
        {"Date", "Cashier", "Opening Float", "Expected", "Counted", "Difference", "Notes"});
    m_cuHistoryTable->horizontalHeader()->setStretchLastSection(true);
    m_cuHistoryTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mainLayout->addWidget(m_cuHistoryTable, 1);

    const bool isCashier = m_currentUser.value("role").toString() == "Cashier";
    m_cuHistoryHeading->setVisible(!isCashier);
    m_cuHistoryTable->setVisible(!isCashier);

    connect(m_cuEmployee, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { refreshCashUpSummary(); });
    connect(m_cuDate, &QDateEdit::dateChanged, this, [this]() { refreshCashUpSummary(); });
    connect(m_cuFloat, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this]() { updateCashUpDifference(); });
    connect(m_cuCounted, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this]() { updateCashUpDifference(); });

    return page;
}

void MainWindow::refreshCashUpSummary()
{
    if (!m_cuEmployee || !m_cuBreakdownTable)
        return;

    if (m_cuEmployee->count() == 0) {
        m_cuCashSales = m_cuRepayments = m_cuDrawerExpenses = 0.0;
        m_cuBreakdownTable->setRowCount(0);
        updateCashUpDifference();
        return;
    }

    const int employeeId = m_cuEmployee->currentData().toInt();
    const QString date = m_cuDate->date().toString("yyyy-MM-dd");

    const QVariantMap summary = DatabaseManager::instance().getCashUpSummary(employeeId, date);
    m_cuCashSales = summary.value("cash_sales").toDouble();
    m_cuRepayments = summary.value("cash_repayments").toDouble();
    m_cuDrawerExpenses = summary.value("drawer_expenses").toDouble();

    // If this cashier already saved a cash-up for the date, show what they entered.
    const QVariantMap existing = DatabaseManager::instance().getCashUp(employeeId, date);
    {
        const QSignalBlocker blockFloat(m_cuFloat);
        const QSignalBlocker blockCounted(m_cuCounted);
        m_cuFloat->setValue(existing.value("opening_float").toDouble());
        m_cuCounted->setValue(existing.value("counted_cash").toDouble());
        m_cuNotes->setText(existing.value("notes").toString());
    }

    const auto methods = DatabaseManager::instance().getSalesByPaymentMethodForCashier(employeeId, date);
    m_cuBreakdownTable->setRowCount(methods.size());
    for (int r = 0; r < methods.size(); ++r) {
        const QString method = methods.at(r).value("payment_method").toString();
        QString where;
        if (method == "Cash")
            where = "Yes (cash)";
        else if (method == "Credit")
            where = "No - put on customer's account";
        else
            where = "No - paid electronically";

        m_cuBreakdownTable->setItem(r, 0, new QTableWidgetItem(method));
        m_cuBreakdownTable->setItem(r, 1, new QTableWidgetItem(methods.at(r).value("sale_count").toString()));
        m_cuBreakdownTable->setItem(r, 2, new QTableWidgetItem(
                                              QString("%1 %2").arg(currencySymbol())
                                                  .arg(methods.at(r).value("total").toDouble(), 0, 'f', 2)));
        m_cuBreakdownTable->setItem(r, 3, new QTableWidgetItem(where));
    }
    m_cuBreakdownTable->resizeColumnsToContents();

    updateCashUpDifference();
}

void MainWindow::updateCashUpDifference()
{
    if (!m_cuCashSalesLabel)
        return;

    const QString cur = currencySymbol();
    m_cuExpected = m_cuFloat->value() + m_cuCashSales + m_cuRepayments - m_cuDrawerExpenses;

    m_cuCashSalesLabel->setText(QString("%1 %2").arg(cur).arg(m_cuCashSales, 0, 'f', 2));
    m_cuRepaymentsLabel->setText(QString("%1 %2").arg(cur).arg(m_cuRepayments, 0, 'f', 2));
    m_cuExpensesLabel->setText(QString("%1 %2").arg(cur).arg(m_cuDrawerExpenses, 0, 'f', 2));
    m_cuExpectedLabel->setText(QString("%1 %2").arg(cur).arg(m_cuExpected, 0, 'f', 2));

    const double diff = m_cuCounted->value() - m_cuExpected;
    if (std::abs(diff) < 0.005) {
        m_cuDiffLabel->setText("Balanced");
        m_cuDiffLabel->setStyleSheet("font-weight: bold; font-size: 15px; color: #16A34A;");
    } else if (diff < 0) {
        m_cuDiffLabel->setText(QString("Short by %1 %2").arg(cur).arg(-diff, 0, 'f', 2));
        m_cuDiffLabel->setStyleSheet("font-weight: bold; font-size: 15px; color: #DC2626;");
    } else {
        m_cuDiffLabel->setText(QString("Over by %1 %2").arg(cur).arg(diff, 0, 'f', 2));
        m_cuDiffLabel->setStyleSheet("font-weight: bold; font-size: 15px; color: #D97706;");
    }
}

void MainWindow::onSaveCashUpClicked()
{
    if (m_cuEmployee->count() == 0) {
        QMessageBox::warning(this, "No cashier", "Add an employee first.");
        return;
    }

    const int employeeId = m_cuEmployee->currentData().toInt();
    const QString date = m_cuDate->date().toString("yyyy-MM-dd");

    if (m_cuCounted->value() <= 0.0 && m_cuExpected > 0.0) {
        const auto choice = QMessageBox::question(
            this, "Nothing counted",
            "The counted cash is 0. Save it anyway?", QMessageBox::Yes | QMessageBox::No);
        if (choice != QMessageBox::Yes)
            return;
    }

    if (!DatabaseManager::instance().getCashUp(employeeId, date).isEmpty()) {
        const auto choice = QMessageBox::question(
            this, "Replace cash-up?",
            QString("%1 already has a cash-up saved for %2. Replace it?")
                .arg(m_cuEmployee->currentText(), date),
            QMessageBox::Yes | QMessageBox::No);
        if (choice != QMessageBox::Yes)
            return;
    }

    const int id = DatabaseManager::instance().saveCashUp(
        employeeId, date, m_cuFloat->value(),
        m_cuCashSales, m_cuRepayments, m_cuDrawerExpenses,
        m_cuExpected, m_cuCounted->value(), m_cuNotes->text().trimmed());

    if (id == -1) {
        QMessageBox::critical(this, "Error", "Could not save the cash-up.");
        return;
    }
    auditLog("Cash-up saved", QString("%1 on %2: expected %3, counted %4, difference %5")
                                  .arg(m_cuEmployee->currentText(), date)
                                  .arg(m_cuExpected, 0, 'f', 2).arg(m_cuCounted->value(), 0, 'f', 2)
                                  .arg(m_cuCounted->value() - m_cuExpected, 0, 'f', 2));

    const double diff = m_cuCounted->value() - m_cuExpected;
    QString result = "Balanced - no difference.";
    if (diff < -0.005)
        result = QString("Short by %1 %2.").arg(currencySymbol()).arg(-diff, 0, 'f', 2);
    else if (diff > 0.005)
        result = QString("Over by %1 %2.").arg(currencySymbol()).arg(diff, 0, 'f', 2);

    QMessageBox::information(this, "Cash-up saved", result);
    refreshCashUpHistory();
}

void MainWindow::refreshCashUpHistory()
{
    if (!m_cuHistoryTable || m_currentUser.value("role").toString() == "Cashier")
        return;

    const QString cur = currencySymbol();
    const auto rows = DatabaseManager::instance().getRecentCashUps(60);
    m_cuHistoryTable->setRowCount(rows.size());

    for (int r = 0; r < rows.size(); ++r) {
        const auto &row = rows.at(r);
        const double diff = row.value("difference").toDouble();

        auto money = [&cur](double v) { return QString("%1 %2").arg(cur).arg(v, 0, 'f', 2); };

        m_cuHistoryTable->setItem(r, 0, new QTableWidgetItem(row.value("cashup_date").toString()));
        m_cuHistoryTable->setItem(r, 1, new QTableWidgetItem(row.value("cashier_name").toString()));
        m_cuHistoryTable->setItem(r, 2, new QTableWidgetItem(money(row.value("opening_float").toDouble())));
        m_cuHistoryTable->setItem(r, 3, new QTableWidgetItem(money(row.value("expected_cash").toDouble())));
        m_cuHistoryTable->setItem(r, 4, new QTableWidgetItem(money(row.value("counted_cash").toDouble())));

        QString diffText = "Balanced";
        QColor color("#16A34A");
        if (diff < -0.005) { diffText = "Short " + money(-diff); color = QColor("#DC2626"); }
        else if (diff > 0.005) { diffText = "Over " + money(diff); color = QColor("#D97706"); }
        auto *diffItem = new QTableWidgetItem(diffText);
        diffItem->setForeground(color);
        QFont f = diffItem->font();
        f.setBold(true);
        diffItem->setFont(f);
        m_cuHistoryTable->setItem(r, 5, diffItem);

        m_cuHistoryTable->setItem(r, 6, new QTableWidgetItem(row.value("notes").toString()));
    }
    m_cuHistoryTable->resizeColumnsToContents();
}

// ---------------------------------------------------------------------
// Settings page
// ---------------------------------------------------------------------

QWidget* MainWindow::buildSettingsPage()
{
    auto *page = new QWidget(m_pages);
    auto *mainLayout = new QVBoxLayout(page);

    auto *heading = new QLabel("Settings", page);
    heading->setStyleSheet("font-size: 22px; font-weight: bold;");
    mainLayout->addWidget(heading);

    auto *formFrame = new QFrame(page);
    formFrame->setFrameShape(QFrame::StyledPanel);
    formFrame->setFixedWidth(360);
    auto *form = new QFormLayout(formFrame);

    m_setStoreName = new QLineEdit(formFrame);
    m_setStoreName->setPlaceholderText("e.g. Chanda's Grocery");

    m_setCurrencySymbol = new QLineEdit(formFrame);
    m_setCurrencySymbol->setPlaceholderText("e.g. K");
    m_setCurrencySymbol->setMaxLength(5);

    m_setDefaultWorkingDays = new QSpinBox(formFrame);
    m_setDefaultWorkingDays->setRange(1, 31);
    m_setDefaultWorkingDays->setValue(22);

    m_setTaxRatePercent = new QDoubleSpinBox(formFrame);
    m_setTaxRatePercent->setRange(0, 100);
    m_setTaxRatePercent->setDecimals(1);
    m_setTaxRatePercent->setSuffix(" %");
    m_setTaxRatePercent->setValue(16.0);

    form->addRow("Store name", m_setStoreName);
    form->addRow("Currency symbol", m_setCurrencySymbol);
    form->addRow("Default standard working days", m_setDefaultWorkingDays);
    form->addRow("Sales tax rate (POS)", m_setTaxRatePercent);

    m_setExpiryWarnDays = new QSpinBox(formFrame);
    m_setExpiryWarnDays->setRange(1, 365);
    m_setExpiryWarnDays->setValue(30);
    m_setExpiryWarnDays->setSuffix(" days");

    m_setMarkdown7 = new QDoubleSpinBox(formFrame);
    m_setMarkdown7->setRange(0, 100);
    m_setMarkdown7->setDecimals(0);
    m_setMarkdown7->setSuffix(" %");
    m_setMarkdown7->setValue(20);

    m_setMarkdown3 = new QDoubleSpinBox(formFrame);
    m_setMarkdown3->setRange(0, 100);
    m_setMarkdown3->setDecimals(0);
    m_setMarkdown3->setSuffix(" %");
    m_setMarkdown3->setValue(40);

    m_setRestockLookback = new QSpinBox(formFrame);
    m_setRestockLookback->setRange(7, 365);
    m_setRestockLookback->setValue(30);
    m_setRestockLookback->setSuffix(" days");
    m_setRestockLookback->setToolTip("How many days of sales to average when judging how fast a product sells.");

    m_setRestockCover = new QSpinBox(formFrame);
    m_setRestockCover->setRange(1, 180);
    m_setRestockCover->setValue(14);
    m_setRestockCover->setSuffix(" days");
    m_setRestockCover->setToolTip("A suggested order should last this many days of selling.");

    form->addRow("Restock: sales history", m_setRestockLookback);
    form->addRow("Restock: order covers", m_setRestockCover);
    form->addRow("Warn before expiry", m_setExpiryWarnDays);
    form->addRow("Markdown within 7 days", m_setMarkdown7);
    form->addRow("Markdown within 3 days", m_setMarkdown3);

    auto *saveBtn = new QPushButton("Save Settings", formFrame);
    connect(saveBtn, &QPushButton::clicked, this, &MainWindow::onSaveSettingsClicked);
    form->addRow(saveBtn);

    auto *backupBtn = new QPushButton("Backup Database...", formFrame);
    connect(backupBtn, &QPushButton::clicked, this, &MainWindow::onBackupDatabaseClicked);
    form->addRow(backupBtn);

    auto *changePwBtn = new QPushButton("Change My Password...", formFrame);
    connect(changePwBtn, &QPushButton::clicked, this, &MainWindow::onChangeMyPasswordClicked);
    form->addRow(changePwBtn);

    auto *backupNote = new QLabel(
        "Saves a copy of gms.db to a location of your choice. "
        "Do this regularly — it's your only recovery option if the database file is lost or corrupted.",
        formFrame);
    backupNote->setWordWrap(true);
    backupNote->setStyleSheet("color: gray; font-size: 11px;");
    form->addRow(backupNote);

    mainLayout->addWidget(formFrame);

    // ---- User management ----
    auto *usersHeading = new QLabel("Users", page);
    usersHeading->setStyleSheet("font-size: 18px; font-weight: bold; margin-top: 14px;");
    mainLayout->addWidget(usersHeading);

    auto *usersSplit = new QHBoxLayout();
    mainLayout->addLayout(usersSplit, 1);

    auto *userFormFrame = new QFrame(page);
    userFormFrame->setFrameShape(QFrame::StyledPanel);
    userFormFrame->setFixedWidth(300);
    auto *userForm = new QFormLayout(userFormFrame);

    m_userUsername = new QLineEdit(userFormFrame);
    m_userPassword = new QLineEdit(userFormFrame);
    m_userPassword->setEchoMode(QLineEdit::Password);
    m_userRole = new QComboBox(userFormFrame);
    m_userRole->addItems({"Admin", "Manager", "Cashier"});
    m_userLinkedEmployee = new QComboBox(userFormFrame);
    m_userLinkedEmployee->addItem("(none)", -1);

    userForm->addRow("Username", m_userUsername);
    userForm->addRow("Password", m_userPassword);
    userForm->addRow("Role", m_userRole);
    userForm->addRow("Linked employee", m_userLinkedEmployee);

    auto *addUserBtn = new QPushButton("Add User", userFormFrame);
    connect(addUserBtn, &QPushButton::clicked, this, &MainWindow::onAddUserClicked);
    userForm->addRow(addUserBtn);

    usersSplit->addWidget(userFormFrame);

    m_userTable = new QTableWidget(page);
    m_userTable->setAlternatingRowColors(true);
    m_userTable->setColumnCount(4);
    m_userTable->setHorizontalHeaderLabels({"No.", "Username", "Role", "Active"});
    m_userTable->horizontalHeader()->setStretchLastSection(true);
    m_userTable->setEditTriggers(QAbstractItemView::NoEditTriggers);

    auto *userTableColumn = new QVBoxLayout();
    userTableColumn->addWidget(m_userTable, 1);
    const bool isAdmin = m_currentUser.value("role").toString() == "Admin";
    if (isAdmin) {
        auto *userActionRow = new QHBoxLayout();
        userActionRow->addStretch();
        auto *resetPwBtn = new QPushButton("Reset Password...", page);
        connect(resetPwBtn, &QPushButton::clicked, this, &MainWindow::onResetUserPasswordClicked);
        userActionRow->addWidget(resetPwBtn);
        auto *toggleBtn = new QPushButton("Activate / Deactivate", page);
        connect(toggleBtn, &QPushButton::clicked, this, &MainWindow::onToggleUserActiveClicked);
        userActionRow->addWidget(toggleBtn);
        userTableColumn->addLayout(userActionRow);
    }
    usersSplit->addLayout(userTableColumn, 1);

    mainLayout->addStretch();

    return page;
}

void MainWindow::loadSettingsIntoForm()
{
    if (!m_setStoreName)
        return;

    m_setStoreName->setText(DatabaseManager::instance().getSetting("store_name", ""));
    m_setCurrencySymbol->setText(DatabaseManager::instance().getSetting("currency_symbol", "K"));
    m_setDefaultWorkingDays->setValue(
        DatabaseManager::instance().getSetting("default_working_days", "22").toInt());
    m_payStandardDays->setValue(m_setDefaultWorkingDays->value()); // FIX: apply at startup
    m_setTaxRatePercent->setValue(
        DatabaseManager::instance().getSetting("tax_rate_percent", "16").toDouble());
    m_setExpiryWarnDays->setValue(
        DatabaseManager::instance().getSetting("expiry_warn_days", "30").toInt());
    m_setRestockLookback->setValue(
        DatabaseManager::instance().getSetting("restock_lookback_days", "30").toInt());
    m_setRestockCover->setValue(
        DatabaseManager::instance().getSetting("restock_cover_days", "14").toInt());
    m_setMarkdown7->setValue(
        DatabaseManager::instance().getSetting("markdown_percent_7days", "20").toDouble());
    m_setMarkdown3->setValue(
        DatabaseManager::instance().getSetting("markdown_percent_3days", "40").toDouble());
}

void MainWindow::onSaveSettingsClicked()
{
    DatabaseManager::instance().setSetting("store_name", m_setStoreName->text().trimmed());
    DatabaseManager::instance().setSetting("currency_symbol", m_setCurrencySymbol->text().trimmed());
    DatabaseManager::instance().setSetting(
        "default_working_days", QString::number(m_setDefaultWorkingDays->value()));
    DatabaseManager::instance().setSetting(
        "tax_rate_percent", QString::number(m_setTaxRatePercent->value(), 'f', 1));
    DatabaseManager::instance().setSetting(
        "expiry_warn_days", QString::number(m_setExpiryWarnDays->value()));
    DatabaseManager::instance().setSetting(
        "restock_lookback_days", QString::number(m_setRestockLookback->value()));
    DatabaseManager::instance().setSetting(
        "restock_cover_days", QString::number(m_setRestockCover->value()));
    DatabaseManager::instance().setSetting(
        "markdown_percent_7days", QString::number(m_setMarkdown7->value(), 'f', 0));
    DatabaseManager::instance().setSetting(
        "markdown_percent_3days", QString::number(m_setMarkdown3->value(), 'f', 0));

    // Apply immediately where it's already read at runtime.
    m_payStandardDays->setValue(m_setDefaultWorkingDays->value());

    // FIX: apply a new currency symbol straight away.
    for (auto *box : findChildren<QDoubleSpinBox*>()) {
        if (!box->prefix().isEmpty())
            box->setPrefix(currencySymbol() + " ");
    }
    updatePosTotals();
    refreshPosProductGrid();
    refreshPurchaseCartTable();
    refreshProductTable();   // expiry colours use the new warning window
    refreshExpiryPage();
    refreshRestockPage();
    refreshDashboard();

    auditLog("Settings changed");
    QMessageBox::information(this, "Settings saved", "Your settings have been saved.");
}

void MainWindow::onBackupDatabaseClicked()
{
    const QString suggestedName = QString("gms_backup_%1.db")
    .arg(QDate::currentDate().toString("yyyy-MM-dd"));

    const QString destPath = QFileDialog::getSaveFileName(
        this, "Backup Database", suggestedName, "SQLite Database (*.db)");

    if (destPath.isEmpty())
        return; // user cancelled

    // FIX: never overwrite the live database with itself.
    const QString sourcePath = QFileInfo("gms.db").canonicalFilePath();
    if (sourcePath.isEmpty()) {
        QMessageBox::critical(this, "Backup failed", "Could not find gms.db.");
        return;
    }
    if (QFileInfo(destPath).canonicalFilePath() == sourcePath) {
        QMessageBox::warning(this, "Choose another file",
                             "That is the live database. Save the backup under a different name or folder.");
        return;
    }

    if (QFile::exists(destPath))
        QFile::remove(destPath); // QFile::copy refuses to overwrite an existing file

    if (QFile::copy("gms.db", destPath)) {
        auditLog("Database backup", destPath);
        QMessageBox::information(this, "Backup complete",
                                 QString("Database backed up to:\n%1").arg(destPath));
    } else {
        QMessageBox::critical(this, "Backup failed",
                              "Could not copy the database file. Check that gms.db exists and is not locked.");
    }
}

// ---------------------------------------------------------------------
// Settings page — user management
// ---------------------------------------------------------------------

void MainWindow::auditLog(const QString &action, const QString &details)
{
    DatabaseManager::instance().logAudit(
        m_currentUser.value("user_id").toInt(),
        m_currentUser.value("username").toString(),
        action, details);
}

bool MainWindow::changeOwnPasswordDialog(bool forced)
{
    QDialog dialog(this);
    dialog.setWindowTitle(forced ? "Choose a new password" : "Change password");
    dialog.setMinimumWidth(380);
    auto *layout = new QVBoxLayout(&dialog);

    if (forced) {
        auto *info = new QLabel(
            "You are using a default or temporary password. Please choose your own now.", &dialog);
        info->setWordWrap(true);
        info->setStyleSheet("color: #B45309;");
        layout->addWidget(info);
    }

    auto *form = new QFormLayout();
    layout->addLayout(form);
    auto *currentEdit = new QLineEdit(&dialog);
    auto *newEdit = new QLineEdit(&dialog);
    auto *confirmEdit = new QLineEdit(&dialog);
    for (auto *edit : {currentEdit, newEdit, confirmEdit})
        edit->setEchoMode(QLineEdit::Password);
    form->addRow("Current password", currentEdit);
    form->addRow("New password", newEdit);
    form->addRow("Confirm new password", confirmEdit);

    auto *hint = new QLabel("At least 6 characters. Don't reuse the default password.", &dialog);
    hint->setStyleSheet("color: gray; font-size: 11px;");
    layout->addWidget(hint);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    while (dialog.exec() == QDialog::Accepted) {
        const QString newPw = newEdit->text();
        if (newPw.length() < 6) {
            QMessageBox::warning(this, "Weak password", "The new password must be at least 6 characters.");
            continue;
        }
        if (newPw != confirmEdit->text()) {
            QMessageBox::warning(this, "Passwords differ", "The new password and its confirmation don't match.");
            continue;
        }
        if (newPw == currentEdit->text()) {
            QMessageBox::warning(this, "Same password", "Choose a password different from the current one.");
            continue;
        }
        if (newPw == "admin123") {
            QMessageBox::warning(this, "Too common", "That is the well-known default password. Choose another.");
            continue;
        }

        if (!DatabaseManager::instance().changePassword(
                m_currentUser.value("user_id").toInt(), currentEdit->text(), newPw)) {
            QMessageBox::critical(this, "Could not change password", "The current password is not correct.");
            currentEdit->clear();
            currentEdit->setFocus();
            continue;
        }

        m_currentUser.insert("must_change_password", 0);
        auditLog("Password changed");
        QMessageBox::information(this, "Password changed", "Your password has been changed.");
        return true;
    }
    return false;
}

void MainWindow::onChangeMyPasswordClicked()
{
    changeOwnPasswordDialog(false);
}

void MainWindow::onResetUserPasswordClicked()
{
    const int row = m_userTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "Select a user", "Click a user in the list first.");
        return;
    }
    const int userId = m_userTable->item(row, 0)->data(Qt::UserRole).toInt();
    const QString username = m_userTable->item(row, 1)->text();

    bool ok = false;
    const QString temp = QInputDialog::getText(
        this, "Reset password",
        QString("Temporary password for %1 (at least 6 characters):").arg(username),
        QLineEdit::Password, QString(), &ok);
    if (!ok)
        return;
    if (temp.length() < 6) {
        QMessageBox::warning(this, "Weak password", "The password must be at least 6 characters.");
        return;
    }

    if (!DatabaseManager::instance().resetUserPassword(userId, temp)) {
        QMessageBox::critical(this, "Error", "Could not reset the password.");
        return;
    }
    auditLog("Password reset", QString("for %1").arg(username));
    QMessageBox::information(this, "Password reset",
                             QString("%1 can now log in with the temporary password and will be asked to choose their own.")
                                 .arg(username));
}

void MainWindow::onToggleUserActiveClicked()
{
    const int row = m_userTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "Select a user", "Click a user in the list first.");
        return;
    }
    const int userId = m_userTable->item(row, 0)->data(Qt::UserRole).toInt();
    const QString username = m_userTable->item(row, 1)->text();
    const bool currentlyActive = m_userTable->item(row, 3)->text() == "Yes";

    if (userId == m_currentUser.value("user_id").toInt() && currentlyActive) {
        QMessageBox::warning(this, "Not allowed", "You can't deactivate the account you are signed in with.");
        return;
    }

    if (!DatabaseManager::instance().setUserActive(userId, !currentlyActive)) {
        QMessageBox::warning(this, "Not allowed",
                             "That can't be done. There must always be at least one active Admin.");
        return;
    }
    auditLog(currentlyActive ? "User deactivated" : "User activated", username);
    refreshUserTable();
}

void MainWindow::onAddUserClicked()
{
    const QString username = m_userUsername->text().trimmed();
    const QString password = m_userPassword->text();

    if (username.isEmpty() || password.isEmpty()) {
        QMessageBox::warning(this, "Missing information", "Username and password are required.");
        return;
    }
    if (password.length() < 6) {
        QMessageBox::warning(this, "Weak password", "Password should be at least 6 characters.");
        return;
    }

    // Only an Admin may create another Admin.
    if (m_userRole->currentText() == "Admin" && m_currentUser.value("role").toString() != "Admin") {
        QMessageBox::warning(this, "Not allowed", "Only an Admin can create an Admin account.");
        return;
    }

    const int employeeId = m_userLinkedEmployee->currentData().toInt(); // -1 if "(none)"

    const int newId = DatabaseManager::instance().addUser(
        username, password, m_userRole->currentText(), employeeId);

    if (newId == -1) {
        QMessageBox::critical(this, "Error", "Could not add user. Username may already be taken.");
        return;
    }
    auditLog("User added", QString("%1 (%2)").arg(username, m_userRole->currentText()));

    m_userUsername->clear();
    m_userPassword->clear();

    refreshUserTable();
}

void MainWindow::refreshUserTable()
{
    if (!m_userTable)
        return;

    const auto users = DatabaseManager::instance().getAllUsers();
    m_userTable->setRowCount(users.size());

    for (int row = 0; row < users.size(); ++row) {
        const auto &u = users.at(row);
        auto *numberItem = new QTableWidgetItem(QString::number(row + 1));
        numberItem->setTextAlignment(Qt::AlignCenter);
        numberItem->setData(Qt::UserRole, u.value("user_id"));
        m_userTable->setItem(row, 0, numberItem);
        m_userTable->setItem(row, 1, new QTableWidgetItem(u.value("username").toString()));
        m_userTable->setItem(row, 2, new QTableWidgetItem(u.value("role").toString()));
        m_userTable->setItem(row, 3, new QTableWidgetItem(u.value("is_active").toInt() ? "Yes" : "No"));
    }
    m_userTable->resizeColumnsToContents();
}