#include "databasemanager.h"

#include <QSqlQuery>
#include <QSqlError>
#include <QSqlRecord>
#include <QVariant>
#include <QDebug>
#include <QCryptographicHash>
#include <QDate>
#include <QMap>
#include <QRandomGenerator>
#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------
// Password hashing
// ---------------------------------------------------------------------
// New passwords are stored as "v2$<salt>$<hash>": a random salt per password
// and repeated SHA-256 rounds, so identical passwords don't produce identical
// hashes and guessing is slower. Older accounts used a plain SHA-256 hash;
// those still log in and are upgraded automatically on their next login.

namespace {
QString hashWithSalt(const QString &password, const QByteArray &salt)
{
    const QByteArray pw = password.toUtf8();
    QByteArray h = pw;
    for (int i = 0; i < 20000; ++i)
        h = QCryptographicHash::hash(salt + h + pw, QCryptographicHash::Sha256);
    return QString::fromLatin1(h.toHex());
}

QString makePasswordHash(const QString &password)
{
    QByteArray salt(16, 0);
    for (int i = 0; i < salt.size(); ++i)
        salt[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
    return QString("v2$%1$%2").arg(QString::fromLatin1(salt.toHex()), hashWithSalt(password, salt));
}

QString legacyPasswordHash(const QString &password)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(password.toUtf8(), QCryptographicHash::Sha256).toHex());
}

bool isLegacyHash(const QString &stored)
{
    return !stored.startsWith("v2$");
}

bool passwordMatches(const QString &stored, const QString &password)
{
    if (isLegacyHash(stored))
        return stored == legacyPasswordHash(password);

    const QStringList parts = stored.split('$');
    if (parts.size() != 3)
        return false;
    return parts.at(2) == hashWithSalt(password, QByteArray::fromHex(parts.at(1).toLatin1()));
}
} // namespace

DatabaseManager::DatabaseManager(QObject *parent)
    : QObject(parent)
{
}

DatabaseManager::~DatabaseManager()
{
    closeDatabase();
}

DatabaseManager& DatabaseManager::instance()
{
    static DatabaseManager instance;
    return instance;
}

bool DatabaseManager::openDatabase(const QString &dbPath)
{
    if (m_db.isOpen())
        return true;

    m_db = QSqlDatabase::addDatabase("QSQLITE", "gms_connection");
    m_db.setDatabaseName(dbPath);

    if (!m_db.open()) {
        qWarning() << "DatabaseManager: failed to open database:" << m_db.lastError().text();
        return false;
    }

    // Enforce foreign key constraints (off by default in SQLite).
    QSqlQuery pragma(m_db);
    pragma.exec("PRAGMA foreign_keys = ON;");

    if (!createSchema()) {
        qWarning() << "DatabaseManager: schema creation failed.";
        return false;
    }

    migrateSchema();

    return true;
}

void DatabaseManager::closeDatabase()
{
    if (m_db.isOpen())
        m_db.close();
}

bool DatabaseManager::isOpen() const
{
    return m_db.isOpen();
}

