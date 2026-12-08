#include "SettingsDialog.h"

#include "Language.h"
#include "ProfileStore.h"

#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

// A button that shows a colour and lets the user pick another one.
class SettingsDialog::ColorButton : public QPushButton {
public:
    explicit ColorButton(QWidget* parent = nullptr)
        : QPushButton(parent)
    {
        setIconSize(QSize(48, 16));
        connect(this, &QPushButton::clicked, this, [this] {
            const QColor chosen = QColorDialog::getColor(m_color, this, Language::text("settings.chooseColor"));
            if (chosen.isValid())
                setColor(chosen);
        });
    }

    QColor color() const { return m_color; }

    void setColor(const QColor& color)
    {
        m_color = color;
        QPixmap swatch(iconSize());
        swatch.fill(color);
        setIcon(QIcon(swatch));
        setText(color.name(QColor::HexRgb));
    }

private:
    QColor m_color;
};

SettingsDialog::SettingsDialog(QWidget* parent)
    : QDialog(parent)
    , m_profilesFolder(new QLineEdit(QDir::toNativeSeparators(AppSettings::profilesFolder())))
    , m_keysFolder(new QLineEdit(QDir::toNativeSeparators(AppSettings::keysFolder())))
    , m_language(new QComboBox)
    , m_copyThreads(new QSpinBox)
    , m_editor(new QLineEdit(AppSettings::editor()))
    , m_panelFontSize(new QSpinBox)
    , m_panelText(new ColorButton)
    , m_panelBackground(new ColorButton)
    , m_terminalFontSize(new QSpinBox)
    , m_terminalText(new ColorButton)
    , m_terminalBackground(new ColorButton)
{
    setWindowTitle(Language::text("settings.title"));
    setMinimumWidth(560);

    const auto folderRow = [this](QLineEdit* edit) {
        auto* browse = new QPushButton(Language::text("settings.browse"));
        connect(browse, &QPushButton::clicked, this, [this, edit] { browseFolder(edit); });
        auto* row = new QHBoxLayout;
        row->addWidget(edit);
        row->addWidget(browse);
        return row;
    };

    const QStringList codes = Language::availableCodes();
    for (const QString& code : codes)
        m_language->addItem(Language::nameOf(code), code);
    m_language->setCurrentIndex(std::max(0, m_language->findData(AppSettings::language())));
    auto* languageNote = new QLabel(Language::text("settings.languageNote"));
    languageNote->setEnabled(false); // shown as secondary text

    auto* general = new QGroupBox(Language::text("settings.general"));
    auto* generalForm = new QFormLayout(general);
    generalForm->addRow(Language::text("settings.profilesFolder"), folderRow(m_profilesFolder));
    generalForm->addRow(Language::text("settings.keysFolder"), folderRow(m_keysFolder));
    generalForm->addRow(Language::text("settings.language"), m_language);
    generalForm->addRow(QString(), languageNote);

    m_copyThreads->setRange(1, AppSettings::kMaxCopyThreads);
    m_copyThreads->setValue(AppSettings::copyThreads());
    auto* threadsNote = new QLabel(Language::text("settings.copyThreadsNote"));
    threadsNote->setEnabled(false); // shown as secondary text
    threadsNote->setWordWrap(true);
    generalForm->addRow(Language::text("settings.copyThreads"), m_copyThreads);
    generalForm->addRow(QString(), threadsNote);

    auto* chooseEditor = new QPushButton(Language::text("settings.browse"));
    connect(chooseEditor, &QPushButton::clicked, this, [this] {
        const QString program = QFileDialog::getOpenFileName(this, Language::text("settings.chooseEditor"));
        if (!program.isEmpty()) // quoted, as it may contain spaces
            m_editor->setText('"' + QDir::toNativeSeparators(program) + '"');
    });
    auto* editorRow = new QHBoxLayout;
    editorRow->addWidget(m_editor);
    editorRow->addWidget(chooseEditor);
    m_editor->setPlaceholderText(Language::text("settings.editorDefault"));
    auto* editorNote = new QLabel(Language::text("settings.editorNote"));
    editorNote->setEnabled(false); // shown as secondary text
    editorNote->setWordWrap(true);
    generalForm->addRow(Language::text("settings.editor"), editorRow);
    generalForm->addRow(QString(), editorNote);

    const auto appearanceGroup = [](const QString& title, QSpinBox* size, ColorButton* text, ColorButton* background) {
        size->setRange(6, 48);
        auto* group = new QGroupBox(title);
        auto* form = new QFormLayout(group);
        form->addRow(Language::text("settings.fontSize"), size);
        form->addRow(Language::text("settings.textColor"), text);
        form->addRow(Language::text("settings.backgroundColor"), background);
        return group;
    };
    auto* looks = new QHBoxLayout;
    looks->addWidget(appearanceGroup(Language::text("settings.panels"), m_panelFontSize, m_panelText, m_panelBackground));
    looks->addWidget(appearanceGroup(Language::text("settings.terminal"), m_terminalFontSize, m_terminalText,
                                     m_terminalBackground));
    showAppearance(AppSettings::appearance());

    auto* buttons = new QDialogButtonBox;
    QPushButton* ok = buttons->addButton(Language::text("settings.ok"), QDialogButtonBox::AcceptRole);
    buttons->addButton(Language::text("settings.cancel"), QDialogButtonBox::RejectRole);
    QPushButton* defaults = buttons->addButton(Language::text("settings.restoreDefaults"), QDialogButtonBox::ResetRole);
    ok->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &SettingsDialog::reject);
    // Restores the look only; folders and language are left as they are.
    connect(defaults, &QPushButton::clicked, this, [this] { showAppearance(AppSettings::defaultAppearance()); });

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(general);
    layout->addLayout(looks);
    layout->addWidget(buttons);
}

