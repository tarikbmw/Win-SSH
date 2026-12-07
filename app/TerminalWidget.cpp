#include "TerminalWidget.h"

#include "Language.h"

#include <QClipboard>
#include <QContextMenuEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>

#include <algorithm>
#include <cstring>

namespace {

constexpr int kScrollbackLimit = 5000; // lines
constexpr char kMaskCharacter = '*';
constexpr uint32_t kWideCharContinuation = 0xFFFFFFFFu; // libvterm's marker for the 2nd half

// A font whose letters all have the same width, which a terminal needs.
// The system's "fixed" font is not always one (it can fall back to a
// proportional font), so known monospace families are tried first.
QFont monospaceFont()
{
    static const QStringList candidates = {
        QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"), QStringLiteral("Courier New"), // Windows
        QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Liberation Mono"), QStringLiteral("Noto Mono"), // Linux
    };
    const QStringList installed = QFontDatabase::families();
    for (const QString& family : candidates) {
        if (installed.contains(family, Qt::CaseInsensitive) && QFontDatabase::isFixedPitch(family))
            return QFont(family);
    }
    return QFontDatabase::systemFont(QFontDatabase::FixedFont);
}

// On macOS Qt reports the Command key as Control and the Control key as Meta.
// The terminal follows the Mac convention there: Control sends control
// characters, Command+C and Command+V copy and paste, and other Command
// shortcuts go to the application.
#ifdef Q_OS_MACOS
constexpr Qt::KeyboardModifier kTerminalControl = Qt::MetaModifier;
#else
constexpr Qt::KeyboardModifier kTerminalControl = Qt::ControlModifier;
#endif

VTermModifier toVTermModifier(Qt::KeyboardModifiers modifiers)
{
    int result = VTERM_MOD_NONE;
    if (modifiers & Qt::ShiftModifier)
        result |= VTERM_MOD_SHIFT;
    if (modifiers & Qt::AltModifier)
        result |= VTERM_MOD_ALT;
    if (modifiers & kTerminalControl)
        result |= VTERM_MOD_CTRL;
    return static_cast<VTermModifier>(result);
}

VTermKey toVTermKey(int key)
{
    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        return VTERM_KEY_ENTER;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        return VTERM_KEY_TAB;
    case Qt::Key_Backspace:
        return VTERM_KEY_BACKSPACE;
    case Qt::Key_Escape:
        return VTERM_KEY_ESCAPE;
    case Qt::Key_Up:
        return VTERM_KEY_UP;
    case Qt::Key_Down:
        return VTERM_KEY_DOWN;
    case Qt::Key_Left:
        return VTERM_KEY_LEFT;
    case Qt::Key_Right:
        return VTERM_KEY_RIGHT;
    case Qt::Key_Insert:
        return VTERM_KEY_INS;
    case Qt::Key_Delete:
        return VTERM_KEY_DEL;
    case Qt::Key_Home:
        return VTERM_KEY_HOME;
    case Qt::Key_End:
        return VTERM_KEY_END;
    case Qt::Key_PageUp:
        return VTERM_KEY_PAGEUP;
    case Qt::Key_PageDown:
        return VTERM_KEY_PAGEDOWN;
    default:
        if (key >= Qt::Key_F1 && key <= Qt::Key_F12)
            return static_cast<VTermKey>(VTERM_KEY_FUNCTION(key - Qt::Key_F1 + 1));
        return VTERM_KEY_NONE;
    }
}

bool isModifierKey(int key)
{
    switch (key) {
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
    case Qt::Key_Meta:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R:
    case Qt::Key_CapsLock:
    case Qt::Key_NumLock:
    case Qt::Key_ScrollLock:
        return true;
    default:
        return false;
    }
}

