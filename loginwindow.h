#ifndef LOGINWINDOW_H
#define LOGINWINDOW_H

#include <QDialog>
#include <QVariantMap>

class QLineEdit;
class QLabel;
class QAction;

// LoginWindow
// -----------
// Modal dialog shown before MainWindow. Collects username/password,
// checks them against DatabaseManager::verifyLogin(), and on success
// stores the logged-in user's record so MainWindow can be constructed
// with it. Shown in a loop from main.cpp so that logging out returns
// here instead of restarting the whole application.
class LoginWindow : public QDialog
{
    Q_OBJECT

public:
    explicit LoginWindow(QWidget *parent = nullptr);

    // Valid only after exec() returns QDialog::Accepted.
    QVariantMap loggedInUser() const { return m_loggedInUser; }

private slots:
    void onLoginClicked();
    void onTogglePasswordVisibility();

private:
    QLineEdit *m_usernameEdit = nullptr;
    QLineEdit *m_passwordEdit = nullptr;
    QLabel *m_errorLabel = nullptr;

    // Eye-icon action embedded in the password field, toggling between
    // masked and plain-text entry.
    QAction *m_togglePasswordAction = nullptr;
    bool m_passwordVisible = false;

    QVariantMap m_loggedInUser;
};

#endif // LOGINWINDOW_H