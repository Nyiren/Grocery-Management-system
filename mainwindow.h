#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QVariantMap>
#include <QMap>

class QStackedWidget;
class QTableWidget;
class QComboBox;
class QLineEdit;
class QDateEdit;
class QTimeEdit;
class QDoubleSpinBox;
class QSpinBox;
class QLabel;
class QPushButton;
class QCheckBox;
class QFrame;
class QGridLayout;
class QTimer;
class QEvent;
class LineChartWidget;
class DonutChartWidget;

// MainWindow
// ----------
// Sidebar + stacked-page shell for the Grocery Management System.
// Phase scope: Employees, Attendance, and Payroll pages are fully wired
// to DatabaseManager. The remaining sidebar modules (Dashboard, Products,
// Categories, Sales/POS, Purchases, Suppliers, Customers, Expenses,
// Reports, Settings) are stub pages to be built out in later phases —
// they exist now so the navigation shell and icon system are complete.
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(const QVariantMap &currentUser, QWidget *parent = nullptr);
    ~MainWindow() override;

private slots:
    // ---- Employees ----
    void onAddEmployeeClicked();
    void refreshEmployeeTable();
    void refreshEmployeeComboBoxes();
    void onEmployeePayBasisChanged(int index);

    // ---- Attendance ----
    void onSaveAttendanceClicked();

    // ---- Payroll ----
    void onGeneratePayrollClicked();
    void refreshPayrollTable();

    // ---- Categories ----
    void onAddCategoryClicked();
    void refreshCategoryTable();
    void refreshCategoryComboBoxes();

    // ---- Products ----
    void onAddProductClicked();
    void refreshProductTable();
    void onSetProductExpiryClicked();
    void onEditProductClicked();

    // ---- Payments / mobile money ----
    void refreshPaymentsPage();
    void onLookupReferenceClicked();

    // ---- Smart restock ----
    void refreshRestockPage();
    void onOrderSelectedRestockClicked();
    void onExportRestockClicked();

    // ---- Expiry watch ----
    void refreshExpiryPage();
    void onWriteOffStockClicked();

    // ---- Sales / POS ----
    void onAddToCartClicked(int productId, const QString &productName, double unitPrice);
    void onCompleteSaleClicked();
    void refreshCartTable();
    void refreshPosProductGrid();
    void onCategoryChipClicked(int categoryId);
    void updatePosTotals();
    void updatePosChange();
    void onHoldSaleClicked();
    void onResumeSaleClicked();
    void onClearCartClicked();
    void onPrintReceiptClicked();
    void onScanBarcodeClicked();

    // ---- Suppliers ----
    void onAddSupplierClicked();
    void refreshSupplierTable();
    void refreshSupplierComboBoxes();

    // ---- Purchases ----
    void onAddToPurchaseCartClicked();
    void onCompletePurchaseClicked();
    void refreshPurchaseCartTable();

    // ---- Reports ----
    void onGenerateReportClicked();

    // ---- Customers ----
    void onAddCustomerClicked();
    void refreshCustomerTable();
    void onRecordCreditPaymentClicked();
    void onViewStatementClicked();

    // ---- Expenses ----
    void onAddExpenseClicked();
    void refreshExpenseTable();

    // ---- Cash-up ----
    void refreshCashUpSummary();
    void updateCashUpDifference();
    void onSaveCashUpClicked();
    void refreshCashUpHistory();

    // ---- Dashboard ----
    void refreshDashboard();

    // ---- Settings ----
    void onSaveSettingsClicked();
    void onBackupDatabaseClicked();
    void loadSettingsIntoForm();
    void onAddUserClicked();
    void refreshUserTable();
    void onChangeMyPasswordClicked();
    void onResetUserPasswordClicked();
    void onToggleUserActiveClicked();

    // ---- Activity log ----
    void refreshActivityLog();

    // ---- Sidebar / navigation ----
    void onLogoutClicked();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    // Build helpers, called once from the constructor.
    void buildSidebar();

    // Light / Dark appearance.
    void applyTheme(bool dark, bool persist);
    void onToggleTheme();
    void restyleWidgetForTheme(QWidget *w);
    void buildPages();
    QWidget* buildDashboardPage();
    QWidget* buildEmployeesPage();
    QWidget* buildAttendancePage();
    QWidget* buildPayrollPage();
    QWidget* buildCategoriesPage();
    QWidget* buildProductsPage();
    QWidget* buildSalesPage();
    QWidget* buildSuppliersPage();
    QWidget* buildPurchasesPage();
    QWidget* buildReportsPage();
    QWidget* buildCustomersPage();
    QWidget* buildExpensesPage();
    QWidget* buildCashUpPage();
    QWidget* buildExpiryPage();
    QWidget* buildRestockPage();
    QWidget* buildPaymentsPage();
    QWidget* buildActivityLogPage();

    // Records an action in the activity log under the signed-in user.
    void auditLog(const QString &action, const QString &details = QString());

    // Password dialog for the signed-in user. Returns true if changed.
    bool changeOwnPasswordDialog(bool forced);
    QWidget* buildSettingsPage();
    QWidget* buildStubPage(const QString &title);
    QPushButton* addSidebarButton(const QString &text, const QString &iconResource, int pageIndex);

    // Hides sidebar buttons the current user's role isn't permitted to see.
    // Cashiers get a restricted set; Manager and Admin see everything.
    void applyRoleRestrictions();

    // Dashboard helpers.
    void applyDashboardRange(int rangeMode); // 0=Today,1=This Week,2=This Month,3=This Year
    void goToPurchasesForReorder(int productId, const QString &supplierName, int suggestedQuantity);

    QStackedWidget *m_pages = nullptr;
    QWidget *m_sidebar = nullptr;
    QPushButton *m_themeButton = nullptr;
    bool m_darkMode = false;

    // Employees page widgets
    QTableWidget *m_employeeTable = nullptr;
    QLineEdit *m_empFullName = nullptr;
    QLineEdit *m_empNationalId = nullptr;
    QLineEdit *m_empPhone = nullptr;
    QLineEdit *m_empEmail = nullptr;
    QLineEdit *m_empPosition = nullptr;
    QComboBox *m_empEmploymentType = nullptr;
    QComboBox *m_empPayBasis = nullptr;
    QDoubleSpinBox *m_empBasicSalary = nullptr;
    QDoubleSpinBox *m_empHourlyRate = nullptr;
    QDateEdit *m_empDateHired = nullptr;

    // Attendance page widgets
    QComboBox *m_attEmployee = nullptr;       // holds employee_id in item data
    QDateEdit *m_attDate = nullptr;
    QTimeEdit *m_attTimeIn = nullptr;
    QTimeEdit *m_attTimeOut = nullptr;
    QComboBox *m_attStatus = nullptr;
    QLineEdit *m_attRemarks = nullptr;
    QLabel *m_attComputedHours = nullptr;

    // Payroll page widgets
    QComboBox *m_payEmployee = nullptr;       // holds employee_id in item data
    QSpinBox *m_payMonth = nullptr;
    QSpinBox *m_payYear = nullptr;
    QDoubleSpinBox *m_payAllowances = nullptr;
    QDoubleSpinBox *m_payNapsa = nullptr;
    QDoubleSpinBox *m_payNhima = nullptr;
    QDoubleSpinBox *m_payPaye = nullptr;
    QDoubleSpinBox *m_payOtherDeductions = nullptr;
    QSpinBox *m_payStandardDays = nullptr;
    QTableWidget *m_payrollTable = nullptr;

    // Categories page widgets
    QTableWidget *m_categoryTable = nullptr;
    QLineEdit *m_catName = nullptr;
    QLineEdit *m_catDescription = nullptr;

    // Products page widgets
    QTableWidget *m_productTable = nullptr;
    QLineEdit *m_prodName = nullptr;
    QLineEdit *m_prodSku = nullptr;
    QComboBox *m_prodCategory = nullptr;       // holds category_id in item data
    QDoubleSpinBox *m_prodCostPrice = nullptr;
    QDoubleSpinBox *m_prodSellingPrice = nullptr;
    QSpinBox *m_prodQuantity = nullptr;
    QSpinBox *m_prodReorderLevel = nullptr;
    QLineEdit *m_prodUnit = nullptr;
    QDateEdit *m_prodExpiry = nullptr;         // minimum date = "No expiry"

    // Activity log page widgets
    QTableWidget *m_alTable = nullptr;
    QLineEdit *m_alSearch = nullptr;

    // Payments page widgets
    QDateEdit *m_pmDate = nullptr;
    QTableWidget *m_pmChannelTable = nullptr;
    QTableWidget *m_pmTxnTable = nullptr;
    QLabel *m_pmMobileTotalLabel = nullptr;
    QLineEdit *m_pmLookupEdit = nullptr;

    // Restock page widgets
    QLabel *m_rsItemsLabel = nullptr;
    QLabel *m_rsOutLabel = nullptr;
    QLabel *m_rsCriticalLabel = nullptr;
    QLabel *m_rsCostLabel = nullptr;
    QTableWidget *m_rsTable = nullptr;

    // Expiry page widgets
    QLabel *m_ewExpiredLabel = nullptr;
    QLabel *m_ewWeekLabel = nullptr;
    QLabel *m_ewSoonLabel = nullptr;
    QLabel *m_ewRiskLabel = nullptr;
    QLabel *m_ewWrittenOffLabel = nullptr;
    QTableWidget *m_ewTable = nullptr;

    // Sales/POS page widgets
    QComboBox *m_posEmployee = nullptr;        // cashier, holds employee_id in item data
    QComboBox *m_posCustomer = nullptr;        // optional; required for Credit sales
    QLineEdit *m_posSearch = nullptr;
    QLineEdit *m_posBarcodeInput = nullptr;    // dedicated field for USB/handheld barcode scanners
    QWidget *m_posCategoryChipRow = nullptr;
    QList<QPushButton*> m_posCategoryChips;
    int m_posSelectedCategoryId = -1;          // -1 means "All"
    QWidget *m_posProductGrid = nullptr;
    QGridLayout *m_posProductGridLayout = nullptr;
    QTableWidget *m_posCartTable = nullptr;
    QLabel *m_posSubtotalLabel = nullptr;
    QDoubleSpinBox *m_posDiscountPercent = nullptr;
    QLabel *m_posTaxLabel = nullptr;
    QLabel *m_posTotalLabel = nullptr;
    QList<QPushButton*> m_posPaymentButtons;   // Cash / Airtel Money / MTN Money / Zamtel Money / Card
    QDoubleSpinBox *m_posAmountPaid = nullptr;
    QLineEdit *m_posChangeDisplay = nullptr;
    QPushButton *m_posHoldBtn = nullptr;
    QPushButton *m_posResumeBtn = nullptr;
    QString m_lastReceiptText;

    // A single line in the in-progress sale, held in memory until checkout.
    struct CartLine {
        int productId;
        QString productName;
        int quantity;
        double unitPrice;
    };
    QList<CartLine> m_cart;
    QList<QList<CartLine>> m_heldSales; // simple LIFO stack for "Hold Sale" / "Resume Sale"

    // Suppliers page widgets
    QTableWidget *m_supplierTable = nullptr;
    QLineEdit *m_supName = nullptr;
    QLineEdit *m_supContactPerson = nullptr;
    QLineEdit *m_supPhone = nullptr;
    QLineEdit *m_supEmail = nullptr;
    QLineEdit *m_supAddress = nullptr;

    // Purchases page widgets
    QComboBox *m_purSupplier = nullptr;        // holds supplier_id in item data
    QComboBox *m_purEmployee = nullptr;        // who received the stock, holds employee_id
    QComboBox *m_purProduct = nullptr;         // holds product_id in item data
    QSpinBox *m_purQuantity = nullptr;
    QDoubleSpinBox *m_purUnitCost = nullptr;
    QTableWidget *m_purCartTable = nullptr;
    QLabel *m_purTotalLabel = nullptr;

    struct PurchaseCartLine {
        int productId;
        QString productName;
        int quantity;
        double unitCost;
    };
    QList<PurchaseCartLine> m_purchaseCart;

    // Reports page widgets
    QSpinBox *m_repMonth = nullptr;
    QSpinBox *m_repYear = nullptr;
    QLabel *m_repSalesLabel = nullptr;
    QLabel *m_repPurchasesLabel = nullptr;
    QLabel *m_repPayrollLabel = nullptr;
    QLabel *m_repExpensesLabel = nullptr;
    QLabel *m_repNetLabel = nullptr;
    QLabel *m_repCreditLabel = nullptr;
    QFrame *m_repNetCard = nullptr;
    QTableWidget *m_repLowStockTable = nullptr;

    // Customers page widgets
    QTableWidget *m_customerTable = nullptr;
    QLineEdit *m_custName = nullptr;
    QLineEdit *m_custPhone = nullptr;
    QLineEdit *m_custEmail = nullptr;
    QLineEdit *m_custAddress = nullptr;
    QDoubleSpinBox *m_custCreditLimit = nullptr;
    QLabel *m_custTotalOwedLabel = nullptr;

    // Expenses page widgets
    QTableWidget *m_expenseTable = nullptr;
    QLineEdit *m_expDescription = nullptr;
    QComboBox *m_expCategory = nullptr;
    QDoubleSpinBox *m_expAmount = nullptr;
    QDateEdit *m_expDate = nullptr;
    QComboBox *m_expEmployee = nullptr;        // who recorded it, holds employee_id
    QCheckBox *m_expFromDrawer = nullptr;      // paid with cash from the till

    // Cash-up page widgets
    QComboBox *m_cuEmployee = nullptr;         // cashier, holds employee_id
    QDateEdit *m_cuDate = nullptr;
    QDoubleSpinBox *m_cuFloat = nullptr;
    QLabel *m_cuCashSalesLabel = nullptr;
    QLabel *m_cuRepaymentsLabel = nullptr;
    QLabel *m_cuExpensesLabel = nullptr;
    QLabel *m_cuExpectedLabel = nullptr;
    QDoubleSpinBox *m_cuCounted = nullptr;
    QLabel *m_cuDiffLabel = nullptr;
    QLineEdit *m_cuNotes = nullptr;
    QTableWidget *m_cuBreakdownTable = nullptr;
    QLabel *m_cuHistoryHeading = nullptr;
    QTableWidget *m_cuHistoryTable = nullptr;
    double m_cuCashSales = 0.0;
    double m_cuRepayments = 0.0;
    double m_cuDrawerExpenses = 0.0;
    double m_cuExpected = 0.0;

    // Dashboard page widgets
    // Header row (search, notifications, live clock)
    QLineEdit *m_dashSearchEdit = nullptr;
    QPushButton *m_dashNotifButton = nullptr;
    QLabel *m_dashDateTimeLabel = nullptr;
    QTimer *m_dashClockTimer = nullptr;

    // Summary cards — each has a big value line and a smaller delta/context line
    QLabel *m_dashSalesValueLabel = nullptr;
    QLabel *m_dashSalesDeltaLabel = nullptr;
    QLabel *m_dashProductsValueLabel = nullptr;
    QLabel *m_dashProductsDeltaLabel = nullptr;
    QLabel *m_dashEmployeesValueLabel = nullptr;
    QLabel *m_dashEmployeesDeltaLabel = nullptr;
    QLabel *m_dashLowStockValueLabel = nullptr;
    QLabel *m_dashLowStockDeltaLabel = nullptr;
    QLabel *m_dashExpiryValueLabel = nullptr;
    QLabel *m_dashExpiryDeltaLabel = nullptr;

    // Sales Overview: line chart + Today/This Week/This Month/This Year filters
    LineChartWidget *m_dashLineChart = nullptr;
    QList<QPushButton*> m_dashRangeButtons;
    int m_dashSalesRangeMode = 1; // 0=Today, 1=This Week, 2=This Month, 3=This Year

    // Sales by Category donut + its legend (legend rows are rebuilt each refresh)
    DonutChartWidget *m_dashCategoryDonut = nullptr;
    QWidget *m_dashCategoryLegend = nullptr;

    // Top Selling Products (rows rebuilt each refresh)
    QWidget *m_dashTopProductsContainer = nullptr;

    // Inventory Status donut + counts
    DonutChartWidget *m_dashInventoryDonut = nullptr;
    QLabel *m_dashInStockCountLabel = nullptr;
    QLabel *m_dashLowStockCountLabel = nullptr;
    QLabel *m_dashOutOfStockCountLabel = nullptr;

    // Recent Sales
    QTableWidget *m_dashRecentSalesTable = nullptr;

    // Needs Restocking (Product / Current Stock / Reorder Level / Supplier / Status / Action)
    QTableWidget *m_dashLowStockTable = nullptr;

    // Settings page widgets
    QLineEdit *m_setStoreName = nullptr;
    QLineEdit *m_setCurrencySymbol = nullptr;
    QSpinBox *m_setDefaultWorkingDays = nullptr;
    QDoubleSpinBox *m_setTaxRatePercent = nullptr;
    QSpinBox *m_setExpiryWarnDays = nullptr;
    QSpinBox *m_setRestockLookback = nullptr;
    QSpinBox *m_setRestockCover = nullptr;
    QDoubleSpinBox *m_setMarkdown7 = nullptr;
    QDoubleSpinBox *m_setMarkdown3 = nullptr;

    // Settings — user management widgets
    QLineEdit *m_userUsername = nullptr;
    QLineEdit *m_userPassword = nullptr;
    QComboBox *m_userRole = nullptr;
    QComboBox *m_userLinkedEmployee = nullptr;  // optional, holds employee_id
    QTableWidget *m_userTable = nullptr;

    QVariantMap m_currentUser;

    // Sidebar buttons keyed by their label, so applyRoleRestrictions()
    // can hide the ones a Cashier shouldn't see.
    QMap<QString, QPushButton*> m_sidebarButtons;
};

#endif // MAINWINDOW_H