// The control character for Ctrl+<key>, or -1 if the combination has none.
int controlCode(const QKeyEvent* event)
{
    const int key = event->key();
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return key - Qt::Key_A + 1;
    switch (key) {
    case Qt::Key_Space:
    case Qt::Key_At:
    case Qt::Key_2:
        return 0x00;
    case Qt::Key_BracketLeft:
        return 0x1b;
    case Qt::Key_Backslash:
        return 0x1c;
    case Qt::Key_BracketRight:
        return 0x1d;
    case Qt::Key_AsciiCircum:
    case Qt::Key_6:
        return 0x1e;
    case Qt::Key_Underscore:
    case Qt::Key_Minus:
    case Qt::Key_Slash:
        return 0x1f;
    default:
        break;
    }
#ifdef Q_OS_WIN
    // With a non-Latin keyboard layout the key is not A-Z, but the virtual
    // key still is, so Ctrl+C keeps working.
    const quint32 virtualKey = event->nativeVirtualKey();
    if (virtualKey >= 'A' && virtualKey <= 'Z')
        return int(virtualKey) - 'A' + 1;
#endif
    const QString text = event->text();
    if (text.size() == 1 && text[0].unicode() < 0x20)
        return text[0].unicode();
    return -1;
}

} // namespace

TerminalWidget::TerminalWidget(QWidget* parent)
    : QAbstractScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    verticalScrollBar()->setSingleStep(3);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled, true);
    viewport()->setCursor(Qt::IBeamCursor);
    viewport()->setMouseTracking(true);

    m_vterm = vterm_new(m_rows, m_columns);
    vterm_set_utf8(m_vterm, 1);
    vterm_output_set_callback(m_vterm, &TerminalWidget::onOutput, this);

    m_screen = vterm_obtain_screen(m_vterm);
    static const VTermScreenCallbacks callbacks = {
        &TerminalWidget::onDamage,
        nullptr, // moverect: libvterm then reports the moved area as damage
        &TerminalWidget::onMoveCursor,
        &TerminalWidget::onSetTermProp,
        nullptr, // bell
        nullptr, // resize
        &TerminalWidget::onPushLine,
        &TerminalWidget::onPopLine,
        &TerminalWidget::onClearScrollback,
    };
    vterm_screen_set_callbacks(m_screen, &callbacks, this);
    vterm_screen_enable_altscreen(m_screen, 1);
    vterm_screen_set_damage_merge(m_screen, VTERM_DAMAGE_SCROLL);
    vterm_state_set_bold_highbright(vterm_obtain_state(m_vterm), 1);
    vterm_screen_reset(m_screen, 1);

    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    setAppearance(font.pointSize() > 0 ? font.pointSize() : 10, m_foreground, m_background);
    updateScrollBar();
}

void TerminalWidget::setAppearance(int fontSize, const QColor& text, const QColor& background)
{
    QFont font = monospaceFont();
    font.setStyleHint(QFont::Monospace);
    font.setFixedPitch(true);
    font.setPointSize(fontSize);
    for (int i = 0; i < 4; ++i) {
        m_fonts[i] = font;
        m_fonts[i].setBold(i & 1);
        m_fonts[i].setItalic(i & 2);
    }
    const QFontMetrics metrics(font);
    m_cellWidth = std::max(1, metrics.horizontalAdvance(QLatin1Char('M')));
    m_cellHeight = std::max(1, metrics.height());
    m_ascent = metrics.ascent();

    m_foreground = text;
    m_background = background;
    VTermColor foreground;
    VTermColor backgroundColor;
    vterm_color_rgb(&foreground, uint8_t(text.red()), uint8_t(text.green()), uint8_t(text.blue()));
    vterm_color_rgb(&backgroundColor, uint8_t(background.red()), uint8_t(background.green()), uint8_t(background.blue()));
    vterm_screen_set_default_colors(m_screen, &foreground, &backgroundColor);

    std::memset(&m_blank, 0, sizeof(m_blank));
    m_blank.width = 1;
    vterm_state_get_default_colors(vterm_obtain_state(m_vterm), &m_blank.fg, &m_blank.bg);
    m_blank.fg.type |= VTERM_COLOR_DEFAULT_FG;
    m_blank.bg.type |= VTERM_COLOR_DEFAULT_BG;

    updateSize(); // the cell size may have changed
    viewport()->update();
}

TerminalWidget::~TerminalWidget()
{
    vterm_free(m_vterm);
}

// ---- data in ---------------------------------------------------------------

void TerminalWidget::feed(const QByteArray& data)
{
    eraseMask(); // the server answered, so the password line has moved on
    write(data);
}

void TerminalWidget::showMessage(const QString& text)
{
    eraseMask();
    QString lines = text;
    lines.replace(QLatin1Char('\n'), QLatin1String("\r\n"));
    write(lines.toUtf8());
}

