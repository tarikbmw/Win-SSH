#include "ProfileEditDialog.h"

#include "AppSettings.h"
#include "Language.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>

ProfileEditDialog::ProfileEditDialog(const Profile& profile, QWidget* parent)
    : QDialog(parent)
    , m_original(profile)
    , m_name(new QLineEdit(profile.name))
    , m_host(new QLineEdit(profile.host))
    , m_port(new QSpinBox)
    , m_user(new QLineEdit(profile.user))
    , m_auth(new QComboBox)
    , m_keyPath(new QLineEdit(profile.keyPath))
    , m_browse(new QPushButton(Language::text("profile.browse")))
    , m_startFolder(new QLineEdit(profile.startFolder))
    , m_sudoFiles(new QCheckBox(Language::text("profile.sudoFiles")))
{
    setWindowTitle(profile.host.isEmpty() ? Language::text("profile.newTitle") : Language::text("profile.editTitle"));
    setMinimumWidth(460);

    m_port->setRange(1, 65535);
    m_port->setValue(profile.port);
    m_auth->addItem(Language::text("profile.auth.password"), int(Profile::Auth::Password));
    m_auth->addItem(Language::text("profile.auth.keyFile"), int(Profile::Auth::KeyFile));
    m_auth->addItem(Language::text("profile.auth.agent"), int(Profile::Auth::Agent));
    m_auth->setCurrentIndex(m_auth->findData(int(profile.auth)));
    m_name->setPlaceholderText(Language::text("profile.nameHint"));
    m_host->setPlaceholderText(Language::text("profile.hostHint"));
    m_startFolder->setPlaceholderText(Language::text("profile.startFolderHint"));
    m_sudoFiles->setChecked(profile.sudoFiles);

    auto* keyRow = new QHBoxLayout;
    keyRow->addWidget(m_keyPath);
    keyRow->addWidget(m_browse);

    auto* form = new QFormLayout;
    form->addRow(Language::text("profile.name"), m_name);
    form->addRow(Language::text("profile.host"), m_host);
    form->addRow(Language::text("profile.port"), m_port);
    form->addRow(Language::text("profile.user"), m_user);
    form->addRow(Language::text("profile.auth"), m_auth);
    form->addRow(Language::text("profile.keyFile"), keyRow);
    form->addRow(Language::text("profile.startFolder"), m_startFolder);
    form->addRow(QString(), m_sudoFiles);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &ProfileEditDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &ProfileEditDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(buttons);

    connect(m_auth, &QComboBox::currentIndexChanged, this, &ProfileEditDialog::updateKeyFieldState);
    connect(m_browse, &QPushButton::clicked, this, &ProfileEditDialog::browseKey);
    updateKeyFieldState();
}

Profile ProfileEditDialog::profile() const
{
    Profile p = m_original;
    p.host = m_host->text().trimmed();
    p.port = m_port->value();
    p.user = m_user->text().trimmed();
    p.auth = Profile::Auth(m_auth->currentData().toInt());
    p.keyPath = p.auth == Profile::Auth::KeyFile ? m_keyPath->text().trimmed() : QString();
    p.startFolder = m_startFolder->text().trimmed();
    p.sudoFiles = m_sudoFiles->isChecked();
    p.name = m_name->text().trimmed();
    if (p.name.isEmpty())
        p.name = p.label();
    return p;
}

void ProfileEditDialog::accept()
{
    const Profile p = profile();
    QString problem;
    if (p.host.isEmpty())
        problem = Language::text("profile.error.host");
    else if (p.user.isEmpty())
        problem = Language::text("profile.error.user");
    else if (p.auth == Profile::Auth::KeyFile && p.keyPath.isEmpty())
        problem = Language::text("profile.error.keyFile");

    if (!problem.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), problem);
        return;
    }
    QDialog::accept();
}

void ProfileEditDialog::updateKeyFieldState()
{
    const bool usesKey = Profile::Auth(m_auth->currentData().toInt()) == Profile::Auth::KeyFile;
    m_keyPath->setEnabled(usesKey);
    m_browse->setEnabled(usesKey);
}

void ProfileEditDialog::browseKey()
{
    const QString start = m_keyPath->text().isEmpty() ? AppSettings::keysFolder() : m_keyPath->text();
    const QString file = QFileDialog::getOpenFileName(this, Language::text("profile.chooseKeyTitle"), start);
    if (!file.isEmpty())
        m_keyPath->setText(QDir::toNativeSeparators(file));
}