bool DatabaseManager::createSchema()
{
    QSqlQuery q(m_db);

    const bool ok =
        q.exec(R"(
            CREATE TABLE IF NOT EXISTS employees (
                employee_id     INTEGER PRIMARY KEY AUTOINCREMENT,
                full_name       TEXT NOT NULL,
                national_id     TEXT UNIQUE,
                phone           TEXT,
                email           TEXT,
                position        TEXT NOT NULL,
                employment_type TEXT CHECK(employment_type IN ('Full-Time','Part-Time','Contract')) DEFAULT 'Full-Time',
                pay_basis       TEXT CHECK(pay_basis IN ('Salaried','Hourly')) DEFAULT 'Salaried',
                basic_salary    REAL NOT NULL DEFAULT 0,
                hourly_rate     REAL DEFAULT 0,
                date_hired      DATE NOT NULL,
                status          TEXT CHECK(status IN ('Active','Suspended','Terminated')) DEFAULT 'Active',
                created_at      DATETIME DEFAULT CURRENT_TIMESTAMP
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS attendance (
                attendance_id   INTEGER PRIMARY KEY AUTOINCREMENT,
                employee_id     INTEGER NOT NULL,
                work_date       DATE NOT NULL,
                time_in         TIME,
                time_out        TIME,
                hours_worked    REAL DEFAULT 0,
                status          TEXT CHECK(status IN ('Present','Absent','Late','Half-Day','On Leave')) DEFAULT 'Present',
                remarks         TEXT,
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id),
                UNIQUE(employee_id, work_date)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS payroll (
                payroll_id       INTEGER PRIMARY KEY AUTOINCREMENT,
                employee_id      INTEGER NOT NULL,
                pay_period_month INTEGER NOT NULL,
                pay_period_year  INTEGER NOT NULL,
                pay_basis        TEXT NOT NULL DEFAULT 'Salaried',
                days_present     INTEGER DEFAULT 0,
                total_hours      REAL DEFAULT 0,
                gross_salary     REAL NOT NULL,
                allowances       REAL DEFAULT 0,
                napsa            REAL DEFAULT 0,
                nhima            REAL DEFAULT 0,
                paye_tax         REAL DEFAULT 0,
                other_deductions REAL DEFAULT 0,
                net_salary       REAL NOT NULL,
                generated_on     DATETIME DEFAULT CURRENT_TIMESTAMP,
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id),
                UNIQUE(employee_id, pay_period_month, pay_period_year)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS categories (
                category_id     INTEGER PRIMARY KEY AUTOINCREMENT,
                name            TEXT NOT NULL UNIQUE,
                description     TEXT
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS products (
                product_id      INTEGER PRIMARY KEY AUTOINCREMENT,
                name            TEXT NOT NULL,
                sku             TEXT UNIQUE,
                category_id     INTEGER,
                cost_price      REAL NOT NULL DEFAULT 0,
                selling_price   REAL NOT NULL DEFAULT 0,
                quantity_in_stock INTEGER NOT NULL DEFAULT 0,
                reorder_level   INTEGER NOT NULL DEFAULT 0,
                unit            TEXT DEFAULT 'each',
                expiry_date     DATE,
                created_at      DATETIME DEFAULT CURRENT_TIMESTAMP,
                FOREIGN KEY (category_id) REFERENCES categories(category_id)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS stock_writeoffs (
                writeoff_id     INTEGER PRIMARY KEY AUTOINCREMENT,
                product_id      INTEGER NOT NULL,
                quantity        INTEGER NOT NULL,
                unit_cost       REAL NOT NULL DEFAULT 0,
                loss_amount     REAL NOT NULL DEFAULT 0,
                reason          TEXT NOT NULL DEFAULT 'Expired',
                writeoff_date   DATE NOT NULL,
                employee_id     INTEGER,
                created_at      DATETIME DEFAULT CURRENT_TIMESTAMP,
                FOREIGN KEY (product_id) REFERENCES products(product_id),
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS sales (
                sale_id         INTEGER PRIMARY KEY AUTOINCREMENT,
                employee_id     INTEGER NOT NULL,
                customer_id     INTEGER,
                sale_date       DATE NOT NULL,
                sale_time       TIME NOT NULL,
                total_amount    REAL NOT NULL DEFAULT 0,
                payment_method  TEXT NOT NULL DEFAULT 'Cash',
                payment_reference TEXT,
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id),
                FOREIGN KEY (customer_id) REFERENCES customers(customer_id)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS sale_items (
                sale_item_id    INTEGER PRIMARY KEY AUTOINCREMENT,
                sale_id         INTEGER NOT NULL,
                product_id      INTEGER NOT NULL,
                quantity        INTEGER NOT NULL,
                unit_price      REAL NOT NULL,
                subtotal        REAL NOT NULL,
                FOREIGN KEY (sale_id) REFERENCES sales(sale_id),
                FOREIGN KEY (product_id) REFERENCES products(product_id)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS suppliers (
                supplier_id     INTEGER PRIMARY KEY AUTOINCREMENT,
                name            TEXT NOT NULL,
                contact_person  TEXT,
                phone           TEXT,
                email           TEXT,
                address         TEXT
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS purchases (
                purchase_id     INTEGER PRIMARY KEY AUTOINCREMENT,
                supplier_id     INTEGER NOT NULL,
                employee_id     INTEGER NOT NULL,
                purchase_date   DATE NOT NULL,
                total_amount    REAL NOT NULL DEFAULT 0,
                FOREIGN KEY (supplier_id) REFERENCES suppliers(supplier_id),
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS purchase_items (
                purchase_item_id INTEGER PRIMARY KEY AUTOINCREMENT,
                purchase_id      INTEGER NOT NULL,
                product_id       INTEGER NOT NULL,
                quantity         INTEGER NOT NULL,
                unit_cost        REAL NOT NULL,
                subtotal         REAL NOT NULL,
                FOREIGN KEY (purchase_id) REFERENCES purchases(purchase_id),
                FOREIGN KEY (product_id) REFERENCES products(product_id)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS customers (
                customer_id     INTEGER PRIMARY KEY AUTOINCREMENT,
                name            TEXT NOT NULL,
                phone           TEXT,
                email           TEXT,
                address         TEXT,
                credit_limit    REAL NOT NULL DEFAULT 0,
                created_at      DATETIME DEFAULT CURRENT_TIMESTAMP
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS credit_payments (
                payment_id      INTEGER PRIMARY KEY AUTOINCREMENT,
                customer_id     INTEGER NOT NULL,
                amount          REAL NOT NULL,
                payment_date    DATE NOT NULL,
                payment_method  TEXT NOT NULL DEFAULT 'Cash',
                payment_reference TEXT,
                employee_id     INTEGER,
                note            TEXT,
                created_at      DATETIME DEFAULT CURRENT_TIMESTAMP,
                FOREIGN KEY (customer_id) REFERENCES customers(customer_id),
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS expenses (
                expense_id      INTEGER PRIMARY KEY AUTOINCREMENT,
                description     TEXT NOT NULL,
                category        TEXT NOT NULL DEFAULT 'Other',
                amount          REAL NOT NULL,
                expense_date    DATE NOT NULL,
                employee_id     INTEGER,
                paid_from_drawer INTEGER NOT NULL DEFAULT 0,
                created_at      DATETIME DEFAULT CURRENT_TIMESTAMP,
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS cash_ups (
                cashup_id        INTEGER PRIMARY KEY AUTOINCREMENT,
                employee_id      INTEGER NOT NULL,
                cashup_date      DATE NOT NULL,
                opening_float    REAL NOT NULL DEFAULT 0,
                cash_sales       REAL NOT NULL DEFAULT 0,
                cash_repayments  REAL NOT NULL DEFAULT 0,
                drawer_expenses  REAL NOT NULL DEFAULT 0,
                expected_cash    REAL NOT NULL DEFAULT 0,
                counted_cash     REAL NOT NULL DEFAULT 0,
                difference       REAL NOT NULL DEFAULT 0,
                notes            TEXT,
                created_at       DATETIME DEFAULT CURRENT_TIMESTAMP,
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id),
                UNIQUE(employee_id, cashup_date)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS settings (
                setting_key     TEXT PRIMARY KEY,
                setting_value   TEXT
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS users (
                user_id         INTEGER PRIMARY KEY AUTOINCREMENT,
                username        TEXT NOT NULL UNIQUE,
                password_hash   TEXT NOT NULL,
                role            TEXT CHECK(role IN ('Admin','Manager','Cashier')) DEFAULT 'Cashier',
                employee_id     INTEGER,
                is_active       INTEGER NOT NULL DEFAULT 1,
                must_change_password INTEGER NOT NULL DEFAULT 0,
                created_at      DATETIME DEFAULT CURRENT_TIMESTAMP,
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id)
            );
        )")
        && q.exec(R"(
            CREATE TABLE IF NOT EXISTS audit_log (
                log_id          INTEGER PRIMARY KEY AUTOINCREMENT,
                logged_at       DATETIME DEFAULT CURRENT_TIMESTAMP,
                user_id         INTEGER,
                username        TEXT,
                action          TEXT NOT NULL,
                details         TEXT
            );
        )");

    if (!ok) {
        qWarning() << "DatabaseManager: createSchema error:" << q.lastError().text();
        return false;
    }

    ensureDefaultAdmin();
    return true;
}

void DatabaseManager::migrateSchema()
{
    // customer_id was added to `sales` after the initial schema, so a
    // completed sale can be attributed to a customer (Dashboard's Recent
    // Sales, future purchase history). CREATE TABLE IF NOT EXISTS above
    // already includes it for brand-new databases, but an existing
    // gms.db created before this change won't have the column yet.
    // SQLite has no "ADD COLUMN IF NOT EXISTS", so check first via
    // PRAGMA table_info() and only alter if it's actually missing —
    // this never touches or resets any existing data.
    QSqlQuery info(m_db);
    info.exec("PRAGMA table_info(sales);");
    bool hasCustomerId = false;
    while (info.next()) {
        if (info.value("name").toString() == "customer_id") {
            hasCustomerId = true;
            break;
        }
    }

    if (!hasCustomerId) {
        QSqlQuery alter(m_db);
        if (!alter.exec("ALTER TABLE sales ADD COLUMN customer_id INTEGER REFERENCES customers(customer_id);"))
            qWarning() << "migrateSchema: failed to add sales.customer_id:" << alter.lastError().text();
        else
            qInfo() << "DatabaseManager: migrated sales table — added customer_id column.";
    }

    // Credit book: customers.credit_limit.
    QSqlQuery cinfo(m_db);
    cinfo.exec("PRAGMA table_info(customers);");
    bool hasCreditLimit = false;
    while (cinfo.next()) {
        if (cinfo.value("name").toString() == "credit_limit") {
            hasCreditLimit = true;
            break;
        }
    }
    if (!hasCreditLimit) {
        QSqlQuery alter(m_db);
        if (!alter.exec("ALTER TABLE customers ADD COLUMN credit_limit REAL NOT NULL DEFAULT 0;"))
            qWarning() << "migrateSchema: failed to add customers.credit_limit:" << alter.lastError().text();
    }

    // Expiry watch: products.expiry_date.
    QSqlQuery pinfo(m_db);
    pinfo.exec("PRAGMA table_info(products);");
    bool hasExpiry = false;
    while (pinfo.next()) {
        if (pinfo.value("name").toString() == "expiry_date") {
            hasExpiry = true;
            break;
        }
    }
    if (!hasExpiry) {
        QSqlQuery alter(m_db);
        if (!alter.exec("ALTER TABLE products ADD COLUMN expiry_date DATE;"))
            qWarning() << "migrateSchema: failed to add products.expiry_date:" << alter.lastError().text();
    }

    // Cash-up: expenses.paid_from_drawer.
    QSqlQuery einfo(m_db);
    einfo.exec("PRAGMA table_info(expenses);");
    bool hasDrawerFlag = false;
    while (einfo.next()) {
        if (einfo.value("name").toString() == "paid_from_drawer") {
            hasDrawerFlag = true;
            break;
        }
    }
    if (!hasDrawerFlag) {
        QSqlQuery alter(m_db);
        if (!alter.exec("ALTER TABLE expenses ADD COLUMN paid_from_drawer INTEGER NOT NULL DEFAULT 0;"))
            qWarning() << "migrateSchema: failed to add expenses.paid_from_drawer:" << alter.lastError().text();
    }

    // Older databases restrict sales.payment_method to three values, which
    // rejects "Credit" (and the Airtel/MTN/Zamtel labels). Rebuild without it.
    QSqlQuery sq(m_db);
    if (sq.exec("SELECT sql FROM sqlite_master WHERE type='table' AND name='sales';") && sq.next()
        && sq.value(0).toString().contains("CHECK", Qt::CaseInsensitive)) {
        rebuildSalesTableWithoutPaymentCheck();
    }

    // Passwords: must_change_password. Anyone still on the well-known default
    // password is flagged so they are asked to change it.
    QSqlQuery uinfo(m_db);
    uinfo.exec("PRAGMA table_info(users);");
    bool hasMustChange = false;
    while (uinfo.next()) {
        if (uinfo.value("name").toString() == "must_change_password") {
            hasMustChange = true;
            break;
        }
    }
    if (!hasMustChange) {
        QSqlQuery alter(m_db);
        if (alter.exec("ALTER TABLE users ADD COLUMN must_change_password INTEGER NOT NULL DEFAULT 0;")) {
            QSqlQuery flag(m_db);
            flag.prepare("UPDATE users SET must_change_password = 1 WHERE password_hash = :legacy;");
            flag.bindValue(":legacy", legacyPasswordHash("admin123"));
            flag.exec();
        } else {
            qWarning() << "migrateSchema: failed to add users.must_change_password:" << alter.lastError().text();
        }
    }

    // Mobile money: transaction ID on sales and on credit repayments.
    // Done after the rebuild above, which would otherwise drop the column.
    for (const QString &table : {QString("sales"), QString("credit_payments")}) {
        QSqlQuery tinfo(m_db);
        tinfo.exec(QString("PRAGMA table_info(%1);").arg(table));
        bool hasRef = false;
        while (tinfo.next()) {
            if (tinfo.value("name").toString() == "payment_reference") {
                hasRef = true;
                break;
            }
        }
        if (!hasRef) {
            QSqlQuery alter(m_db);
            if (!alter.exec(QString("ALTER TABLE %1 ADD COLUMN payment_reference TEXT;").arg(table)))
                qWarning() << "migrateSchema: failed to add payment_reference to" << table
                           << alter.lastError().text();
        }
    }
}

void DatabaseManager::rebuildSalesTableWithoutPaymentCheck()
{
    // Standard SQLite table rebuild. Data is copied, not reset.
    QSqlQuery q(m_db);
    q.exec("PRAGMA foreign_keys = OFF;"); // must be set outside a transaction

    if (!m_db.transaction()) {
        qWarning() << "rebuildSales: could not start transaction";
        q.exec("PRAGMA foreign_keys = ON;");
        return;
    }

    const bool ok =
        q.exec(R"(
            CREATE TABLE sales_new (
                sale_id         INTEGER PRIMARY KEY AUTOINCREMENT,
                employee_id     INTEGER NOT NULL,
                customer_id     INTEGER,
                sale_date       DATE NOT NULL,
                sale_time       TIME NOT NULL,
                total_amount    REAL NOT NULL DEFAULT 0,
                payment_method  TEXT NOT NULL DEFAULT 'Cash',
                FOREIGN KEY (employee_id) REFERENCES employees(employee_id),
                FOREIGN KEY (customer_id) REFERENCES customers(customer_id)
            );
        )")
        && q.exec(R"(
            INSERT INTO sales_new
                (sale_id, employee_id, customer_id, sale_date, sale_time, total_amount, payment_method)
            SELECT sale_id, employee_id, customer_id, sale_date, sale_time, total_amount, payment_method
            FROM sales;
        )")
        && q.exec("DROP TABLE sales;")
        && q.exec("ALTER TABLE sales_new RENAME TO sales;");

    if (ok && m_db.commit()) {
        qInfo() << "DatabaseManager: rebuilt sales table without payment_method restriction.";
    } else {
        qWarning() << "rebuildSales failed:" << q.lastError().text();
        m_db.rollback();
    }
    q.exec("PRAGMA foreign_keys = ON;");
}

// ---------------------------------------------------------------------
// Employees
// ---------------------------------------------------------------------

int DatabaseManager::addEmployee(const QString &fullName,
                                 const QString &nationalId,
                                 const QString &phone,
                                 const QString &email,
                                 const QString &position,
                                 const QString &employmentType,
                                 const QString &payBasis,
                                 double basicSalary,
                                 double hourlyRate,
                                 const QString &dateHired)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO employees
            (full_name, national_id, phone, email, position,
             employment_type, pay_basis, basic_salary, hourly_rate, date_hired)
        VALUES
            (:full_name, :national_id, :phone, :email, :position,
             :employment_type, :pay_basis, :basic_salary, :hourly_rate, :date_hired)
    )");

    q.bindValue(":full_name", fullName);
    q.bindValue(":national_id", nationalId);
    q.bindValue(":phone", phone);
    q.bindValue(":email", email);
    q.bindValue(":position", position);
    q.bindValue(":employment_type", employmentType);
    q.bindValue(":pay_basis", payBasis);
    q.bindValue(":basic_salary", basicSalary);
    q.bindValue(":hourly_rate", hourlyRate);
    q.bindValue(":date_hired", dateHired);

    if (!q.exec()) {
        qWarning() << "addEmployee failed:" << q.lastError().text();
        return -1;
    }

    return q.lastInsertId().toInt();
}

QList<QVariantMap> DatabaseManager::getAllEmployees(bool activeOnly) const
{
    QList<QVariantMap> result;

    QSqlQuery q(m_db);
    const QString sql = activeOnly
                            ? "SELECT * FROM employees WHERE status = 'Active' ORDER BY full_name;"
                            : "SELECT * FROM employees ORDER BY full_name;";

    if (!q.exec(sql)) {
        qWarning() << "getAllEmployees failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }

    return result;
}

QVariantMap DatabaseManager::getEmployeeById(int employeeId) const
{
    QVariantMap row;
    QSqlQuery q(m_db);
    q.prepare("SELECT * FROM employees WHERE employee_id = :id;");
    q.bindValue(":id", employeeId);

    if (!q.exec() || !q.next()) {
        qWarning() << "getEmployeeById failed or not found:" << q.lastError().text();
        return row;
    }

    const QSqlRecord rec = q.record();
    for (int i = 0; i < rec.count(); ++i)
        row.insert(rec.fieldName(i), q.value(i));

    return row;
}

// ---------------------------------------------------------------------
// Attendance
// ---------------------------------------------------------------------

bool DatabaseManager::recordAttendance(int employeeId,
                                       const QString &workDate,
                                       const QString &timeIn,
                                       const QString &timeOut,
                                       double hoursWorked,
                                       const QString &status,
                                       const QString &remarks)
{
    // INSERT OR REPLACE keeps this idempotent: re-submitting the same
    // employee/date (e.g. correcting a clock-out time) updates in place
    // rather than violating the UNIQUE(employee_id, work_date) constraint.
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO attendance
            (employee_id, work_date, time_in, time_out, hours_worked, status, remarks)
        VALUES
            (:employee_id, :work_date, :time_in, :time_out, :hours_worked, :status, :remarks)
        ON CONFLICT(employee_id, work_date) DO UPDATE SET
            time_in = excluded.time_in,
            time_out = excluded.time_out,
            hours_worked = excluded.hours_worked,
            status = excluded.status,
            remarks = excluded.remarks;
    )");

    q.bindValue(":employee_id", employeeId);
    q.bindValue(":work_date", workDate);
    q.bindValue(":time_in", timeIn.isEmpty() ? QVariant(QVariant::String) : timeIn);
    q.bindValue(":time_out", timeOut.isEmpty() ? QVariant(QVariant::String) : timeOut);
    q.bindValue(":hours_worked", hoursWorked);
    q.bindValue(":status", status);
    q.bindValue(":remarks", remarks);

    if (!q.exec()) {
        qWarning() << "recordAttendance failed:" << q.lastError().text();
        return false;
    }

    return true;
}

bool DatabaseManager::getMonthlyAttendanceSummary(int employeeId,
                                                  int year,
                                                  int month,
                                                  int &daysPresent,
                                                  double &totalHours) const
{
    daysPresent = 0;
    totalHours = 0.0;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT
            COUNT(*) FILTER (WHERE status = 'Present' OR status = 'Late') AS days_present,
            COALESCE(SUM(hours_worked), 0) AS total_hours
        FROM attendance
        WHERE employee_id = :employee_id
          AND strftime('%Y', work_date) = :year
          AND strftime('%m', work_date) = :month;
    )");

    q.bindValue(":employee_id", employeeId);
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));

    if (!q.exec() || !q.next()) {
        qWarning() << "getMonthlyAttendanceSummary failed:" << q.lastError().text();
        return false;
    }

    daysPresent = q.value("days_present").toInt();
    totalHours = q.value("total_hours").toDouble();
    return true;
}

// ---------------------------------------------------------------------
// Payroll
// ---------------------------------------------------------------------

int DatabaseManager::generatePayroll(int employeeId,
                                     int year,
                                     int month,
                                     double allowances,
                                     double napsa,
                                     double nhima,
                                     double payeTax,
                                     double otherDeductions,
                                     int standardWorkingDays)
{
    QVariantMap emp = getEmployeeById(employeeId);
    if (emp.isEmpty()) {
        qWarning() << "generatePayroll: employee not found:" << employeeId;
        return -1;
    }

    int daysPresent = 0;
    double totalHours = 0.0;
    if (!getMonthlyAttendanceSummary(employeeId, year, month, daysPresent, totalHours))
        return -1;

    const QString payBasis = emp.value("pay_basis").toString();
    const double basicSalary = emp.value("basic_salary").toDouble();
    const double hourlyRate = emp.value("hourly_rate").toDouble();

    double grossSalary = 0.0;

    if (payBasis == "Hourly") {
        // Pay is purely a function of hours actually worked.
        grossSalary = totalHours * hourlyRate;
    } else {
        // Salaried: full basic_salary, minus a per-day deduction for
        // each day short of the standard working days for the month.
        const double perDayRate = standardWorkingDays > 0
                                      ? basicSalary / standardWorkingDays
                                      : 0.0;
        const int daysAbsent = std::max(0, standardWorkingDays - daysPresent);
        grossSalary = basicSalary - (perDayRate * daysAbsent);
        if (grossSalary < 0)
            grossSalary = 0;
    }

    const double netSalary = grossSalary + allowances
                             - napsa - nhima - payeTax - otherDeductions;

    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO payroll
            (employee_id, pay_period_month, pay_period_year, pay_basis,
             days_present, total_hours, gross_salary, allowances,
             napsa, nhima, paye_tax, other_deductions, net_salary)
        VALUES
            (:employee_id, :month, :year, :pay_basis,
             :days_present, :total_hours, :gross_salary, :allowances,
             :napsa, :nhima, :paye_tax, :other_deductions, :net_salary)
        ON CONFLICT(employee_id, pay_period_month, pay_period_year) DO UPDATE SET
            pay_basis = excluded.pay_basis,
            days_present = excluded.days_present,
            total_hours = excluded.total_hours,
            gross_salary = excluded.gross_salary,
            allowances = excluded.allowances,
            napsa = excluded.napsa,
            nhima = excluded.nhima,
            paye_tax = excluded.paye_tax,
            other_deductions = excluded.other_deductions,
            net_salary = excluded.net_salary,
            generated_on = CURRENT_TIMESTAMP;
    )");

    q.bindValue(":employee_id", employeeId);
    q.bindValue(":month", month);
    q.bindValue(":year", year);
    q.bindValue(":pay_basis", payBasis);
    q.bindValue(":days_present", daysPresent);
    q.bindValue(":total_hours", totalHours);
    q.bindValue(":gross_salary", grossSalary);
    q.bindValue(":allowances", allowances);
    q.bindValue(":napsa", napsa);
    q.bindValue(":nhima", nhima);
    q.bindValue(":paye_tax", payeTax);
    q.bindValue(":other_deductions", otherDeductions);
    q.bindValue(":net_salary", netSalary);

    if (!q.exec()) {
        qWarning() << "generatePayroll insert failed:" << q.lastError().text();
        return -1;
    }

    // lastInsertId() is unreliable after an ON CONFLICT UPDATE, so look
    // the row back up explicitly.
    QSqlQuery lookup(m_db);
    lookup.prepare(R"(
        SELECT payroll_id FROM payroll
        WHERE employee_id = :employee_id
          AND pay_period_month = :month
          AND pay_period_year = :year;
    )");
    lookup.bindValue(":employee_id", employeeId);
    lookup.bindValue(":month", month);
    lookup.bindValue(":year", year);

    if (lookup.exec() && lookup.next())
        return lookup.value("payroll_id").toInt();

    return -1;
}

QList<QVariantMap> DatabaseManager::getPayrollForMonth(int year, int month) const
{
    QList<QVariantMap> result;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT p.*, e.full_name, e.position
        FROM payroll p
        JOIN employees e ON e.employee_id = p.employee_id
        WHERE p.pay_period_year = :year AND p.pay_period_month = :month
        ORDER BY e.full_name;
    )");
    q.bindValue(":year", year);
    q.bindValue(":month", month);

    if (!q.exec()) {
        qWarning() << "getPayrollForMonth failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }

    return result;
}

// ---------------------------------------------------------------------
// Categories
// ---------------------------------------------------------------------

int DatabaseManager::addCategory(const QString &name, const QString &description)
{
    QSqlQuery q(m_db);
    q.prepare("INSERT INTO categories (name, description) VALUES (:name, :description);");
    q.bindValue(":name", name);
    q.bindValue(":description", description);

    if (!q.exec()) {
        qWarning() << "addCategory failed:" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toInt();
}

QList<QVariantMap> DatabaseManager::getAllCategories() const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);

    if (!q.exec("SELECT * FROM categories ORDER BY name;")) {
        qWarning() << "getAllCategories failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

// ---------------------------------------------------------------------
// Products
// ---------------------------------------------------------------------

int DatabaseManager::addProduct(const QString &name,
                                const QString &sku,
                                int categoryId,
                                double costPrice,
                                double sellingPrice,
                                int quantityInStock,
                                int reorderLevel,
                                const QString &unit,
                                const QString &expiryDate)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO products
            (name, sku, category_id, cost_price, selling_price,
             quantity_in_stock, reorder_level, unit, expiry_date)
        VALUES
            (:name, :sku, :category_id, :cost_price, :selling_price,
             :quantity_in_stock, :reorder_level, :unit, :expiry_date)
    )");
    q.bindValue(":expiry_date", expiryDate.isEmpty() ? QVariant(QVariant::String) : expiryDate);

    q.bindValue(":name", name);
    q.bindValue(":sku", sku.isEmpty() ? QVariant(QVariant::String) : sku);
    q.bindValue(":category_id", categoryId > 0 ? categoryId : QVariant(QVariant::Int));
    q.bindValue(":cost_price", costPrice);
    q.bindValue(":selling_price", sellingPrice);
    q.bindValue(":quantity_in_stock", quantityInStock);
    q.bindValue(":reorder_level", reorderLevel);
    q.bindValue(":unit", unit.isEmpty() ? "each" : unit);

    if (!q.exec()) {
        qWarning() << "addProduct failed:" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toInt();
}

QList<QVariantMap> DatabaseManager::getAllProducts() const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);

    const bool ok = q.exec(R"(
        SELECT p.*, c.name AS category_name
        FROM products p
        LEFT JOIN categories c ON c.category_id = p.category_id
        ORDER BY p.name;
    )");

    if (!ok) {
        qWarning() << "getAllProducts failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

bool DatabaseManager::updateProduct(int productId,
                                    const QString &name,
                                    const QString &sku,
                                    int categoryId,
                                    double costPrice,
                                    double sellingPrice,
                                    int reorderLevel,
                                    const QString &unit,
                                    const QString &expiryDate)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        UPDATE products SET
            name = :name, sku = :sku, category_id = :category_id,
            cost_price = :cost_price, selling_price = :selling_price,
            reorder_level = :reorder_level, unit = :unit, expiry_date = :expiry_date
        WHERE product_id = :id;
    )");
    q.bindValue(":name", name);
    q.bindValue(":sku", sku.isEmpty() ? QVariant(QVariant::String) : sku);
    q.bindValue(":category_id", categoryId > 0 ? categoryId : QVariant(QVariant::Int));
    q.bindValue(":cost_price", costPrice);
    q.bindValue(":selling_price", sellingPrice);
    q.bindValue(":reorder_level", reorderLevel);
    q.bindValue(":unit", unit.isEmpty() ? "each" : unit);
    q.bindValue(":expiry_date", expiryDate.isEmpty() ? QVariant(QVariant::String) : expiryDate);
    q.bindValue(":id", productId);

    if (!q.exec()) {
        qWarning() << "updateProduct failed:" << q.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseManager::setProductExpiry(int productId, const QString &expiryDate)
{
    QSqlQuery q(m_db);
    q.prepare("UPDATE products SET expiry_date = :expiry WHERE product_id = :id;");
    q.bindValue(":expiry", expiryDate.isEmpty() ? QVariant(QVariant::String) : expiryDate);
    q.bindValue(":id", productId);

    if (!q.exec()) {
        qWarning() << "setProductExpiry failed:" << q.lastError().text();
        return false;
    }
    return true;
}

QList<QVariantMap> DatabaseManager::getExpiryWatchlist(int withinDays) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT p.*, c.name AS category_name,
               CAST(julianday(p.expiry_date) - julianday(date('now', 'localtime')) AS INTEGER) AS days_left,
               p.quantity_in_stock * p.cost_price AS cost_value
        FROM products p
        LEFT JOIN categories c ON c.category_id = p.category_id
        WHERE p.expiry_date IS NOT NULL AND p.expiry_date <> ''
          AND p.quantity_in_stock > 0
          AND julianday(p.expiry_date) - julianday(date('now', 'localtime')) <= :days
        ORDER BY p.expiry_date ASC, p.name ASC;
    )");
    q.bindValue(":days", withinDays);

    if (!q.exec()) {
        qWarning() << "getExpiryWatchlist failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

int DatabaseManager::writeOffStock(int productId,
                                   int quantity,
                                   const QString &reason,
                                   const QString &writeOffDate,
                                   int employeeId)
{
    if (quantity <= 0)
        return -1;

    const QVariantMap product = getProductById(productId);
    if (product.isEmpty() || product.value("quantity_in_stock").toInt() < quantity) {
        qWarning() << "writeOffStock: product missing or not enough stock.";
        return -1;
    }
    const double unitCost = product.value("cost_price").toDouble();

    if (!m_db.transaction())
        return -1;

    QSqlQuery stock(m_db);
    stock.prepare("UPDATE products SET quantity_in_stock = quantity_in_stock - :qty WHERE product_id = :id;");
    stock.bindValue(":qty", quantity);
    stock.bindValue(":id", productId);
    if (!stock.exec()) {
        qWarning() << "writeOffStock: stock update failed:" << stock.lastError().text();
        m_db.rollback();
        return -1;
    }

    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO stock_writeoffs
            (product_id, quantity, unit_cost, loss_amount, reason, writeoff_date, employee_id)
        VALUES
            (:product_id, :quantity, :unit_cost, :loss_amount, :reason, :writeoff_date, :employee_id)
    )");
    q.bindValue(":product_id", productId);
    q.bindValue(":quantity", quantity);
    q.bindValue(":unit_cost", unitCost);
    q.bindValue(":loss_amount", unitCost * quantity);
    q.bindValue(":reason", reason.isEmpty() ? "Expired" : reason);
    q.bindValue(":writeoff_date", writeOffDate);
    q.bindValue(":employee_id", employeeId > 0 ? employeeId : QVariant(QVariant::Int));
    if (!q.exec()) {
        qWarning() << "writeOffStock: insert failed:" << q.lastError().text();
        m_db.rollback();
        return -1;
    }

    const int id = q.lastInsertId().toInt();
    if (!m_db.commit()) {
        m_db.rollback();
        return -1;
    }
    return id;
}

double DatabaseManager::getTotalWriteOffsForMonth(int year, int month) const
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COALESCE(SUM(loss_amount), 0) AS total
        FROM stock_writeoffs
        WHERE strftime('%Y', writeoff_date) = :year
          AND strftime('%m', writeoff_date) = :month;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));
    if (!q.exec() || !q.next())
        return 0.0;
    return q.value("total").toDouble();
}

bool DatabaseManager::updateProductStock(int productId, int newQuantity)
{
    QSqlQuery q(m_db);
    q.prepare("UPDATE products SET quantity_in_stock = :qty WHERE product_id = :id;");
    q.bindValue(":qty", newQuantity);
    q.bindValue(":id", productId);

    if (!q.exec()) {
        qWarning() << "updateProductStock failed:" << q.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseManager::deleteProduct(int productId)
{
    QSqlQuery q(m_db);
    q.prepare("DELETE FROM products WHERE product_id = :id;");
    q.bindValue(":id", productId);

    if (!q.exec()) {
        qWarning() << "deleteProduct failed:" << q.lastError().text();
        return false;
    }
    return true;
}

QVariantMap DatabaseManager::getProductById(int productId) const
{
    QVariantMap row;
    QSqlQuery q(m_db);
    q.prepare("SELECT * FROM products WHERE product_id = :id;");
    q.bindValue(":id", productId);

    if (!q.exec() || !q.next()) {
        qWarning() << "getProductById failed or not found:" << q.lastError().text();
        return row;
    }

    const QSqlRecord rec = q.record();
    for (int i = 0; i < rec.count(); ++i)
        row.insert(rec.fieldName(i), q.value(i));
    return row;
}

// ---------------------------------------------------------------------
// Sales / POS
// ---------------------------------------------------------------------

int DatabaseManager::recordSale(int employeeId,
                                const QString &saleDate,
                                const QString &saleTime,
                                const QString &paymentMethod,
                                const QList<SaleLineInput> &items,
                                double extraCharge,
                                int customerId,
                                const QString &paymentReference)
{
    if (items.isEmpty()) {
        qWarning() << "recordSale: no items in cart.";
        return -1;
    }

    // Validate stock BEFORE touching the database, so a mid-sale stock
    // failure never leaves a half-written transaction.
    double total = 0.0;
    for (const auto &line : items) {
        const QVariantMap product = getProductById(line.productId);
        if (product.isEmpty()) {
            qWarning() << "recordSale: product not found:" << line.productId;
            return -1;
        }
        if (product.value("quantity_in_stock").toInt() < line.quantity) {
            qWarning() << "recordSale: insufficient stock for product" << line.productId;
            return -1;
        }
        total += line.quantity * line.unitPrice;
    }

    total += extraCharge;
    if (total < 0)
        total = 0;

    if (!m_db.transaction()) {
        qWarning() << "recordSale: could not start transaction:" << m_db.lastError().text();
        return -1;
    }

    QSqlQuery saleQuery(m_db);
    saleQuery.prepare(R"(
        INSERT INTO sales (employee_id, customer_id, sale_date, sale_time, total_amount, payment_method, payment_reference)
        VALUES (:employee_id, :customer_id, :sale_date, :sale_time, :total_amount, :payment_method, :payment_reference)
    )");
    saleQuery.bindValue(":payment_reference", paymentReference.isEmpty() ? QVariant(QVariant::String) : paymentReference);
    saleQuery.bindValue(":employee_id", employeeId);
    saleQuery.bindValue(":customer_id", customerId > 0 ? customerId : QVariant(QVariant::Int));
    saleQuery.bindValue(":sale_date", saleDate);
    saleQuery.bindValue(":sale_time", saleTime);
    saleQuery.bindValue(":total_amount", total);
    saleQuery.bindValue(":payment_method", paymentMethod);

    if (!saleQuery.exec()) {
        qWarning() << "recordSale: insert into sales failed:" << saleQuery.lastError().text();
        m_db.rollback();
        return -1;
    }

    const int saleId = saleQuery.lastInsertId().toInt();

    for (const auto &line : items) {
        const double subtotal = line.quantity * line.unitPrice;

        QSqlQuery itemQuery(m_db);
        itemQuery.prepare(R"(
            INSERT INTO sale_items (sale_id, product_id, quantity, unit_price, subtotal)
            VALUES (:sale_id, :product_id, :quantity, :unit_price, :subtotal)
        )");
        itemQuery.bindValue(":sale_id", saleId);
        itemQuery.bindValue(":product_id", line.productId);
        itemQuery.bindValue(":quantity", line.quantity);
        itemQuery.bindValue(":unit_price", line.unitPrice);
        itemQuery.bindValue(":subtotal", subtotal);

        if (!itemQuery.exec()) {
            qWarning() << "recordSale: insert into sale_items failed:" << itemQuery.lastError().text();
            m_db.rollback();
            return -1;
        }

        QSqlQuery stockQuery(m_db);
        stockQuery.prepare(R"(
            UPDATE products SET quantity_in_stock = quantity_in_stock - :qty
            WHERE product_id = :product_id;
        )");
        stockQuery.bindValue(":qty", line.quantity);
        stockQuery.bindValue(":product_id", line.productId);

        if (!stockQuery.exec()) {
            qWarning() << "recordSale: stock decrement failed:" << stockQuery.lastError().text();
            m_db.rollback();
            return -1;
        }
    }

    if (!m_db.commit()) {
        qWarning() << "recordSale: commit failed:" << m_db.lastError().text();
        m_db.rollback();
        return -1;
    }

    return saleId;
}

QList<QVariantMap> DatabaseManager::getSalesForDate(const QString &date) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT s.*, e.full_name AS cashier_name
        FROM sales s
        JOIN employees e ON e.employee_id = s.employee_id
        WHERE s.sale_date = :date
        ORDER BY s.sale_time DESC;
    )");
    q.bindValue(":date", date);

    if (!q.exec()) {
        qWarning() << "getSalesForDate failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getSaleItems(int saleId) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT si.*, p.name AS product_name
        FROM sale_items si
        JOIN products p ON p.product_id = si.product_id
        WHERE si.sale_id = :sale_id;
    )");
    q.bindValue(":sale_id", saleId);

    if (!q.exec()) {
        qWarning() << "getSaleItems failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

// ---------------------------------------------------------------------
// Suppliers
// ---------------------------------------------------------------------

int DatabaseManager::addSupplier(const QString &name,
                                 const QString &contactPerson,
                                 const QString &phone,
                                 const QString &email,
                                 const QString &address)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO suppliers (name, contact_person, phone, email, address)
        VALUES (:name, :contact_person, :phone, :email, :address)
    )");
    q.bindValue(":name", name);
    q.bindValue(":contact_person", contactPerson);
    q.bindValue(":phone", phone);
    q.bindValue(":email", email);
    q.bindValue(":address", address);

    if (!q.exec()) {
        qWarning() << "addSupplier failed:" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toInt();
}

QList<QVariantMap> DatabaseManager::getAllSuppliers() const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);

    if (!q.exec("SELECT * FROM suppliers ORDER BY name;")) {
        qWarning() << "getAllSuppliers failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

// ---------------------------------------------------------------------
// Purchases
// ---------------------------------------------------------------------

int DatabaseManager::recordPurchase(int supplierId,
                                    int employeeId,
                                    const QString &purchaseDate,
                                    const QList<PurchaseLineInput> &items)
{
    if (items.isEmpty()) {
        qWarning() << "recordPurchase: no items.";
        return -1;
    }

    double total = 0.0;
    for (const auto &line : items) {
        if (getProductById(line.productId).isEmpty()) {
            qWarning() << "recordPurchase: product not found:" << line.productId;
            return -1;
        }
        total += line.quantity * line.unitCost;
    }

    if (!m_db.transaction()) {
        qWarning() << "recordPurchase: could not start transaction:" << m_db.lastError().text();
        return -1;
    }

    QSqlQuery purchaseQuery(m_db);
    purchaseQuery.prepare(R"(
        INSERT INTO purchases (supplier_id, employee_id, purchase_date, total_amount)
        VALUES (:supplier_id, :employee_id, :purchase_date, :total_amount)
    )");
    purchaseQuery.bindValue(":supplier_id", supplierId);
    purchaseQuery.bindValue(":employee_id", employeeId);
    purchaseQuery.bindValue(":purchase_date", purchaseDate);
    purchaseQuery.bindValue(":total_amount", total);

    if (!purchaseQuery.exec()) {
        qWarning() << "recordPurchase: insert into purchases failed:" << purchaseQuery.lastError().text();
        m_db.rollback();
        return -1;
    }

    const int purchaseId = purchaseQuery.lastInsertId().toInt();

    for (const auto &line : items) {
        const double subtotal = line.quantity * line.unitCost;

        QSqlQuery itemQuery(m_db);
        itemQuery.prepare(R"(
            INSERT INTO purchase_items (purchase_id, product_id, quantity, unit_cost, subtotal)
            VALUES (:purchase_id, :product_id, :quantity, :unit_cost, :subtotal)
        )");
        itemQuery.bindValue(":purchase_id", purchaseId);
        itemQuery.bindValue(":product_id", line.productId);
        itemQuery.bindValue(":quantity", line.quantity);
        itemQuery.bindValue(":unit_cost", line.unitCost);
        itemQuery.bindValue(":subtotal", subtotal);

        if (!itemQuery.exec()) {
            qWarning() << "recordPurchase: insert into purchase_items failed:" << itemQuery.lastError().text();
            m_db.rollback();
            return -1;
        }

        // Purchases INCREASE stock — the mirror image of recordSale's decrement.
        QSqlQuery stockQuery(m_db);
        stockQuery.prepare(R"(
            UPDATE products SET quantity_in_stock = quantity_in_stock + :qty
            WHERE product_id = :product_id;
        )");
        stockQuery.bindValue(":qty", line.quantity);
        stockQuery.bindValue(":product_id", line.productId);

        if (!stockQuery.exec()) {
            qWarning() << "recordPurchase: stock increment failed:" << stockQuery.lastError().text();
            m_db.rollback();
            return -1;
        }
    }

    if (!m_db.commit()) {
        qWarning() << "recordPurchase: commit failed:" << m_db.lastError().text();
        m_db.rollback();
        return -1;
    }

    return purchaseId;
}

QList<QVariantMap> DatabaseManager::getPurchasesForDate(const QString &date) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT p.*, s.name AS supplier_name, e.full_name AS received_by
        FROM purchases p
        JOIN suppliers s ON s.supplier_id = p.supplier_id
        JOIN employees e ON e.employee_id = p.employee_id
        WHERE p.purchase_date = :date
        ORDER BY p.purchase_id DESC;
    )");
    q.bindValue(":date", date);

    if (!q.exec()) {
        qWarning() << "getPurchasesForDate failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getPurchaseItems(int purchaseId) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT pi.*, p.name AS product_name
        FROM purchase_items pi
        JOIN products p ON p.product_id = pi.product_id
        WHERE pi.purchase_id = :purchase_id;
    )");
    q.bindValue(":purchase_id", purchaseId);

    if (!q.exec()) {
        qWarning() << "getPurchaseItems failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

// ---------------------------------------------------------------------
// Reports
// ---------------------------------------------------------------------

double DatabaseManager::getTotalSalesForMonth(int year, int month, int &transactionCount) const
{
    transactionCount = 0;
    double total = 0.0;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COUNT(*) AS cnt, COALESCE(SUM(total_amount), 0) AS total
        FROM sales
        WHERE strftime('%Y', sale_date) = :year
          AND strftime('%m', sale_date) = :month;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));

    if (!q.exec() || !q.next()) {
        qWarning() << "getTotalSalesForMonth failed:" << q.lastError().text();
        return 0.0;
    }

    transactionCount = q.value("cnt").toInt();
    total = q.value("total").toDouble();
    return total;
}