void TerminalWidget::reset()
{
    m_maskLength = 0;
    clearSelection();
    vterm_screen_reset(m_screen, 1);
    m_scrollback.clear();
    vterm_screen_flush_damage(m_screen);
    updateScrollBar();
    viewport()->update();
}

void TerminalWidget::leaveFullScreenModes()
{
    // Normal screen, mouse reporting off, bracketed paste off, cursor shown, default colours.
    write(QByteArrayLiteral("\x1b[?1049l\x1b[?1000l\x1b[?1002l\x1b[?1003l\x1b[?1006l\x1b[?2004l\x1b[?25h\x1b[0m"));
}

void TerminalWidget::write(const QByteArray& data)
{
    const bool wasAtBottom = isAtBottom();
    const bool wasAlternate = m_alternateScreen;
    const int linesBefore = scrollbackSize();

    vterm_input_write(m_vterm, data.constData(), size_t(data.size()));
    vterm_screen_flush_damage(m_screen);

    updateScrollBar();
    if (wasAtBottom || wasAlternate != m_alternateScreen)
        scrollToBottom();
    if (!wasAtBottom || linesBefore != scrollbackSize() || wasAlternate != m_alternateScreen)
        viewport()->update();
}

// ---- libvterm callbacks ----------------------------------------------------

int TerminalWidget::onDamage(VTermRect rect, void* user)
{
    static_cast<TerminalWidget*>(user)->updateRows(rect.start_row, rect.end_row - 1);
    return 1;
}

int TerminalWidget::onMoveCursor(VTermPos pos, VTermPos oldPos, int, void* user)
{
    auto* self = static_cast<TerminalWidget*>(user);
    self->m_cursor = pos;
    self->updateRows(oldPos.row, oldPos.row);
    self->updateRows(pos.row, pos.row);
    return 1;
}

int TerminalWidget::onSetTermProp(VTermProp prop, VTermValue* value, void* user)
{
    auto* self = static_cast<TerminalWidget*>(user);
    switch (prop) {
    case VTERM_PROP_CURSORVISIBLE:
        self->m_cursorVisible = value->boolean;
        self->updateRows(self->m_cursor.row, self->m_cursor.row);
        break;
    case VTERM_PROP_ALTSCREEN:
        self->m_alternateScreen = value->boolean;
        break;
    case VTERM_PROP_MOUSE:
        self->m_mouseMode = value->number;
        break;
    default:
        break;
    }
    return 1;
}

int TerminalWidget::onPushLine(int columns, const VTermScreenCell* cells, void* user)
{
    auto* self = static_cast<TerminalWidget*>(user);
    int used = columns;
    while (used > 0 && cells[used - 1].chars[0] == 0)
        --used; // trailing empty cells are not stored
    self->m_scrollback.emplace_back(cells, cells + used);
    if (self->scrollbackSize() > kScrollbackLimit) {
        self->m_scrollback.pop_front();
        self->m_hasSelection = false; // its line numbers no longer match
    }
    return 1;
}

int TerminalWidget::onPopLine(int columns, VTermScreenCell* cells, void* user)
{
    auto* self = static_cast<TerminalWidget*>(user);
    if (self->m_scrollback.empty())
        return 0;
    const Line& line = self->m_scrollback.back();
    for (int i = 0; i < columns; ++i)
        cells[i] = i < int(line.size()) ? line[size_t(i)] : self->m_blank;
    self->m_scrollback.pop_back();
    return 1;
}

int TerminalWidget::onClearScrollback(void* user)
{
    static_cast<TerminalWidget*>(user)->m_scrollback.clear();
    return 1;
}

void TerminalWidget::onOutput(const char* bytes, size_t length, void* user)
{
    emit static_cast<TerminalWidget*>(user)->input(QByteArray(bytes, qsizetype(length)));
}

// ---- geometry and scrolling ------------------------------------------------

void TerminalWidget::updateSize()
{
    const int columns = std::max(2, viewport()->width() / m_cellWidth);
    const int rows = std::max(1, viewport()->height() / m_cellHeight);
    if (columns == m_columns && rows == m_rows)
        return;
    m_columns = columns;
    m_rows = rows;
    clearSelection();
    vterm_set_size(m_vterm, rows, columns);
    vterm_screen_flush_damage(m_screen);
    updateScrollBar();
    scrollToBottom();
    viewport()->update();
    emit sizeChanged(columns, rows);
}

