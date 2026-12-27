#ifndef DATABASEMANAGER_H
#define DATABASEMANAGER_H

#include <QObject>
#include <QSqlDatabase>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

// DatabaseManager
// ----------------
// Singleton wrapper around the SQLite connection used by the whole
// Grocery Management System (GMS). Owns schema creation and exposes
// simple, typed helper methods so the rest of the app never has to
// touch raw QSqlQuery objects directly.
//
// Usage:
//     if (!DatabaseManager::instance().openDatabase())
//         // handle failure
//
class DatabaseManager : public QObject
{
    Q_OBJECT

public:
    // Access the single shared instance.
    static DatabaseManager& instance();

    // Opens (creating if necessary) the SQLite file at dbPath and
    // ensures all required tables exist. Safe to call once at startup.
    bool openDatabase(const QString &dbPath = "gms.db");

    // Closes the connection. Called automatically on destruction.
    void closeDatabase();

    bool isOpen() const;

    // ---------- Employees ----------
    // Returns the new employee_id, or -1 on failure.
    int addEmployee(const QString &fullName,
                    const QString &nationalId,
                    const QString &phone,
                    const QString &email,
                    const QString &position,
                    const QString &employmentType,   // Full-Time / Part-Time / Contract
                    const QString &payBasis,          // Salaried / Hourly
                    double basicSalary,
                    double hourlyRate,
                    const QString &dateHired);

    QList<QVariantMap> getAllEmployees(bool activeOnly = true) const;
    QVariantMap getEmployeeById(int employeeId) const;

    // ---------- Attendance ----------
    // Records or updates a single day's attendance for an employee.
    // hoursWorked is computed by the caller (or left 0 for Absent/On Leave).
    bool recordAttendance(int employeeId,
                          const QString &workDate,   // "yyyy-MM-dd"
                          const QString &timeIn,      // "HH:mm" or empty
                          const QString &timeOut,     // "HH:mm" or empty
                          double hoursWorked,
                          const QString &status,      // Present/Absent/Late/Half-Day/On Leave
                          const QString &remarks = QString());

    // Aggregated attendance for one employee over a given month.
    // Returns days_present and total_hours via out-parameters.
    bool getMonthlyAttendanceSummary(int employeeId,
                                     int year,
                                     int month,
                                     int &daysPresent,
                                     double &totalHours) const;

    // ---------- Payroll ----------
    // Computes and stores the payroll row for one employee/month based on
    // pay_basis (Salaried vs Hourly) and the attendance summary. Returns
    // the new payroll_id, or -1 on failure.
    int generatePayroll(int employeeId,
                        int year,
                        int month,
                        double allowances,
                        double napsa,
                        double nhima,
                        double payeTax,
                        double otherDeductions,
                        int standardWorkingDays = 22);

    QList<QVariantMap> getPayrollForMonth(int year, int month) const;

    // ---------- Categories ----------
    // Returns the new category_id, or -1 on failure.
    int addCategory(const QString &name, const QString &description);
    QList<QVariantMap> getAllCategories() const;

    // ---------- Products ----------
    // Returns the new product_id, or -1 on failure.
    int addProduct(const QString &name,
                   const QString &sku,
                   int categoryId,
                   double costPrice,
                   double sellingPrice,
                   int quantityInStock,
                   int reorderLevel,
                   const QString &unit,
                   const QString &expiryDate = QString());   // yyyy-MM-dd, empty = no expiry

    QList<QVariantMap> getAllProducts() const;

    // Updates a product's details (not its stock quantity, which changes only
    // through sales, purchases and write-offs). Returns false on failure, e.g.
    // when another product already uses the same SKU/barcode.
    bool updateProduct(int productId,
                       const QString &name,
                       const QString &sku,
                       int categoryId,
                       double costPrice,
                       double sellingPrice,
                       int reorderLevel,
                       const QString &unit,
                       const QString &expiryDate);

    // Sets or clears (empty string) a product's expiry date.
    bool setProductExpiry(int productId, const QString &expiryDate);

    // ---------- Expiry watch ----------
    // Products with stock on hand whose expiry date is already past or falls
    // within `withinDays` days from today, soonest first. Each row has the
    // product fields plus "category_name", "days_left" (negative = expired)
    // and "cost_value" (stock x cost price, the money at risk).
    QList<QVariantMap> getExpiryWatchlist(int withinDays) const;