double DatabaseManager::getTotalPurchasesForMonth(int year, int month, int &transactionCount) const
{
    transactionCount = 0;
    double total = 0.0;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COUNT(*) AS cnt, COALESCE(SUM(total_amount), 0) AS total
        FROM purchases
        WHERE strftime('%Y', purchase_date) = :year
          AND strftime('%m', purchase_date) = :month;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));

    if (!q.exec() || !q.next()) {
        qWarning() << "getTotalPurchasesForMonth failed:" << q.lastError().text();
        return 0.0;
    }

    transactionCount = q.value("cnt").toInt();
    total = q.value("total").toDouble();
    return total;
}

QList<QVariantMap> DatabaseManager::getLowStockProducts() const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);

    const bool ok = q.exec(R"(
        SELECT p.*, c.name AS category_name
        FROM products p
        LEFT JOIN categories c ON c.category_id = p.category_id
        WHERE p.quantity_in_stock <= p.reorder_level
        ORDER BY p.quantity_in_stock ASC;
    )");

    if (!ok) {
        qWarning() << "getLowStockProducts failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

double DatabaseManager::getTotalPayrollForMonth(int year, int month) const
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COALESCE(SUM(net_salary), 0) AS total
        FROM payroll
        WHERE pay_period_year = :year AND pay_period_month = :month;
    )");
    q.bindValue(":year", year);
    q.bindValue(":month", month);

    if (!q.exec() || !q.next()) {
        qWarning() << "getTotalPayrollForMonth failed:" << q.lastError().text();
        return 0.0;
    }

    return q.value("total").toDouble();
}