void TerminalWidget::updateScrollBar()
{
    // A full-screen program has no scrollback of its own.
    verticalScrollBar()->setRange(0, m_alternateScreen ? 0 : scrollbackSize());
    verticalScrollBar()->setPageStep(m_rows);
}

int TerminalWidget::firstVisibleLine() const
{
    return m_alternateScreen ? scrollbackSize() : verticalScrollBar()->value();
}

bool TerminalWidget::isAtBottom() const
{
    return verticalScrollBar()->value() == verticalScrollBar()->maximum();
}

void TerminalWidget::scrollToBottom()
{
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
}

void TerminalWidget::resizeEvent(QResizeEvent* event)
{
    QAbstractScrollArea::resizeEvent(event);
    updateSize();
}

void TerminalWidget::scrollContentsBy(int, int)
{
    viewport()->update();
}

void TerminalWidget::updateRows(int firstRow, int lastRow)
{
    if (!isAtBottom()) {
        viewport()->update();
        return;
    }
    viewport()->update(0, firstRow * m_cellHeight, viewport()->width(), (lastRow - firstRow + 1) * m_cellHeight);
}

// ---- screen content --------------------------------------------------------

void TerminalWidget::cellAt(int line, int column, VTermScreenCell* cell) const
{
    if (line < scrollbackSize()) {
        const Line& stored = m_scrollback[size_t(line)];
        *cell = column < int(stored.size()) ? stored[size_t(column)] : m_blank;
        return;
    }
    const VTermPos pos{line - scrollbackSize(), column};
    if (pos.row >= m_rows || column >= m_columns || !vterm_screen_get_cell(m_screen, pos, cell))
        *cell = m_blank;
}

QString TerminalWidget::lineText(int line, int fromColumn, int toColumn) const
{
    QString text;
    VTermScreenCell cell;
    for (int column = fromColumn; column < toColumn; ++column) {
        cellAt(line, column, &cell);
        if (cell.chars[0] == kWideCharContinuation)
            continue;
        if (cell.chars[0] == 0) {
            text += QLatin1Char(' ');
            continue;
        }
        for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i]; ++i)
            text += QString::fromUcs4(reinterpret_cast<const char32_t*>(&cell.chars[i]), 1);
    }
    return text;
}

QString TerminalWidget::textBeforeCursor() const
{
    return lineText(scrollbackSize() + m_cursor.row, 0, m_cursor.col);
}

QColor TerminalWidget::toColor(VTermColor color) const
{
    if (VTERM_COLOR_IS_DEFAULT_FG(&color))
        return m_foreground;
    if (VTERM_COLOR_IS_DEFAULT_BG(&color))
        return m_background;
    vterm_screen_convert_color_to_rgb(m_screen, &color);
    return QColor(color.rgb.red, color.rgb.green, color.rgb.blue);
}

void TerminalWidget::paintEvent(QPaintEvent* event)
{
    QPainter painter(viewport());
    painter.fillRect(event->rect(), m_background);

    const int firstLine = firstVisibleLine();
    const int firstRow = std::max(0, event->rect().top() / m_cellHeight);
    const int lastRow = std::min(m_rows - 1, event->rect().bottom() / m_cellHeight);
    const int cursorLine = scrollbackSize() + m_cursor.row;
    const QColor selectionBackground(0x3a, 0x6e, 0xa5);

    int currentFont = -1;
    VTermScreenCell cell;
    for (int row = firstRow; row <= lastRow; ++row) {
        const int line = firstLine + row;
        for (int column = 0; column < m_columns;) {
            cellAt(line, column, &cell);
            if (cell.chars[0] == kWideCharContinuation) {
                ++column;
                continue;
            }
            const int width = std::max(1, int(cell.width));
            const QRect rect(column * m_cellWidth, row * m_cellHeight, width * m_cellWidth, m_cellHeight);

            QColor foreground = toColor(cell.fg);
            QColor background = toColor(cell.bg);
            if (cell.attrs.reverse)
                std::swap(foreground, background);
            if (isSelected(line, column)) {
                foreground = Qt::white;
                background = selectionBackground;
            }
            const bool isCursor = m_cursorVisible && line == cursorLine && column == m_cursor.col;
            if (isCursor && hasFocus())
                std::swap(foreground, background);

            if (background != m_background)
                painter.fillRect(rect, background);

            if (cell.chars[0] != 0 && cell.chars[0] != ' ' && !cell.attrs.conceal) {
                const int font = (cell.attrs.bold ? 1 : 0) | (cell.attrs.italic ? 2 : 0);
                if (font != currentFont) {
                    painter.setFont(m_fonts[font]);
                    currentFont = font;
                }
                int count = 0;
                while (count < VTERM_MAX_CHARS_PER_CELL && cell.chars[count])
                    ++count;
                painter.setPen(foreground);
                painter.drawText(rect.left(), rect.top() + m_ascent,
                                 QString::fromUcs4(reinterpret_cast<const char32_t*>(cell.chars), count));
            }
            if (cell.attrs.underline) {
                painter.setPen(foreground);
                painter.drawLine(rect.left(), rect.top() + m_ascent + 1, rect.right(), rect.top() + m_ascent + 1);
            }
            if (isCursor && !hasFocus()) { // hollow cursor while another widget has the keyboard
                painter.setPen(m_foreground);
                painter.drawRect(rect.adjusted(0, 0, -1, -1));
            }
            column += width;
        }
    }
}

