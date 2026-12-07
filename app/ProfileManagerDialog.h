#pragma once

#include "Profile.h"

#include <QDialog>
#include <QList>

#include <optional>

class QListWidget;
class QPushButton;

// Lists the saved profiles; lets the user add, edit, delete and connect.
class ProfileManagerDialog : public QDialog {
    Q_OBJECT

public:
    explicit ProfileManagerDialog(QWidget* parent = nullptr);

    // Set when the dialog was closed with "Connect".
    std::optional<Profile> profileToConnect() const { return m_toConnect; }

private:
    void reload(const QString& selectId = {});
    int currentRow() const;
    bool store();
    void addProfile();
    void editProfile();
    void deleteProfile();
    void connectProfile();
    void updateButtons();

    QList<Profile> m_profiles;
    std::optional<Profile> m_toConnect;
    QListWidget* m_list;
    QPushButton* m_connect;
    QPushButton* m_edit;
    QPushButton* m_delete;
};