// ---------------------------------------------------------------------
// Customers
// ---------------------------------------------------------------------

int DatabaseManager::addCustomer(const QString &name,
                                 const QString &phone,
                                 const QString &email,
                                 const QString &address,
                                 double creditLimit)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO customers (name, phone, email, address, credit_limit)
        VALUES (:name, :phone, :email, :address, :credit_limit)
    )");
    q.bindValue(":credit_limit", creditLimit);
    q.bindValue(":name", name);
    q.bindValue(":phone", phone);
    q.bindValue(":email", email);
    q.bindValue(":address", address);

    if (!q.exec()) {
        qWarning() << "addCustomer failed:" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toInt();
}

QList<QVariantMap> DatabaseManager::getAllCustomers() const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);

    if (!q.exec("SELECT * FROM customers ORDER BY name;")) {
        qWarning() << "getAllCustomers failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

// ---------------------------------------------------------------------
// Credit book
// ---------------------------------------------------------------------

QList<QVariantMap> DatabaseManager::getAllCustomersWithBalance() const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    const bool ok = q.exec(R"(
        SELECT c.*,
               COALESCE((SELECT SUM(s.total_amount) FROM sales s
                         WHERE s.customer_id = c.customer_id AND s.payment_method = 'Credit'), 0)
             - COALESCE((SELECT SUM(p.amount) FROM credit_payments p
                         WHERE p.customer_id = c.customer_id), 0) AS balance
        FROM customers c
        ORDER BY c.name;
    )");
    if (!ok) {
        qWarning() << "getAllCustomersWithBalance failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        if (row.value("balance").toDouble() < 0.005)
            row.insert("balance", 0.0);
        result.append(row);
    }
    return result;
}