// ---- keyboard --------------------------------------------------------------

bool TerminalWidget::event(QEvent* event)
{
    // Every key belongs to the remote program while the terminal has the
    // keyboard, including those that are shortcuts elsewhere (Ctrl+T, F10...).
    // Exceptions, left to the application: F11 and Ctrl+Shift combinations.
    if (event->type() == QEvent::ShortcutOverride) {
        const auto* key = static_cast<QKeyEvent*>(event);
#ifdef Q_OS_MACOS
        const bool forApplication = key->key() == Qt::Key_F11
            || ((key->modifiers() & Qt::ControlModifier) && key->key() != Qt::Key_C && key->key() != Qt::Key_V);
#else
        const bool forApplication = key->key() == Qt::Key_F11
            || ((key->modifiers() & Qt::ControlModifier) && (key->modifiers() & Qt::ShiftModifier));
#endif
        if (!forApplication) {
            event->accept();
            return true;
        }
    }
    return QAbstractScrollArea::event(event);
}

bool TerminalWidget::focusNextPrevChild(bool)
{
    return false; // Tab is a key for the shell, not for moving the focus
}

bool TerminalWidget::passwordPromptShown() const
{
    // The server only stops echoing; it does not say that a password is
    // expected. So the prompt is recognised by its text: the line up to the
    // cursor mentions a password and ends with a colon (sudo, su, ssh, passwd).
    static const QRegularExpression prompt(
        QStringLiteral("(password|passphrase|пароль)[^:]*:\\s*$"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return !m_alternateScreen && prompt.match(textBeforeCursor()).hasMatch();
}

void TerminalWidget::eraseMask()
{
    if (m_maskLength == 0)
        return;
    QByteArray erase;
    for (int i = 0; i < m_maskLength; ++i)
        erase += "\b \b";
    m_maskLength = 0;
    write(erase);
}

void TerminalWidget::sendText(const QString& text, bool withAlt)
{
    const VTermModifier modifier = withAlt ? VTERM_MOD_ALT : VTERM_MOD_NONE;
    const QList<uint> characters = text.toUcs4();
    for (const uint character : characters)
        vterm_keyboard_unichar(m_vterm, character, modifier);
}

void TerminalWidget::keyPressEvent(QKeyEvent* event)
{
    const int key = event->key();
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    const bool control = modifiers & kTerminalControl;
    const bool shift = modifiers & Qt::ShiftModifier;
    const bool alt = modifiers & Qt::AltModifier;

    if (isModifierKey(key))
        return;

#ifdef Q_OS_MACOS
    if (modifiers & Qt::ControlModifier) { // the Command key
        if (key == Qt::Key_C)
            copySelection();
        else if (key == Qt::Key_V)
            paste();
        return; // other Command shortcuts are not for the shell
    }
#endif

    // Keys handled by the terminal itself.
    if (control && shift && key == Qt::Key_C) {
        copySelection();
        return;
    }
    if ((control && shift && key == Qt::Key_V) || (shift && !control && key == Qt::Key_Insert)) {
        paste();
        return;
    }
    if (shift && !m_alternateScreen && (key == Qt::Key_PageUp || key == Qt::Key_PageDown)) {
        verticalScrollBar()->triggerAction(key == Qt::Key_PageUp ? QAbstractSlider::SliderPageStepSub
                                                                 : QAbstractSlider::SliderPageStepAdd);
        return;
    }

    clearSelection();
    scrollToBottom();

    // While a password is typed the server shows nothing; a placeholder per
    // character is shown locally instead.
    const bool masking = m_maskLength > 0 || passwordPromptShown();

    const VTermKey special = toVTermKey(key);
    if (special != VTERM_KEY_NONE) {
        int modifier = toVTermModifier(modifiers);
        if (key == Qt::Key_Backtab)
            modifier = VTERM_MOD_SHIFT;
        else if (key == Qt::Key_Tab)
            modifier &= VTERM_MOD_ALT | VTERM_MOD_SHIFT;
        else if (special == VTERM_KEY_ENTER || special == VTERM_KEY_BACKSPACE || special == VTERM_KEY_ESCAPE)
            modifier &= VTERM_MOD_ALT;

        if (special == VTERM_KEY_BACKSPACE && m_maskLength > 0) {
            --m_maskLength;
            write(QByteArrayLiteral("\b \b"));
        }
        vterm_keyboard_key(m_vterm, special, static_cast<VTermModifier>(modifier));
        return;
    }

    if (control) {
        const int code = controlCode(event);
        if (code < 0)
            return;
        if (code == 0x15) // Ctrl+U clears the typed line, so the placeholders go too
            eraseMask();
        QByteArray bytes;
        if (alt)
            bytes += '\x1b';
        bytes += char(code);
        emit input(bytes);
        return;
    }

    const QString text = event->text();
    if (text.isEmpty())
        return;
    if (masking) {
        const int count = int(text.toUcs4().size());
        m_maskLength += count;
        write(QByteArray(count, kMaskCharacter));
    }
    sendText(text, alt);
}

void TerminalWidget::inputMethodEvent(QInputMethodEvent* event)
{
    if (!event->commitString().isEmpty()) {
        scrollToBottom();
        sendText(event->commitString(), false);
    }
    event->accept();
}

// ---- mouse, selection, clipboard -------------------------------------------

TerminalWidget::CellPos TerminalWidget::cellPosAt(const QPoint& point) const
{
    CellPos pos;
    pos.line = firstVisibleLine() + std::clamp(point.y() / m_cellHeight, 0, m_rows - 1);
    pos.column = std::clamp(point.x() / m_cellWidth, 0, m_columns - 1);
    return pos;
}

bool TerminalWidget::isSelected(int line, int column) const
{
    if (!m_hasSelection)
        return false;
    const CellPos& first = std::min(m_selectionStart, m_selectionEnd);
    const CellPos& last = std::max(m_selectionStart, m_selectionEnd);
    const CellPos pos{line, column};
    return !(pos < first) && !(last < pos);
}

void TerminalWidget::clearSelection()
{
    if (m_hasSelection) {
        m_hasSelection = false;
        viewport()->update();
    }
    m_selecting = false;
}

QString TerminalWidget::selectedText() const
{
    if (!m_hasSelection)
        return {};
    const CellPos& first = std::min(m_selectionStart, m_selectionEnd);
    const CellPos& last = std::max(m_selectionStart, m_selectionEnd);

    QStringList lines;
    for (int line = first.line; line <= last.line; ++line) {
        const int from = line == first.line ? first.column : 0;
        const int to = line == last.line ? last.column + 1 : m_columns;
        QString text = lineText(line, from, to);
        while (text.endsWith(QLatin1Char(' ')))
            text.chop(1);
        lines << text;
    }
    return lines.join(QLatin1Char('\n'));
}

void TerminalWidget::copySelection()
{
    if (m_hasSelection)
        QGuiApplication::clipboard()->setText(selectedText());
}

void TerminalWidget::paste()
{
    QString text = QGuiApplication::clipboard()->text();
    if (text.isEmpty())
        return;
    text.replace(QLatin1String("\r\n"), QLatin1String("\r"));
    text.replace(QLatin1Char('\n'), QLatin1Char('\r'));
    scrollToBottom();
    // start/end add the "bracketed paste" markers if the remote program asked for them.
    vterm_keyboard_start_paste(m_vterm);
    emit input(text.toUtf8());
    vterm_keyboard_end_paste(m_vterm);
}

// A full-screen program that asked for mouse reports gets the mouse.
// Holding Shift keeps it for selecting text.
bool TerminalWidget::mouseGoesToProgram(Qt::KeyboardModifiers modifiers) const
{
    return m_mouseMode != VTERM_PROP_MOUSE_NONE && !(modifiers & Qt::ShiftModifier);
}

void TerminalWidget::sendMouse(const QPoint& point, int button, bool pressed, Qt::KeyboardModifiers modifiers)
{
    const VTermModifier modifier = toVTermModifier(modifiers & ~Qt::ShiftModifier);
    const int row = std::clamp(point.y() / m_cellHeight, 0, m_rows - 1);
    const int column = std::clamp(point.x() / m_cellWidth, 0, m_columns - 1);
    vterm_mouse_move(m_vterm, row, column, modifier);
    if (button > 0)
        vterm_mouse_button(m_vterm, button, pressed, modifier);
}

namespace {

int mouseButtonNumber(Qt::MouseButton button)
{
    switch (button) {
    case Qt::LeftButton:
        return 1;
    case Qt::MiddleButton:
        return 2;
    case Qt::RightButton:
        return 3;
    default:
        return 0;
    }
}

} // namespace

void TerminalWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton)
        emit clicked();

    if (mouseGoesToProgram(event->modifiers())) {
        sendMouse(event->pos(), mouseButtonNumber(event->button()), true, event->modifiers());
        return;
    }
    if (event->button() == Qt::LeftButton) {
        clearSelection();
        m_selecting = true;
        m_selectionStart = m_selectionEnd = cellPosAt(event->pos());
    } else if (event->button() == Qt::MiddleButton) {
        paste();
    }
}

void TerminalWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (mouseGoesToProgram(event->modifiers())) {
        if (event->buttons() != Qt::NoButton || m_mouseMode == VTERM_PROP_MOUSE_MOVE)
            sendMouse(event->pos(), 0, false, event->modifiers());
        return;
    }
    if (m_selecting) {
        m_selectionEnd = cellPosAt(event->pos());
        m_hasSelection = !(m_selectionEnd == m_selectionStart);
        viewport()->update();
    }
}

void TerminalWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (mouseGoesToProgram(event->modifiers())) {
        sendMouse(event->pos(), mouseButtonNumber(event->button()), false, event->modifiers());
        return;
    }
    m_selecting = false;
}

void TerminalWidget::wheelEvent(QWheelEvent* event)
{
    const int delta = event->angleDelta().y();
    if (delta == 0)
        return;
    const bool up = delta > 0;

    if (mouseGoesToProgram(event->modifiers())) {
        sendMouse(event->position().toPoint(), up ? 4 : 5, true, event->modifiers());
    } else if (m_alternateScreen) {
        // Programs without mouse support (nano, less) scroll with the arrow keys.
        for (int i = 0; i < 3; ++i)
            vterm_keyboard_key(m_vterm, up ? VTERM_KEY_UP : VTERM_KEY_DOWN, VTERM_MOD_NONE);
    } else {
        QAbstractScrollArea::wheelEvent(event); // scrollback
        return;
    }
    event->accept();
}

void TerminalWidget::contextMenuEvent(QContextMenuEvent* event)
{
    if (mouseGoesToProgram(event->modifiers()))
        return; // the right click already went to the program
    QMenu menu(this);
    QAction* copy = menu.addAction(Language::text("console.copy") + QStringLiteral("\tCtrl+Shift+C"), this,
                                   &TerminalWidget::copySelection);
    copy->setEnabled(m_hasSelection);
    QAction* pasteAction = menu.addAction(Language::text("console.paste") + QStringLiteral("\tCtrl+Shift+V"), this,
                                          &TerminalWidget::paste);
    pasteAction->setEnabled(!QGuiApplication::clipboard()->text().isEmpty());
    menu.exec(event->globalPos());
}

void TerminalWidget::focusInEvent(QFocusEvent* event)
{
    QAbstractScrollArea::focusInEvent(event);
    viewport()->update();
}

void TerminalWidget::focusOutEvent(QFocusEvent* event)
{
    QAbstractScrollArea::focusOutEvent(event);
    viewport()->update();
}
