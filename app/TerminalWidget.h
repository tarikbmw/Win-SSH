#pragma once

#include <QAbstractScrollArea>
#include <QColor>
#include <QFont>

#include <vterm.h>

#include <deque>
#include <vector>

// Terminal emulator: shows what a remote shell sends and turns key presses
// and mouse actions into the bytes the shell expects. Typing happens directly
// on the screen, and full-screen programs (mc, nano, vim, htop) work in it.
// The emulation itself is done by libvterm; this class draws the screen,
// keeps the scrollback and handles input.
//
// It does no I/O. The owner passes received bytes to feed() and sends the
// bytes from input() to the server.
class TerminalWidget : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit TerminalWidget(QWidget* parent = nullptr);
    ~TerminalWidget() override;

    int columns() const { return m_columns; }
    int rows() const { return m_rows; }

    // Processes bytes received from the server.
    void feed(const QByteArray& data);
    // Prints a local message (not from the server). '\n' starts a new line.
    void showMessage(const QString& text);
    // Clears screen and scrollback and returns to the initial state.
    void reset();
    // Leaves full-screen and mouse modes, e.g. after the connection was lost
    // while a full-screen program was running.
    void leaveFullScreenModes();

    // Font size in points, and the default text and background colours.
    void setAppearance(int fontSize, const QColor& text, const QColor& background);

    bool hasSelection() const { return m_hasSelection; }
    QString selectedText() const;
    void copySelection();
    void paste();

signals:
    // Bytes to send to the server.
    void input(const QByteArray& data);
    // The terminal now has this many columns and rows.
    void sizeChanged(int columns, int rows);
    // Left mouse button pressed inside the terminal.
    void clicked();

protected:
    bool event(QEvent* event) override;
    bool focusNextPrevChild(bool next) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    void keyPressEvent(QKeyEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    using Line = std::vector<VTermScreenCell>;
    struct CellPos {
        int line = 0; // counted from the first scrollback line
        int column = 0;
        bool operator<(const CellPos& other) const
        {
            return line != other.line ? line < other.line : column < other.column;
        }
        bool operator==(const CellPos&) const = default;
    };

    // libvterm callbacks
    static int onDamage(VTermRect rect, void* user);
    static int onMoveCursor(VTermPos pos, VTermPos oldPos, int visible, void* user);
    static int onSetTermProp(VTermProp prop, VTermValue* value, void* user);
    static int onPushLine(int columns, const VTermScreenCell* cells, void* user);
    static int onPopLine(int columns, VTermScreenCell* cells, void* user);
    static int onClearScrollback(void* user);
    static void onOutput(const char* bytes, size_t length, void* user);

    void write(const QByteArray& data);
    void updateSize();
    void updateScrollBar();
    int scrollbackSize() const { return static_cast<int>(m_scrollback.size()); }
    int firstVisibleLine() const;
    bool isAtBottom() const;
    void scrollToBottom();

    void cellAt(int line, int column, VTermScreenCell* cell) const;
    QString lineText(int line, int fromColumn, int toColumn) const;
    QString textBeforeCursor() const;
    QColor toColor(VTermColor color) const;
    void updateRows(int firstRow, int lastRow);

    CellPos cellPosAt(const QPoint& point) const;
    bool isSelected(int line, int column) const;
    void clearSelection();
    bool mouseGoesToProgram(Qt::KeyboardModifiers modifiers) const;
    void sendMouse(const QPoint& point, int button, bool pressed, Qt::KeyboardModifiers modifiers);

    bool passwordPromptShown() const;
    void eraseMask();
    void sendText(const QString& text, bool withAlt);

    VTerm* m_vterm = nullptr;
    VTermScreen* m_screen = nullptr;
    int m_columns = 80;
    int m_rows = 24;

    QFont m_fonts[4]; // normal, bold, italic, bold italic
    int m_cellWidth = 8;
    int m_cellHeight = 16;
    int m_ascent = 12;
    QColor m_background{0, 0, 0};
    QColor m_foreground{0xd0, 0xd0, 0xd0};
    VTermScreenCell m_blank{};

    std::deque<Line> m_scrollback;
    VTermPos m_cursor{0, 0};
    bool m_cursorVisible = true;
    bool m_alternateScreen = false; // a full-screen program is running
    int m_mouseMode = VTERM_PROP_MOUSE_NONE;

    bool m_hasSelection = false;
    bool m_selecting = false;
    CellPos m_selectionStart;
    CellPos m_selectionEnd;

    // Number of placeholder characters shown for a password being typed.
    int m_maskLength = 0;
};