double DatabaseManager::getCustomerBalance(int customerId) const
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COALESCE((SELECT SUM(total_amount) FROM sales
                         WHERE customer_id = :id1 AND payment_method = 'Credit'), 0)
             - COALESCE((SELECT SUM(amount) FROM credit_payments
                         WHERE customer_id = :id2), 0) AS balance;
    )");
    q.bindValue(":id1", customerId);
    q.bindValue(":id2", customerId);
    if (!q.exec() || !q.next()) {
        qWarning() << "getCustomerBalance failed:" << q.lastError().text();
        return 0.0;
    }
    const double balance = q.value("balance").toDouble();
    return balance < 0.005 ? 0.0 : balance;
}

double DatabaseManager::getTotalOutstandingCredit() const
{
    QSqlQuery q(m_db);
    const bool ok = q.exec(R"(
        SELECT COALESCE((SELECT SUM(total_amount) FROM sales WHERE payment_method = 'Credit'), 0)
             - COALESCE((SELECT SUM(amount) FROM credit_payments), 0) AS owed;
    )");
    if (!ok || !q.next()) {
        qWarning() << "getTotalOutstandingCredit failed:" << q.lastError().text();
        return 0.0;
    }
    const double owed = q.value("owed").toDouble();
    return owed < 0.005 ? 0.0 : owed;
}

bool DatabaseManager::setCustomerCreditLimit(int customerId, double creditLimit)
{
    QSqlQuery q(m_db);
    q.prepare("UPDATE customers SET credit_limit = :limit WHERE customer_id = :id;");
    q.bindValue(":limit", creditLimit);
    q.bindValue(":id", customerId);
    if (!q.exec()) {
        qWarning() << "setCustomerCreditLimit failed:" << q.lastError().text();
        return false;
    }
    return true;
}

int DatabaseManager::recordCreditPayment(int customerId,
                                         double amount,
                                         const QString &paymentDate,
                                         const QString &paymentMethod,
                                         int employeeId,
                                         const QString &note,
                                         const QString &paymentReference)
{
    if (amount <= 0.0)
        return -1;

    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO credit_payments (customer_id, amount, payment_date, payment_method, employee_id, note, payment_reference)
        VALUES (:customer_id, :amount, :payment_date, :payment_method, :employee_id, :note, :payment_reference)
    )");
    q.bindValue(":payment_reference", paymentReference.isEmpty() ? QVariant(QVariant::String) : paymentReference);
    q.bindValue(":customer_id", customerId);
    q.bindValue(":amount", amount);
    q.bindValue(":payment_date", paymentDate);
    q.bindValue(":payment_method", paymentMethod.isEmpty() ? "Cash" : paymentMethod);
    q.bindValue(":employee_id", employeeId > 0 ? employeeId : QVariant(QVariant::Int));
    q.bindValue(":note", note);

    if (!q.exec()) {
        qWarning() << "recordCreditPayment failed:" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toInt();
}