    // Removes `quantity` units from stock and records the loss at cost price.
    // Returns the write-off id, or -1 on failure (e.g. more than in stock).
    int writeOffStock(int productId,
                      int quantity,
                      const QString &reason,
                      const QString &writeOffDate,
                      int employeeId = -1);

    // Total cost of stock written off during a month.
    double getTotalWriteOffsForMonth(int year, int month) const;
    bool updateProductStock(int productId, int newQuantity);
    bool deleteProduct(int productId);
    QVariantMap getProductById(int productId) const;

    // ---------- Sales / POS ----------
    // One cart line in a sale, as entered at the till.
    struct SaleLineInput {
        int productId;
        int quantity;
        double unitPrice;   // captured at sale time, independent of later price changes
    };

    // Records a full sale atomically: inserts the sale header, inserts one
    // sale_items row per line, and decrements product stock for each line.
    // If any line has insufficient stock, or any step fails, the whole
    // sale is rolled back and nothing is written. Returns the new
    // sale_id, or -1 on failure (including insufficient stock).
    // extraCharge is added to the line-item total before it's recorded —
    // pass a negative value for a discount, positive for tax, or a
    // combination of both netted together. Stock/line-item data always
    // reflects the actual product prices; only the recorded total_amount
    // (what the customer was actually charged) is adjusted. customerId is
    // optional (pass -1 for a walk-in sale with no customer on record).
    int recordSale(int employeeId,
                   const QString &saleDate,
                   const QString &saleTime,
                   const QString &paymentMethod,
                   const QList<SaleLineInput> &items,
                   double extraCharge = 0.0,
                   int customerId = -1,
                   const QString &paymentReference = QString()); // mobile money transaction ID

    QList<QVariantMap> getSalesForDate(const QString &date) const;
    QList<QVariantMap> getSaleItems(int saleId) const;

    // ---------- Suppliers ----------
    int addSupplier(const QString &name,
                    const QString &contactPerson,
                    const QString &phone,
                    const QString &email,
                    const QString &address);
    QList<QVariantMap> getAllSuppliers() const;

    // ---------- Purchases ----------
    // One cart line in a purchase — buying stock IN, mirrors SaleLineInput.
    struct PurchaseLineInput {
        int productId;
        int quantity;
        double unitCost;
    };

    // Records a purchase atomically: inserts the purchase header, inserts
    // one purchase_items row per line, and INCREMENTS product stock for
    // each line. Rolls back entirely on any failure. Returns the new
    // purchase_id, or -1 on failure.
    int recordPurchase(int supplierId,
                       int employeeId,
                       const QString &purchaseDate,
                       const QList<PurchaseLineInput> &items);

    QList<QVariantMap> getPurchasesForDate(const QString &date) const;
    QList<QVariantMap> getPurchaseItems(int purchaseId) const;

    // ---------- Reports ----------
    // Aggregates for a given month. transactionCount is set via out-param.
    double getTotalSalesForMonth(int year, int month, int &transactionCount) const;
    double getTotalPurchasesForMonth(int year, int month, int &transactionCount) const;

    // Products at or below their reorder_level — same rule used for the
    // red highlight on the Products page, surfaced here as a report.
    QList<QVariantMap> getLowStockProducts() const;

    // Sum of net_salary across all payroll rows for a given month.
    double getTotalPayrollForMonth(int year, int month) const;

    // ---------- Customers ----------
    int addCustomer(const QString &name,
                    const QString &phone,
                    const QString &email,
                    const QString &address,
                    double creditLimit = 0.0);
    QList<QVariantMap> getAllCustomers() const;

    // ---------- Credit book ----------
    // A credit sale is a normal sale whose payment_method is "Credit".
    // What a customer owes = their credit sales - their credit payments.

    // Every customer, plus "balance" (amount currently owed). Includes credit_limit.
    QList<QVariantMap> getAllCustomersWithBalance() const;

    // Amount currently owed by one customer (0 if nothing owed).
    double getCustomerBalance(int customerId) const;

    // Sum of all balances across customers.
    double getTotalOutstandingCredit() const;

    bool setCustomerCreditLimit(int customerId, double creditLimit);

