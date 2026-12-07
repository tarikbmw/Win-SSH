#include "ProfileManagerDialog.h"

#include "Language.h"
#include "ProfileEditDialog.h"
#include "ProfileStore.h"

#include <QHBoxLayout>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QUuid>
#include <QVBoxLayout>

ProfileManagerDialog::ProfileManagerDialog(QWidget* parent)
    : QDialog(parent)
    , m_profiles(ProfileStore::load())
    , m_list(new QListWidget)
    , m_connect(new QPushButton(Language::text("profiles.connect")))
    , m_edit(new QPushButton(Language::text("profiles.edit")))
    , m_delete(new QPushButton(Language::text("profiles.delete")))
{
    setWindowTitle(Language::text("profiles.title"));
    resize(520, 360);

    auto* add = new QPushButton(Language::text("profiles.new"));
    auto* close = new QPushButton(Language::text("profiles.close"));
    m_connect->setDefault(true);

    auto* buttons = new QVBoxLayout;
    buttons->addWidget(m_connect);
    buttons->addSpacing(12);
    buttons->addWidget(add);
    buttons->addWidget(m_edit);
    buttons->addWidget(m_delete);
    buttons->addStretch();
    buttons->addWidget(close);

    auto* layout = new QHBoxLayout(this);
    layout->addWidget(m_list, 1);
    layout->addLayout(buttons);

    connect(add, &QPushButton::clicked, this, &ProfileManagerDialog::addProfile);
    connect(m_edit, &QPushButton::clicked, this, &ProfileManagerDialog::editProfile);
    connect(m_delete, &QPushButton::clicked, this, &ProfileManagerDialog::deleteProfile);
    connect(m_connect, &QPushButton::clicked, this, &ProfileManagerDialog::connectProfile);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_list, &QListWidget::itemDoubleClicked, this, &ProfileManagerDialog::connectProfile);
    connect(m_list, &QListWidget::currentRowChanged, this, &ProfileManagerDialog::updateButtons);

    reload();
}

void ProfileManagerDialog::reload(const QString& selectId)
{
    m_list->clear();
    int select = m_profiles.isEmpty() ? -1 : 0;
    for (int i = 0; i < m_profiles.size(); ++i) {
        const Profile& p = m_profiles[i];
        QString text = p.name;
        if (p.name != p.label())
            text += QStringLiteral("  (%1)").arg(p.label());
        m_list->addItem(text);
        if (p.id == selectId)
            select = i;
    }
    m_list->setCurrentRow(select);
    updateButtons();
}

int ProfileManagerDialog::currentRow() const
{
    const int row = m_list->currentRow();
    return row >= 0 && row < m_profiles.size() ? row : -1;
}

bool ProfileManagerDialog::store()
{
    QString error;
    if (ProfileStore::save(m_profiles, &error))
        return true;
    QMessageBox::warning(this, windowTitle(),
                         Language::text("profiles.saveFailed").arg(ProfileStore::filePath(), error));
    return false;
}

void ProfileManagerDialog::addProfile()
{
    Profile fresh;
    fresh.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    ProfileEditDialog dialog(fresh, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_profiles.append(dialog.profile());
    store();
    reload(fresh.id);
}

void ProfileManagerDialog::editProfile()
{
    const int row = currentRow();
    if (row < 0)
        return;
    ProfileEditDialog dialog(m_profiles[row], this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_profiles[row] = dialog.profile();
    store();
    reload(m_profiles[row].id);
}

void ProfileManagerDialog::deleteProfile()
{
    const int row = currentRow();
    if (row < 0)
        return;
    const auto answer = QMessageBox::question(this, windowTitle(),
                                              Language::text("profiles.confirmDelete").arg(m_profiles[row].name));
    if (answer != QMessageBox::Yes)
        return;
    m_profiles.removeAt(row);
    store();
    reload();
}

void ProfileManagerDialog::connectProfile()
{
    const int row = currentRow();
    if (row < 0)
        return;
    m_toConnect = m_profiles[row];
    accept();
}

void ProfileManagerDialog::updateButtons()
{
    const bool hasSelection = currentRow() >= 0;
    m_connect->setEnabled(hasSelection);
    m_edit->setEnabled(hasSelection);
    m_delete->setEnabled(hasSelection);
}