QList<QVariantMap> DatabaseManager::getCustomerStatement(int customerId) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT sale_date AS txn_date, sale_time AS txn_time, 'Credit sale' AS type,
               'Sale #' || sale_id AS reference, total_amount AS amount
        FROM sales
        WHERE customer_id = :id1 AND payment_method = 'Credit'
        UNION ALL
        SELECT payment_date, substr(created_at, 12, 8), 'Payment',
               payment_method || COALESCE(' - ' || NULLIF(note, ''), ''), amount
        FROM credit_payments
        WHERE customer_id = :id2
        ORDER BY txn_date, txn_time;
    )");
    q.bindValue(":id1", customerId);
    q.bindValue(":id2", customerId);

    if (!q.exec()) {
        qWarning() << "getCustomerStatement failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

double DatabaseManager::getCreditCollectedForMonth(int year, int month) const
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COALESCE(SUM(amount), 0) AS total
        FROM credit_payments
        WHERE strftime('%Y', payment_date) = :year
          AND strftime('%m', payment_date) = :month;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));
    if (!q.exec() || !q.next())
        return 0.0;
    return q.value("total").toDouble();
}

// ---------------------------------------------------------------------
// Expenses
// ---------------------------------------------------------------------

int DatabaseManager::addExpense(const QString &description,
                                const QString &category,
                                double amount,
                                const QString &expenseDate,
                                int employeeId,
                                bool paidFromDrawer)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO expenses (description, category, amount, expense_date, employee_id, paid_from_drawer)
        VALUES (:description, :category, :amount, :expense_date, :employee_id, :paid_from_drawer)
    )");
    q.bindValue(":paid_from_drawer", paidFromDrawer ? 1 : 0);
    q.bindValue(":description", description);
    q.bindValue(":category", category.isEmpty() ? "Other" : category);
    q.bindValue(":amount", amount);
    q.bindValue(":expense_date", expenseDate);
    q.bindValue(":employee_id", employeeId > 0 ? employeeId : QVariant(QVariant::Int));

    if (!q.exec()) {
        qWarning() << "addExpense failed:" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toInt();
}

QList<QVariantMap> DatabaseManager::getExpensesForMonth(int year, int month) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT e.*, emp.full_name AS recorded_by
        FROM expenses e
        LEFT JOIN employees emp ON emp.employee_id = e.employee_id
        WHERE strftime('%Y', e.expense_date) = :year
          AND strftime('%m', e.expense_date) = :month
        ORDER BY e.expense_date DESC;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));

    if (!q.exec()) {
        qWarning() << "getExpensesForMonth failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

double DatabaseManager::getTotalExpensesForMonth(int year, int month) const
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COALESCE(SUM(amount), 0) AS total
        FROM expenses
        WHERE strftime('%Y', expense_date) = :year
          AND strftime('%m', expense_date) = :month;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));

    if (!q.exec() || !q.next()) {
        qWarning() << "getTotalExpensesForMonth failed:" << q.lastError().text();
        return 0.0;
    }
    return q.value("total").toDouble();
}

// ---------------------------------------------------------------------
// End-of-day cash-up
// ---------------------------------------------------------------------

QVariantMap DatabaseManager::getCashUpSummary(int employeeId, const QString &date) const
{
    QVariantMap result;
    result.insert("cash_sales", 0.0);
    result.insert("cash_repayments", 0.0);
    result.insert("drawer_expenses", 0.0);

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT
          COALESCE((SELECT SUM(total_amount) FROM sales
                    WHERE employee_id = :e1 AND sale_date = :d1 AND payment_method = 'Cash'), 0) AS cash_sales,
          COALESCE((SELECT SUM(amount) FROM credit_payments
                    WHERE employee_id = :e2 AND payment_date = :d2 AND payment_method = 'Cash'), 0) AS cash_repayments,
          COALESCE((SELECT SUM(amount) FROM expenses
                    WHERE employee_id = :e3 AND expense_date = :d3 AND paid_from_drawer = 1), 0) AS drawer_expenses;
    )");
    q.bindValue(":e1", employeeId); q.bindValue(":d1", date);
    q.bindValue(":e2", employeeId); q.bindValue(":d2", date);
    q.bindValue(":e3", employeeId); q.bindValue(":d3", date);

    if (!q.exec() || !q.next()) {
        qWarning() << "getCashUpSummary failed:" << q.lastError().text();
        return result;
    }
    result.insert("cash_sales", q.value("cash_sales"));
    result.insert("cash_repayments", q.value("cash_repayments"));
    result.insert("drawer_expenses", q.value("drawer_expenses"));
    return result;
}

QList<QVariantMap> DatabaseManager::getSalesByPaymentMethodForCashier(int employeeId, const QString &date) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT payment_method, COUNT(*) AS sale_count, COALESCE(SUM(total_amount), 0) AS total
        FROM sales
        WHERE employee_id = :employee_id AND sale_date = :date
        GROUP BY payment_method
        ORDER BY total DESC;
    )");
    q.bindValue(":employee_id", employeeId);
    q.bindValue(":date", date);

    if (!q.exec()) {
        qWarning() << "getSalesByPaymentMethodForCashier failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

int DatabaseManager::saveCashUp(int employeeId,
                                const QString &cashUpDate,
                                double openingFloat,
                                double cashSales,
                                double cashRepayments,
                                double drawerExpenses,
                                double expectedCash,
                                double countedCash,
                                const QString &notes)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO cash_ups
            (employee_id, cashup_date, opening_float, cash_sales, cash_repayments,
             drawer_expenses, expected_cash, counted_cash, difference, notes)
        VALUES
            (:employee_id, :cashup_date, :opening_float, :cash_sales, :cash_repayments,
             :drawer_expenses, :expected_cash, :counted_cash, :difference, :notes)
        ON CONFLICT(employee_id, cashup_date) DO UPDATE SET
            opening_float = excluded.opening_float,
            cash_sales = excluded.cash_sales,
            cash_repayments = excluded.cash_repayments,
            drawer_expenses = excluded.drawer_expenses,
            expected_cash = excluded.expected_cash,
            counted_cash = excluded.counted_cash,
            difference = excluded.difference,
            notes = excluded.notes,
            created_at = CURRENT_TIMESTAMP;
    )");
    q.bindValue(":employee_id", employeeId);
    q.bindValue(":cashup_date", cashUpDate);
    q.bindValue(":opening_float", openingFloat);
    q.bindValue(":cash_sales", cashSales);
    q.bindValue(":cash_repayments", cashRepayments);
    q.bindValue(":drawer_expenses", drawerExpenses);
    q.bindValue(":expected_cash", expectedCash);
    q.bindValue(":counted_cash", countedCash);
    q.bindValue(":difference", countedCash - expectedCash);
    q.bindValue(":notes", notes);

    if (!q.exec()) {
        qWarning() << "saveCashUp failed:" << q.lastError().text();
        return -1;
    }

    // lastInsertId() is unreliable after an ON CONFLICT UPDATE.
    const QVariantMap saved = getCashUp(employeeId, cashUpDate);
    return saved.isEmpty() ? -1 : saved.value("cashup_id").toInt();
}

QVariantMap DatabaseManager::getCashUp(int employeeId, const QString &cashUpDate) const
{
    QVariantMap row;
    QSqlQuery q(m_db);
    q.prepare("SELECT * FROM cash_ups WHERE employee_id = :employee_id AND cashup_date = :date;");
    q.bindValue(":employee_id", employeeId);
    q.bindValue(":date", cashUpDate);
    if (!q.exec() || !q.next())
        return row;

    const QSqlRecord rec = q.record();
    for (int i = 0; i < rec.count(); ++i)
        row.insert(rec.fieldName(i), q.value(i));
    return row;
}

QList<QVariantMap> DatabaseManager::getRecentCashUps(int limit) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT c.*, e.full_name AS cashier_name
        FROM cash_ups c
        JOIN employees e ON e.employee_id = c.employee_id
        ORDER BY c.cashup_date DESC, c.cashup_id DESC
        LIMIT :limit;
    )");
    q.bindValue(":limit", limit);
    if (!q.exec()) {
        qWarning() << "getRecentCashUps failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

// ---------------------------------------------------------------------
// Payment channels / mobile money
// ---------------------------------------------------------------------

QVariantMap DatabaseManager::findPaymentByReference(const QString &reference) const
{
    QVariantMap result;
    const QString ref = reference.trimmed();
    if (ref.isEmpty())
        return result;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT 'Sale' AS kind, s.sale_id AS id, s.sale_date AS date, s.payment_method AS method,
               s.total_amount AS amount, COALESCE(c.name, 'Walk-in customer') AS customer
        FROM sales s
        LEFT JOIN customers c ON c.customer_id = s.customer_id
        WHERE UPPER(s.payment_reference) = UPPER(:ref1)
        UNION ALL
        SELECT 'Repayment', p.payment_id, p.payment_date, p.payment_method, p.amount, c.name
        FROM credit_payments p
        JOIN customers c ON c.customer_id = p.customer_id
        WHERE UPPER(p.payment_reference) = UPPER(:ref2)
        LIMIT 1;
    )");
    q.bindValue(":ref1", ref);
    q.bindValue(":ref2", ref);

    if (!q.exec() || !q.next())
        return result;

    const QSqlRecord rec = q.record();
    for (int i = 0; i < rec.count(); ++i)
        result.insert(rec.fieldName(i), q.value(i));
    return result;
}