    // Records money received from a customer against their balance.
    // Returns the new payment_id, or -1 on failure.
    int recordCreditPayment(int customerId,
                            double amount,
                            const QString &paymentDate,   // yyyy-MM-dd
                            const QString &paymentMethod, // Cash / Airtel Money / ...
                            int employeeId = -1,
                            const QString &note = QString(),
                            const QString &paymentReference = QString());

    // Credit sales and payments for one customer, oldest first. Each row has
    // "txn_date", "txn_time", "type" ("Credit sale"/"Payment"), "reference", "amount".
    QList<QVariantMap> getCustomerStatement(int customerId) const;

    // Total repayments received during a month.
    double getCreditCollectedForMonth(int year, int month) const;

    // ---------- Expenses ----------
    // paidFromDrawer = true means the money came out of the till, so the
    // end-of-day cash-up subtracts it from the cash expected in the drawer.
    int addExpense(const QString &description,
                   const QString &category,
                   double amount,
                   const QString &expenseDate,
                   int employeeId,
                   bool paidFromDrawer = false);
    QList<QVariantMap> getExpensesForMonth(int year, int month) const;
    double getTotalExpensesForMonth(int year, int month) const;

    // ---------- End-of-day cash-up ----------
    // What one cashier's drawer should hold on a date, before the opening
    // float. Keys: "cash_sales", "cash_repayments", "drawer_expenses".
    // cash_sales      = that cashier's sales paid in Cash
    // cash_repayments = credit-book repayments received in Cash by that cashier
    // drawer_expenses = expenses ticked "paid from drawer" and recorded by them
    QVariantMap getCashUpSummary(int employeeId, const QString &date) const;

    // That cashier's sales on the date grouped by payment method.
    // Each row has "payment_method", "sale_count", "total".
    QList<QVariantMap> getSalesByPaymentMethodForCashier(int employeeId, const QString &date) const;

    // Saves (or replaces) the cash-up for that cashier and date.
    // Returns the cashup_id, or -1 on failure.
    int saveCashUp(int employeeId,
                   const QString &cashUpDate,
                   double openingFloat,
                   double cashSales,
                   double cashRepayments,
                   double drawerExpenses,
                   double expectedCash,
                   double countedCash,
                   const QString &notes);

    // Existing cash-up for that cashier/date, or an empty map.
    QVariantMap getCashUp(int employeeId, const QString &cashUpDate) const;

    // Most recent cash-ups, newest first, with "cashier_name".
    QList<QVariantMap> getRecentCashUps(int limit) const;

    // ---------- Payment channels / mobile money ----------
    // Finds a sale or credit repayment recorded with this transaction ID
    // (case-insensitive). Keys: "kind" ("Sale"/"Repayment"), "id", "date",
    // "method", "amount", "customer". Empty map if none.
    QVariantMap findPaymentByReference(const QString &reference) const;

    // Money by payment method for one date: every sale plus every credit
    // repayment. Each row has "method", "txn_count", "total".
    QList<QVariantMap> getPaymentChannelTotalsForDate(const QString &date) const;

    // Airtel/MTN/Zamtel sales and repayments for one date, in time order.
    // Each row has "txn_time", "kind", "method", "reference", "customer",
    // "cashier", "amount".
    QList<QVariantMap> getMobileMoneyTransactionsForDate(const QString &date) const;

    // ---------- Smart restock ----------
    // Suggests what to reorder from recent sales speed. Looks at units sold
    // over the last `lookbackDays` days (or since the first sale, if the shop
    // is newer than that) and returns products that are out of stock, at or
    // below their reorder level, or will run out within `coverDays` days.
    // Most urgent first. Each row has the product fields plus:
    //   "sold"           units sold in the window
    //   "avg_daily"      units sold per day
    //   "days_left"      days of stock left at that pace, or -1 if nothing sold
    //   "suggested_qty"  units to order to cover `coverDays` days
    //   "last_supplier"  supplier of the most recent purchase (may be empty)
    //   "unit_cost_used" last purchase cost, else the product's cost price
    //   "est_cost"       suggested_qty x unit_cost_used
    //   "status"         "Out of stock", "Critical" (3 days or less) or "Low"
    QList<QVariantMap> getRestockSuggestions(int lookbackDays, int coverDays) const;

    // ---------- Settings ----------
    // Simple key-value store for app-level configuration (store name,
    // currency, defaults). Returns defaultValue if the key isn't set yet.
    bool setSetting(const QString &key, const QString &value);
    QString getSetting(const QString &key, const QString &defaultValue = QString()) const;

