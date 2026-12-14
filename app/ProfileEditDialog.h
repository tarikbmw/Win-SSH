#pragma once

#include "Profile.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QPushButton;
class QSpinBox;

class ProfileEditDialog : public QDialog {
    Q_OBJECT

public:
    explicit ProfileEditDialog(const Profile& profile, QWidget* parent = nullptr);

    Profile profile() const;

    void accept() override;

private:
    void updateKeyFieldState();
    void browseKey();

    Profile m_original;
    QLineEdit* m_name;
    QLineEdit* m_host;
    QSpinBox* m_port;
    QLineEdit* m_user;
    QComboBox* m_auth;
    QLineEdit* m_keyPath;
    QPushButton* m_browse;
    QLineEdit* m_startFolder;
    QCheckBox* m_sudoFiles;
};