QList<QVariantMap> DatabaseManager::getPaymentChannelTotalsForDate(const QString &date) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT method, COUNT(*) AS txn_count, COALESCE(SUM(amount), 0) AS total
        FROM (
            SELECT payment_method AS method, total_amount AS amount FROM sales WHERE sale_date = :d1
            UNION ALL
            SELECT payment_method, amount FROM credit_payments WHERE payment_date = :d2
        )
        GROUP BY method
        ORDER BY total DESC;
    )");
    q.bindValue(":d1", date);
    q.bindValue(":d2", date);

    if (!q.exec()) {
        qWarning() << "getPaymentChannelTotalsForDate failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getMobileMoneyTransactionsForDate(const QString &date) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT * FROM (
            SELECT s.sale_time AS txn_time, 'Sale' AS kind, s.payment_method AS method,
                   COALESCE(s.payment_reference, '') AS reference,
                   COALESCE(c.name, 'Walk-in customer') AS customer,
                   e.full_name AS cashier, s.total_amount AS amount
            FROM sales s
            JOIN employees e ON e.employee_id = s.employee_id
            LEFT JOIN customers c ON c.customer_id = s.customer_id
            WHERE s.sale_date = :d1
              AND s.payment_method IN ('Airtel Money', 'MTN Money', 'Zamtel Money')
            UNION ALL
            SELECT substr(datetime(p.created_at, 'localtime'), 12, 8), 'Repayment', p.payment_method,
                   COALESCE(p.payment_reference, ''), c.name, COALESCE(e.full_name, ''), p.amount
            FROM credit_payments p
            JOIN customers c ON c.customer_id = p.customer_id
            LEFT JOIN employees e ON e.employee_id = p.employee_id
            WHERE p.payment_date = :d2
              AND p.payment_method IN ('Airtel Money', 'MTN Money', 'Zamtel Money')
        )
        ORDER BY txn_time;
    )");
    q.bindValue(":d1", date);
    q.bindValue(":d2", date);

    if (!q.exec()) {
        qWarning() << "getMobileMoneyTransactionsForDate failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

// ---------------------------------------------------------------------
// Smart restock
// ---------------------------------------------------------------------

QList<QVariantMap> DatabaseManager::getRestockSuggestions(int lookbackDays, int coverDays) const
{
    QList<QVariantMap> result;
    lookbackDays = std::max(1, lookbackDays);
    coverDays = std::max(1, coverDays);

    // A shop that started selling recently shouldn't have its averages
    // watered down by days before its first sale.
    int effectiveDays = lookbackDays;
    QSqlQuery first(m_db);
    if (first.exec("SELECT MIN(sale_date) FROM sales;") && first.next() && !first.value(0).isNull()) {
        const QDate firstSale = QDate::fromString(first.value(0).toString(), "yyyy-MM-dd");
        if (firstSale.isValid()) {
            const int sinceFirst = static_cast<int>(firstSale.daysTo(QDate::currentDate())) + 1;
            effectiveDays = std::min(lookbackDays, std::max(1, sinceFirst));
        }
    }
    const QString since = QDate::currentDate().addDays(-(effectiveDays - 1)).toString("yyyy-MM-dd");

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT p.*, c.name AS category_name,
               COALESCE((SELECT SUM(si.quantity)
                         FROM sale_items si
                         JOIN sales s ON s.sale_id = si.sale_id
                         WHERE si.product_id = p.product_id AND s.sale_date >= :since), 0) AS sold,
               (SELECT sup.name FROM purchase_items pi
                JOIN purchases pu ON pu.purchase_id = pi.purchase_id
                JOIN suppliers sup ON sup.supplier_id = pu.supplier_id
                WHERE pi.product_id = p.product_id
                ORDER BY pu.purchase_id DESC LIMIT 1) AS last_supplier,
               (SELECT pi.unit_cost FROM purchase_items pi
                JOIN purchases pu ON pu.purchase_id = pi.purchase_id
                WHERE pi.product_id = p.product_id
                ORDER BY pu.purchase_id DESC LIMIT 1) AS last_unit_cost
        FROM products p
        LEFT JOIN categories c ON c.category_id = p.category_id;
    )");
    q.bindValue(":since", since);

    if (!q.exec()) {
        qWarning() << "getRestockSuggestions failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));

        const int stock = row.value("quantity_in_stock").toInt();
        const int reorderLevel = row.value("reorder_level").toInt();
        const int sold = row.value("sold").toInt();
        const double avgDaily = static_cast<double>(sold) / effectiveDays;
        const double daysLeft = avgDaily > 0.0 ? stock / avgDaily : -1.0;

        const bool belowReorder = stock <= reorderLevel;
        const bool runningOut = avgDaily > 0.0 && daysLeft <= coverDays;
        if (!belowReorder && !runningOut)
            continue;

        // Enough to cover `coverDays` of selling, and never less than the
        // usual "bring it back up to twice the reorder level" top-up.
        int qty = 0;
        if (avgDaily > 0.0)
            qty = static_cast<int>(std::ceil(avgDaily * coverDays)) - stock;
        if (belowReorder)
            qty = std::max(qty, reorderLevel * 2 - stock);
        qty = std::max(1, qty);

        double unitCost = row.value("last_unit_cost").toDouble();
        if (unitCost <= 0.0)
            unitCost = row.value("cost_price").toDouble();

        QString status = "Low";
        if (stock <= 0)
            status = "Out of stock";
        else if (avgDaily > 0.0 && daysLeft <= 3.0)
            status = "Critical";

        row.insert("avg_daily", avgDaily);
        row.insert("days_left", daysLeft);
        row.insert("suggested_qty", qty);
        row.insert("unit_cost_used", unitCost);
        row.insert("est_cost", unitCost * qty);
        row.insert("status", status);
        row.insert("window_days", effectiveDays);
        result.append(row);
    }

    // Most urgent first: out of stock, then fewest days left, then products
    // with no recent sales (below reorder level only) by lowest stock.
    auto urgency = [](const QVariantMap &r) {
        if (r.value("quantity_in_stock").toInt() <= 0)
            return -1.0;
        const double d = r.value("days_left").toDouble();
        return d >= 0.0 ? d : 1.0e9 + r.value("quantity_in_stock").toDouble();
    };
    std::sort(result.begin(), result.end(), [&urgency](const QVariantMap &a, const QVariantMap &b) {
        const double ua = urgency(a), ub = urgency(b);
        if (ua != ub)
            return ua < ub;
        return a.value("name").toString() < b.value("name").toString();
    });

    return result;
}

// ---------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------

bool DatabaseManager::setSetting(const QString &key, const QString &value)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO settings (setting_key, setting_value)
        VALUES (:key, :value)
        ON CONFLICT(setting_key) DO UPDATE SET setting_value = excluded.setting_value;
    )");
    q.bindValue(":key", key);
    q.bindValue(":value", value);

    if (!q.exec()) {
        qWarning() << "setSetting failed:" << q.lastError().text();
        return false;
    }
    return true;
}

QString DatabaseManager::getSetting(const QString &key, const QString &defaultValue) const
{
    QSqlQuery q(m_db);
    q.prepare("SELECT setting_value FROM settings WHERE setting_key = :key;");
    q.bindValue(":key", key);

    if (!q.exec() || !q.next())
        return defaultValue;

    return q.value("setting_value").toString();
}

// ---------------------------------------------------------------------
// Users / Authentication
// ---------------------------------------------------------------------

int DatabaseManager::addUser(const QString &username,
                             const QString &password,
                             const QString &role,
                             int employeeId)
{
    const QString passwordHash = makePasswordHash(password);

    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO users (username, password_hash, role, employee_id)
        VALUES (:username, :password_hash, :role, :employee_id)
    )");
    q.bindValue(":username", username);
    q.bindValue(":password_hash", passwordHash);
    q.bindValue(":role", role);
    q.bindValue(":employee_id", employeeId > 0 ? employeeId : QVariant(QVariant::Int));

    if (!q.exec()) {
        qWarning() << "addUser failed:" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toInt();
}

QVariantMap DatabaseManager::verifyLogin(const QString &username, const QString &password) const
{
    QVariantMap result;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT user_id, username, role, employee_id, password_hash, must_change_password
        FROM users
        WHERE username = :username AND is_active = 1;
    )");
    q.bindValue(":username", username);

    if (!q.exec() || !q.next() || !passwordMatches(q.value("password_hash").toString(), password)) {
        logAudit(0, username, "Failed login", QString());
        return result; // empty map = login failed
    }

    const int userId = q.value("user_id").toInt();

    // Quietly upgrade an old-style hash to the salted format.
    if (isLegacyHash(q.value("password_hash").toString())) {
        QSqlQuery upgrade(m_db);
        upgrade.prepare("UPDATE users SET password_hash = :hash WHERE user_id = :id;");
        upgrade.bindValue(":hash", makePasswordHash(password));
        upgrade.bindValue(":id", userId);
        upgrade.exec();
    }

    result.insert("user_id", q.value("user_id"));
    result.insert("username", q.value("username"));
    result.insert("role", q.value("role"));
    result.insert("employee_id", q.value("employee_id"));
    result.insert("must_change_password", q.value("must_change_password"));

    logAudit(userId, q.value("username").toString(), "Login", QString());
    return result;
}

bool DatabaseManager::changePassword(int userId, const QString &currentPassword, const QString &newPassword)
{
    QSqlQuery q(m_db);
    q.prepare("SELECT password_hash FROM users WHERE user_id = :id AND is_active = 1;");
    q.bindValue(":id", userId);
    if (!q.exec() || !q.next() || !passwordMatches(q.value(0).toString(), currentPassword))
        return false;

    QSqlQuery update(m_db);
    update.prepare("UPDATE users SET password_hash = :hash, must_change_password = 0 WHERE user_id = :id;");
    update.bindValue(":hash", makePasswordHash(newPassword));
    update.bindValue(":id", userId);
    if (!update.exec()) {
        qWarning() << "changePassword failed:" << update.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseManager::resetUserPassword(int userId, const QString &newPassword)
{
    QSqlQuery update(m_db);
    update.prepare("UPDATE users SET password_hash = :hash, must_change_password = 1 WHERE user_id = :id;");
    update.bindValue(":hash", makePasswordHash(newPassword));
    update.bindValue(":id", userId);
    if (!update.exec()) {
        qWarning() << "resetUserPassword failed:" << update.lastError().text();
        return false;
    }
    return update.numRowsAffected() > 0;
}

bool DatabaseManager::setUserActive(int userId, bool active)
{
    if (!active) {
        // Never lock everyone out: keep at least one active Admin.
        QSqlQuery check(m_db);
        check.prepare("SELECT role, is_active FROM users WHERE user_id = :id;");
        check.bindValue(":id", userId);
        if (check.exec() && check.next()
            && check.value("role").toString() == "Admin" && check.value("is_active").toInt() == 1) {
            QSqlQuery admins(m_db);
            if (admins.exec("SELECT COUNT(*) FROM users WHERE role = 'Admin' AND is_active = 1;")
                && admins.next() && admins.value(0).toInt() <= 1) {
                return false;
            }
        }
    }

    QSqlQuery update(m_db);
    update.prepare("UPDATE users SET is_active = :active WHERE user_id = :id;");
    update.bindValue(":active", active ? 1 : 0);
    update.bindValue(":id", userId);
    if (!update.exec()) {
        qWarning() << "setUserActive failed:" << update.lastError().text();
        return false;
    }
    return true;
}

void DatabaseManager::logAudit(int userId, const QString &username,
                               const QString &action, const QString &details) const
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO audit_log (user_id, username, action, details)
        VALUES (:user_id, :username, :action, :details)
    )");
    q.bindValue(":user_id", userId > 0 ? userId : QVariant(QVariant::Int));
    q.bindValue(":username", username);
    q.bindValue(":action", action);
    q.bindValue(":details", details);
    if (!q.exec())
        qWarning() << "logAudit failed:" << q.lastError().text();
}