    // ---------- Users / Authentication ----------
    // Returns the new user_id, or -1 on failure (e.g. duplicate username).
    // Password is hashed with SHA-256 before storage — never stored in plain text.
    int addUser(const QString &username,
                const QString &password,
                const QString &role,       // Admin / Manager / Cashier
                int employeeId = -1);

    // Checks username/password against the stored hash. Returns the user's
    // record (user_id, username, role, employee_id) on success, or an
    // empty map on failure (wrong username, wrong password, or inactive account).
    QVariantMap verifyLogin(const QString &username, const QString &password) const;

    QList<QVariantMap> getAllUsers() const;

    // A user changing their own password: the current one must match.
    bool changePassword(int userId, const QString &currentPassword, const QString &newPassword);

    // An admin setting a temporary password. The user is asked to choose
    // their own at next login.
    bool resetUserPassword(int userId, const QString &newPassword);

    // Activates or deactivates an account. Refuses to deactivate the last
    // active Admin. Returns false on failure.
    bool setUserActive(int userId, bool active);

    // ---------- Activity log (audit trail) ----------
    // Records who did what. Never put passwords in `details`.
    void logAudit(int userId, const QString &username,
                  const QString &action, const QString &details = QString()) const;

    // Newest first. Each row has "log_id", "logged_at" (local time),
    // "username", "action", "details".
    QList<QVariantMap> getAuditLog(int limit) const;

    // ---------- Dashboard analytics ----------
    // Daily sales totals for the last `days` days (including today),
    // oldest first, with every day present even if it had zero sales.
    // Each entry has "date" (yyyy-MM-dd) and "total".
    QList<QVariantMap> getDailySalesForLastDays(int days) const;

    // Daily sales totals from the 1st of the given month through today
    // (or through the month's last day, if it's a past month). Each
    // entry has "date" (yyyy-MM-dd) and "total".
    QList<QVariantMap> getDailySalesForMonth(int year, int month) const;

    // Hourly sales totals for a single date, covering business hours
    // (6:00-21:00). Each entry has "hour" (0-23) and "total".
    QList<QVariantMap> getHourlySalesForDate(const QString &date) const;

    // Monthly sales totals for a given year. Each entry has "month"
    // (1-12) and "total".
    QList<QVariantMap> getMonthlySalesForYear(int year) const;

    // Quantity sold per product for a given month, highest first,
    // limited to `limit` rows. Each entry has "name" and "quantity".
    QList<QVariantMap> getTopSellingProducts(int year, int month, int limit) const;

    // Total sales amount grouped by product category for a given month.
    // Each entry has "category_name" and "total".
    QList<QVariantMap> getSalesByCategoryForMonth(int year, int month) const;

    // Counts of products that are in stock (above reorder level), low
    // stock (at or below reorder level but not zero), and out of stock.
    struct InventoryStatusCounts {
        int inStock = 0;
        int lowStock = 0;
        int outOfStock = 0;
    };
    InventoryStatusCounts getInventoryStatusCounts() const;

    // The most recent `limit` sales, with customer name (or "Walk-in
    // customer" if none was recorded), item count, and payment method —
    // used for the Dashboard's Recent Sales table.
    QList<QVariantMap> getRecentSales(int limit) const;

    // Same rule as getLowStockProducts(), enriched with the supplier
    // from each product's most recent purchase (if any have been
    // recorded) as "last_supplier".
    QList<QVariantMap> getLowStockProductsWithSupplier() const;

    // Number of distinct employees with a Present/Late attendance record
    // on the given date.
    int getPresentEmployeeCount(const QString &date) const;

    // Number of products first added (created_at) during the given month.
    int getNewProductCountForMonth(int year, int month) const;

private:
    void ensureDefaultAdmin(); // seeds admin/admin123 the first time the users table is empty
    void migrateSchema();      // adds columns introduced after the initial schema, if missing
    void rebuildSalesTableWithoutPaymentCheck(); // lets payment_method hold any label (e.g. Credit)
    explicit DatabaseManager(QObject *parent = nullptr);
    ~DatabaseManager() override;

    DatabaseManager(const DatabaseManager&) = delete;
    DatabaseManager& operator=(const DatabaseManager&) = delete;

    bool createSchema();

    QSqlDatabase m_db;
};

#endif // DATABASEMANAGER_H