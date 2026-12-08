#pragma once

#include "AppSettings.h"

#include <QDialog>

class QComboBox;
class QLineEdit;
class QPushButton;
class QSpinBox;

// The settings form: folders, language, and the look of the file panels and
// the terminal. Accepting it saves everything to the configuration file.
class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(QWidget* parent = nullptr);

    void accept() override;

private:
    class ColorButton;

    void showAppearance(const AppSettings::Appearance& appearance);
    AppSettings::Appearance chosenAppearance() const;
    void browseFolder(QLineEdit* edit);

    QLineEdit* m_profilesFolder;
    QLineEdit* m_keysFolder;
    QComboBox* m_language;
    QSpinBox* m_copyThreads;
    QLineEdit* m_editor;
    QSpinBox* m_panelFontSize;
    ColorButton* m_panelText;
    ColorButton* m_panelBackground;
    QSpinBox* m_terminalFontSize;
    ColorButton* m_terminalText;
    ColorButton* m_terminalBackground;
};