void SettingsDialog::showAppearance(const AppSettings::Appearance& a)
{
    m_panelFontSize->setValue(a.panelFontSize);
    m_panelText->setColor(a.panelText);
    m_panelBackground->setColor(a.panelBackground);
    m_terminalFontSize->setValue(a.terminalFontSize);
    m_terminalText->setColor(a.terminalText);
    m_terminalBackground->setColor(a.terminalBackground);
}

AppSettings::Appearance SettingsDialog::chosenAppearance() const
{
    AppSettings::Appearance a;
    a.panelFontSize = m_panelFontSize->value();
    a.panelText = m_panelText->color();
    a.panelBackground = m_panelBackground->color();
    a.terminalFontSize = m_terminalFontSize->value();
    a.terminalText = m_terminalText->color();
    a.terminalBackground = m_terminalBackground->color();
    return a;
}

void SettingsDialog::browseFolder(QLineEdit* edit)
{
    const QString folder = QFileDialog::getExistingDirectory(this, Language::text("settings.chooseFolder"),
                                                             QDir::fromNativeSeparators(edit->text()));
    if (!folder.isEmpty())
        edit->setText(QDir::toNativeSeparators(folder));
}

void SettingsDialog::accept()
{
    const QString profilesFolder = QDir::cleanPath(QDir::fromNativeSeparators(m_profilesFolder->text().trimmed()));
    const QString keysFolder = QDir::cleanPath(QDir::fromNativeSeparators(m_keysFolder->text().trimmed()));
    if (m_profilesFolder->text().trimmed().isEmpty() || !QDir().mkpath(profilesFolder)) {
        QMessageBox::warning(this, windowTitle(),
                             Language::text("settings.folderError").arg(QDir::toNativeSeparators(profilesFolder)));
        return;
    }

    // Profiles follow to a new folder, unless that folder already has its own.
    const QString oldFile = ProfileStore::filePath();
    AppSettings::setProfilesFolder(profilesFolder);
    const QString newFile = ProfileStore::filePath();
    if (newFile != oldFile && QFile::exists(oldFile) && !QFile::exists(newFile))
        QFile::copy(oldFile, newFile);

    if (!m_keysFolder->text().trimmed().isEmpty())
        AppSettings::setKeysFolder(keysFolder);
    AppSettings::setLanguage(m_language->currentData().toString());
    AppSettings::setCopyThreads(m_copyThreads->value());
    AppSettings::setEditor(m_editor->text());
    AppSettings::setAppearance(chosenAppearance());
    QDialog::accept();
}
