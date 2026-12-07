#pragma once

#include <QDialog>
#include <QPointer>

class FileOperation;
class QLabel;
class QProgressBar;
class QPushButton;

// Progress of one copy or delete: the files being worked on, the counts,
// a progress bar, the speed and the estimated time left, with Pause/Continue,
// Background and Cancel. Closes itself when the operation stops running.
// Closing it by hand (Background, Esc) leaves the operation running; it is
// still in the history, where it can be paused or cancelled.
class OperationDialog : public QDialog {
    Q_OBJECT

public:
    // Deletes itself when closed.
    OperationDialog(FileOperation* operation, QWidget* parent);

    void reject() override; // Esc or the window's close button: to the background

private:
    void updateProgress();
    void updateState();
    QString elided(const QString& path) const;

    QPointer<FileOperation> m_op;
    QLabel* m_heading;
    QLabel* m_current;
    QLabel* m_counts;
    QLabel* m_time;
    QProgressBar* m_bar;
    QPushButton* m_pause;
    QPushButton* m_background;
    QPushButton* m_cancel;
};