QList<QVariantMap> DatabaseManager::getAuditLog(int limit) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT log_id, datetime(logged_at, 'localtime') AS logged_at,
               COALESCE(username, '') AS username, action, COALESCE(details, '') AS details
        FROM audit_log
        ORDER BY log_id DESC
        LIMIT :limit;
    )");
    q.bindValue(":limit", limit);
    if (!q.exec()) {
        qWarning() << "getAuditLog failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getAllUsers() const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);

    // Deliberately excludes password_hash — never surface hashes to the UI layer.
    if (!q.exec("SELECT user_id, username, role, employee_id, is_active FROM users ORDER BY username;")) {
        qWarning() << "getAllUsers failed:" << q.lastError().text();
        return result;
    }

    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

void DatabaseManager::ensureDefaultAdmin()
{
    QSqlQuery q(m_db);
    if (!q.exec("SELECT COUNT(*) FROM users;") || !q.next())
        return;

    if (q.value(0).toInt() == 0) {
        // First run: seed a default admin account so the app isn't locked out.
        // The Settings page's user management should be used to change this
        // password (or add a real admin account and disable this one).
        addUser("admin", "admin123", "Admin");
        QSqlQuery flag(m_db);
        flag.exec("UPDATE users SET must_change_password = 1 WHERE username = 'admin';");
        qInfo() << "DatabaseManager: no users found — seeded default account admin/admin123";
    }
}

// ---------------------------------------------------------------------
// Dashboard analytics
// ---------------------------------------------------------------------

QList<QVariantMap> DatabaseManager::getDailySalesForLastDays(int days) const
{
    QList<QVariantMap> result;
    if (days <= 0)
        return result;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT sale_date AS date, COALESCE(SUM(total_amount), 0) AS total
        FROM sales
        WHERE sale_date >= date('now', :offset)
        GROUP BY sale_date;
    )");
    q.bindValue(":offset", QString("-%1 days").arg(days - 1));

    QMap<QString, double> byDate;
    if (q.exec()) {
        while (q.next())
            byDate.insert(q.value("date").toString(), q.value("total").toDouble());
    } else {
        qWarning() << "getDailySalesForLastDays failed:" << q.lastError().text();
    }

    // Fill in every day in the range, even ones with zero sales, so the
    // chart always shows a full contiguous set of points.
    for (int i = days - 1; i >= 0; --i) {
        const QDate d = QDate::currentDate().addDays(-i);
        const QString dateStr = d.toString("yyyy-MM-dd");
        QVariantMap row;
        row.insert("date", dateStr);
        row.insert("total", byDate.value(dateStr, 0.0));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getDailySalesForMonth(int year, int month) const
{
    QList<QVariantMap> result;

    const QDate today = QDate::currentDate();
    const QDate firstOfMonth(year, month, 1);
    const QDate lastOfMonth = firstOfMonth.addMonths(1).addDays(-1);
    const QDate endDate = (year == today.year() && month == today.month()) ? today : lastOfMonth;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT sale_date AS date, COALESCE(SUM(total_amount), 0) AS total
        FROM sales
        WHERE strftime('%Y', sale_date) = :year AND strftime('%m', sale_date) = :month
        GROUP BY sale_date;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));

    QMap<QString, double> byDate;
    if (q.exec()) {
        while (q.next())
            byDate.insert(q.value("date").toString(), q.value("total").toDouble());
    } else {
        qWarning() << "getDailySalesForMonth failed:" << q.lastError().text();
    }

    for (QDate d = firstOfMonth; d <= endDate; d = d.addDays(1)) {
        const QString dateStr = d.toString("yyyy-MM-dd");
        QVariantMap row;
        row.insert("date", dateStr);
        row.insert("total", byDate.value(dateStr, 0.0));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getHourlySalesForDate(const QString &date) const
{
    QList<QVariantMap> result;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT CAST(strftime('%H', sale_time) AS INTEGER) AS hour,
               COALESCE(SUM(total_amount), 0) AS total
        FROM sales
        WHERE sale_date = :date
        GROUP BY hour;
    )");
    q.bindValue(":date", date);

    QMap<int, double> byHour;
    if (q.exec()) {
        while (q.next())
            byHour.insert(q.value("hour").toInt(), q.value("total").toDouble());
    } else {
        qWarning() << "getHourlySalesForDate failed:" << q.lastError().text();
    }

    for (int hour = 6; hour <= 21; ++hour) {
        QVariantMap row;
        row.insert("hour", hour);
        row.insert("total", byHour.value(hour, 0.0));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getMonthlySalesForYear(int year) const
{
    QList<QVariantMap> result;

    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT CAST(strftime('%m', sale_date) AS INTEGER) AS month,
               COALESCE(SUM(total_amount), 0) AS total
        FROM sales
        WHERE strftime('%Y', sale_date) = :year
        GROUP BY month;
    )");
    q.bindValue(":year", QString::number(year));

    QMap<int, double> byMonth;
    if (q.exec()) {
        while (q.next())
            byMonth.insert(q.value("month").toInt(), q.value("total").toDouble());
    } else {
        qWarning() << "getMonthlySalesForYear failed:" << q.lastError().text();
    }

    for (int month = 1; month <= 12; ++month) {
        QVariantMap row;
        row.insert("month", month);
        row.insert("total", byMonth.value(month, 0.0));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getTopSellingProducts(int year, int month, int limit) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT p.name AS name, SUM(si.quantity) AS quantity
        FROM sale_items si
        JOIN sales s ON s.sale_id = si.sale_id
        JOIN products p ON p.product_id = si.product_id
        WHERE strftime('%Y', s.sale_date) = :year AND strftime('%m', s.sale_date) = :month
        GROUP BY si.product_id
        ORDER BY quantity DESC
        LIMIT :limit;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));
    q.bindValue(":limit", limit);

    if (!q.exec()) {
        qWarning() << "getTopSellingProducts failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        row.insert("name", q.value("name"));
        row.insert("quantity", q.value("quantity"));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getSalesByCategoryForMonth(int year, int month) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COALESCE(c.name, 'Uncategorized') AS category_name,
               SUM(si.subtotal) AS total
        FROM sale_items si
        JOIN sales s ON s.sale_id = si.sale_id
        JOIN products p ON p.product_id = si.product_id
        LEFT JOIN categories c ON c.category_id = p.category_id
        WHERE strftime('%Y', s.sale_date) = :year AND strftime('%m', s.sale_date) = :month
        GROUP BY c.category_id
        ORDER BY total DESC;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));

    if (!q.exec()) {
        qWarning() << "getSalesByCategoryForMonth failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        row.insert("category_name", q.value("category_name"));
        row.insert("total", q.value("total"));
        result.append(row);
    }
    return result;
}

DatabaseManager::InventoryStatusCounts DatabaseManager::getInventoryStatusCounts() const
{
    InventoryStatusCounts counts;
    QSqlQuery q(m_db);
    const bool ok = q.exec(R"(
        SELECT
            COUNT(*) FILTER (WHERE quantity_in_stock = 0) AS out_of_stock,
            COUNT(*) FILTER (WHERE quantity_in_stock > 0 AND quantity_in_stock <= reorder_level) AS low_stock,
            COUNT(*) FILTER (WHERE quantity_in_stock > reorder_level) AS in_stock
        FROM products;
    )");
    if (!ok || !q.next()) {
        qWarning() << "getInventoryStatusCounts failed:" << q.lastError().text();
        return counts;
    }
    counts.outOfStock = q.value("out_of_stock").toInt();
    counts.lowStock = q.value("low_stock").toInt();
    counts.inStock = q.value("in_stock").toInt();
    return counts;
}

QList<QVariantMap> DatabaseManager::getRecentSales(int limit) const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT s.sale_id, s.sale_date, s.sale_time, s.total_amount, s.payment_method,
               COALESCE(c.name, 'Walk-in customer') AS customer_name,
               (SELECT COUNT(*) FROM sale_items si WHERE si.sale_id = s.sale_id) AS item_count
        FROM sales s
        LEFT JOIN customers c ON c.customer_id = s.customer_id
        ORDER BY s.sale_id DESC
        LIMIT :limit;
    )");
    q.bindValue(":limit", limit);

    if (!q.exec()) {
        qWarning() << "getRecentSales failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

QList<QVariantMap> DatabaseManager::getLowStockProductsWithSupplier() const
{
    QList<QVariantMap> result;
    QSqlQuery q(m_db);
    const bool ok = q.exec(R"(
        SELECT p.*, c.name AS category_name,
               (
                   SELECT s.name FROM purchase_items pi
                   JOIN purchases pu ON pu.purchase_id = pi.purchase_id
                   JOIN suppliers s ON s.supplier_id = pu.supplier_id
                   WHERE pi.product_id = p.product_id
                   ORDER BY pu.purchase_id DESC
                   LIMIT 1
               ) AS last_supplier
        FROM products p
        LEFT JOIN categories c ON c.category_id = p.category_id
        WHERE p.quantity_in_stock <= p.reorder_level
        ORDER BY p.quantity_in_stock ASC;
    )");

    if (!ok) {
        qWarning() << "getLowStockProductsWithSupplier failed:" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        const QSqlRecord rec = q.record();
        for (int i = 0; i < rec.count(); ++i)
            row.insert(rec.fieldName(i), q.value(i));
        result.append(row);
    }
    return result;
}

int DatabaseManager::getPresentEmployeeCount(const QString &date) const
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COUNT(DISTINCT employee_id) AS cnt
        FROM attendance
        WHERE work_date = :date AND (status = 'Present' OR status = 'Late');
    )");
    q.bindValue(":date", date);

    if (!q.exec() || !q.next()) {
        qWarning() << "getPresentEmployeeCount failed:" << q.lastError().text();
        return 0;
    }
    return q.value("cnt").toInt();
}

int DatabaseManager::getNewProductCountForMonth(int year, int month) const
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        SELECT COUNT(*) AS cnt FROM products
        WHERE strftime('%Y', created_at) = :year AND strftime('%m', created_at) = :month;
    )");
    q.bindValue(":year", QString::number(year));
    q.bindValue(":month", QString("%1").arg(month, 2, 10, QChar('0')));

    if (!q.exec() || !q.next()) {
        qWarning() << "getNewProductCountForMonth failed:" << q.lastError().text();
        return 0;
    }
    return q.value("cnt").toInt();
}