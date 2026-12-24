#include "MultiExecPage.h"

#include "TerminalWidget.h"
#include "core/SessionManager.h"
#include "core/SessionProfile.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QResizeEvent>
#include <QSet>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <QtMath>

#include <utility>

namespace {
constexpr int kProfileIdRole = Qt::UserRole;
constexpr int kHostRole = Qt::UserRole + 1;
} // namespace

MultiExecPage::MultiExecPage(SessionManager* sessions, QWidget* parent)
    : QWidget(parent)
    , m_sessions(sessions)
{
    setObjectName(QStringLiteral("multiExecPage"));
    buildUi();
    reloadProfiles();

    if (m_sessions) {
        connect(m_sessions, &SessionManager::sessionClosed, this, [this](const QString& id) {
            if (!m_terminals.contains(id)) {
                return;
            }
            dropPane(id, false, false);
        });
        connect(m_sessions, &SessionManager::sessionConnectionChanged, this,
                [this](const QString& id, bool connected) {
                    if (!m_terminals.contains(id)) {
                        return;
                    }
                    for (Pane& pane : m_panes) {
                        if (pane.sessionId != id) {
                            continue;
                        }
                        if (connected) {
                            pane.everConnected = true;
                            updateSessionStatusLabel();
                            return;
                        }
                        // Never logged in — remove the tile (auth/connect failure).
                        if (!pane.everConnected) {
                            dropPane(id, true, true);
                        }
                        return;
                    }
                });
        connect(m_sessions, &SessionManager::sessionError, this,
                [this](const QString& id, const QString&) {
                    if (!m_terminals.contains(id)) {
                        return;
                    }
                    for (const Pane& pane : m_panes) {
                        if (pane.sessionId == id && !pane.everConnected) {
                            dropPane(id, true, true);
                            return;
                        }
                    }
                });
        connect(m_sessions, &SessionManager::sessionStatusChanged, this,
                [this](const QString& id, const QString& status) {
                    for (Pane& pane : m_panes) {
                        if (pane.sessionId == id && pane.title) {
                            const auto* live = m_sessions->session(id);
                            const QString name = live ? live->profile.displayTitle()
                                                      : profileById(pane.profileId).displayTitle();
                            pane.title->setText(name + QStringLiteral(" · ") + status);
                            break;
                        }
                    }
                });
    }
}

void MultiExecPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_stack = new QStackedWidget(this);
    root->addWidget(m_stack, 1);

    // ---- Picker ----
    m_pickerPage = new QWidget(m_stack);
    auto* pickerLay = new QVBoxLayout(m_pickerPage);
    pickerLay->setContentsMargins(16, 12, 16, 10);
    pickerLay->setSpacing(10);

    auto* listsRow = new QHBoxLayout;
    listsRow->setSpacing(10);

    auto makeHostList = [this, listsRow](const QString& title) -> QListWidget* {
        auto* col = new QWidget(m_pickerPage);
        auto* colLay = new QVBoxLayout(col);
        colLay->setContentsMargins(0, 0, 0, 0);
        colLay->setSpacing(4);
        auto* label = new QLabel(title, col);
        label->setObjectName(QStringLiteral("fieldLabel"));
        auto* list = new QListWidget(col);
        list->setObjectName(QStringLiteral("broadcastList"));
        list->setSelectionMode(QAbstractItemView::ExtendedSelection);
        list->setFocusPolicy(Qt::StrongFocus);
        colLay->addWidget(label);
        colLay->addWidget(list, 1);
        listsRow->addWidget(col, 1);
        return list;
    };

    m_availableList = makeHostList(QStringLiteral("Available hosts"));

    auto* mid = new QWidget(m_pickerPage);
    mid->setFixedWidth(44);
    auto* midLay = new QVBoxLayout(mid);
    midLay->setContentsMargins(0, 0, 0, 0);
    midLay->setSpacing(8);
    midLay->addStretch(1);
    m_toTargetBtn = new QPushButton(QStringLiteral("→"), mid);
    m_toAvailableBtn = new QPushButton(QStringLiteral("←"), mid);
    for (QPushButton* btn : {m_toTargetBtn, m_toAvailableBtn}) {
        btn->setObjectName(QStringLiteral("dashButton"));
        btn->setFixedSize(36, 28);
        btn->setFocusPolicy(Qt::TabFocus);
        midLay->addWidget(btn, 0, Qt::AlignHCenter);
    }
    midLay->addStretch(1);
    listsRow->addWidget(mid);

    m_targetList = makeHostList(QStringLiteral("Broadcast targets"));
    pickerLay->addLayout(listsRow, 1);

    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(10);
    m_pickerHint = new QLabel(
        QStringLiteral("Select hosts, move them to targets, then connect to open a shared prompt."),
        m_pickerPage);
    m_pickerHint->setObjectName(QStringLiteral("dashHint"));
    m_connectBtn = new QPushButton(QStringLiteral("Connect"), m_pickerPage);
    m_connectBtn->setObjectName(QStringLiteral("dashPrimary"));
    m_connectBtn->setFocusPolicy(Qt::TabFocus);
    m_connectBtn->setEnabled(false);
    bottom->addWidget(m_pickerHint, 1);
    bottom->addWidget(m_connectBtn);
    pickerLay->addLayout(bottom);

    m_stack->addWidget(m_pickerPage);

    // ---- Live session ----
    m_sessionPage = new QWidget(m_stack);
    auto* sessionLay = new QVBoxLayout(m_sessionPage);
    sessionLay->setContentsMargins(16, 12, 16, 10);
    sessionLay->setSpacing(8);

    auto* topRow = new QHBoxLayout;
    topRow->setSpacing(10);
    m_sessionStatus = new QLabel(QStringLiteral("Broadcast"), m_sessionPage);
    m_sessionStatus->setObjectName(QStringLiteral("dashHint"));
    m_disconnectBtn = new QPushButton(QStringLiteral("Disconnect"), m_sessionPage);
    m_disconnectBtn->setObjectName(QStringLiteral("dashButton"));
    m_disconnectBtn->setFocusPolicy(Qt::TabFocus);
    topRow->addWidget(m_sessionStatus, 1);
    topRow->addWidget(m_disconnectBtn);
    sessionLay->addLayout(topRow);

    auto* promptRow = new QHBoxLayout;
    promptRow->setSpacing(8);
    auto* promptLabel = new QLabel(QStringLiteral(">>>"), m_sessionPage);
    promptLabel->setObjectName(QStringLiteral("broadcastPromptLabel"));
    m_promptEdit = new QLineEdit(m_sessionPage);
    m_promptEdit->setObjectName(QStringLiteral("broadcastPrompt"));
    m_promptEdit->setPlaceholderText(
        QStringLiteral("Type here — every keystroke goes to all connected hosts"));
    m_promptEdit->setFocusPolicy(Qt::StrongFocus);
    m_promptEdit->installEventFilter(this);
    promptRow->addWidget(promptLabel);
    promptRow->addWidget(m_promptEdit, 1);
    sessionLay->addLayout(promptRow);

    m_gridHost = new QWidget(m_sessionPage);
    m_gridHost->setObjectName(QStringLiteral("broadcastGrid"));
    m_grid = new QGridLayout(m_gridHost);
    m_grid->setContentsMargins(0, 0, 0, 0);
    m_grid->setSpacing(6);
    sessionLay->addWidget(m_gridHost, 1);

    m_stack->addWidget(m_sessionPage);

    connect(m_toTargetBtn, &QPushButton::clicked, this, &MultiExecPage::moveSelectedToTarget);
    connect(m_toAvailableBtn, &QPushButton::clicked, this, &MultiExecPage::moveSelectedToAvailable);
    connect(m_connectBtn, &QPushButton::clicked, this, &MultiExecPage::startBroadcast);
    connect(m_disconnectBtn, &QPushButton::clicked, this, &MultiExecPage::stopBroadcast);
    connect(m_availableList, &QListWidget::itemSelectionChanged, this, &MultiExecPage::updateTransferButtons);
    connect(m_targetList, &QListWidget::itemSelectionChanged, this, &MultiExecPage::updateTransferButtons);
    connect(m_availableList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) {
        moveSelectedToTarget();
    });
    connect(m_targetList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) {
        moveSelectedToAvailable();
    });

    updateTransferButtons();
}

void MultiExecPage::setProfiles(const QVector<SessionProfile>& profiles)
{
    m_profiles = profiles;
    if (!isBroadcastActive()) {
        rebuildAvailableList();
    }
}

void MultiExecPage::reloadProfiles()
{
    setProfiles(loadProfiles());
}

bool MultiExecPage::isBroadcastActive() const
{
    return m_stack && m_stack->currentWidget() == m_sessionPage && !m_panes.isEmpty();
}

TerminalWidget* MultiExecPage::terminalForSession(const QString& id) const
{
    return m_terminals.value(id, nullptr);
}

void MultiExecPage::applyAppearanceToTerminals()
{
    for (TerminalWidget* term : m_terminals) {
        if (term) {
            term->applyAppearanceFromSettings();
        }
    }
}

SessionProfile MultiExecPage::profileById(const QString& id) const
{
    for (const SessionProfile& p : m_profiles) {
        if (p.id == id) {
            return p;
        }
    }
    return {};
}

void MultiExecPage::rebuildAvailableList()
{
    const QStringList previousTargets = m_targetIds;
    m_availableList->clear();
    m_targetList->clear();
    m_targetIds.clear();

    QSet<QString> targetSet;
    for (const QString& id : previousTargets) {
        targetSet.insert(id);
    }

    for (const SessionProfile& p : m_profiles) {
        if (!p.isTerminal() || p.isSftpOnly()) {
            continue;
        }
        if (p.host.trimmed().isEmpty() && !p.isSerial()) {
            continue;
        }

        auto* item = new QListWidgetItem;
        const QString title = p.displayTitle();
        const QString detail = p.isSerial()
            ? (p.connectionTypeLabel() + QStringLiteral(" · ") + p.host)
            : (p.connectionTypeLabel() + QStringLiteral(" · ") + p.user + QLatin1Char('@') + p.host
               + QLatin1Char(':') + QString::number(p.port));
        item->setText(title + QStringLiteral("  —  ") + detail);
        item->setData(kProfileIdRole, p.id);
        item->setData(kHostRole, p.host);
        item->setToolTip(detail);

        if (targetSet.contains(p.id)) {
            m_targetList->addItem(item);
            m_targetIds.append(p.id);
        } else {
            m_availableList->addItem(item);
        }
    }

    updateTransferButtons();
    updateConnectEnabled();
}

void MultiExecPage::updateTransferButtons()
{
    m_toTargetBtn->setEnabled(m_availableList && m_availableList->selectedItems().size() > 0);
    m_toAvailableBtn->setEnabled(m_targetList && m_targetList->selectedItems().size() > 0);
}

void MultiExecPage::updateConnectEnabled()
{
    m_connectBtn->setEnabled(!m_targetIds.isEmpty());
    m_pickerHint->setText(
        m_targetIds.isEmpty()
            ? QStringLiteral("Select hosts, move them to targets, then connect to open a shared prompt.")
            : QStringLiteral("%1 host%2 ready — Connect opens tiled terminals with one shared prompt.")
                  .arg(m_targetIds.size())
                  .arg(m_targetIds.size() == 1 ? QString() : QStringLiteral("s")));
}

void MultiExecPage::moveSelectedToTarget()
{
    const QList<QListWidgetItem*> selected = m_availableList->selectedItems();
    if (selected.isEmpty()) {
        return;
    }
    for (QListWidgetItem* item : selected) {
        const QString id = item->data(kProfileIdRole).toString();
        if (id.isEmpty() || m_targetIds.contains(id)) {
            continue;
        }
        const int row = m_availableList->row(item);
        QListWidgetItem* taken = m_availableList->takeItem(row);
        m_targetList->addItem(taken);
        m_targetIds.append(id);
    }
    updateTransferButtons();
    updateConnectEnabled();
}

void MultiExecPage::moveSelectedToAvailable()
{
    const QList<QListWidgetItem*> selected = m_targetList->selectedItems();
    if (selected.isEmpty()) {
        return;
    }
    for (QListWidgetItem* item : selected) {
        const QString id = item->data(kProfileIdRole).toString();
        const int row = m_targetList->row(item);
        QListWidgetItem* taken = m_targetList->takeItem(row);
        m_availableList->addItem(taken);
        m_targetIds.removeAll(id);
    }
    updateTransferButtons();
    updateConnectEnabled();
}

void MultiExecPage::clearPanes()
{
    // Clear maps first so sessionClosed handlers ignore these ids.
    const QVector<Pane> panes = m_panes;
    m_panes.clear();
    m_terminals.clear();
    for (const Pane& pane : panes) {
        if (m_sessions && !pane.sessionId.isEmpty()) {
            m_sessions->closeSession(pane.sessionId);
        }
        if (pane.frame) {
            pane.frame->deleteLater();
        }
    }
}

void MultiExecPage::dropPane(const QString& sessionId, bool closeSession, bool removeFromTargets)
{
    if (sessionId.isEmpty() || !m_terminals.contains(sessionId)) {
        return;
    }

    QString profileId;
    for (int i = 0; i < m_panes.size(); ++i) {
        if (m_panes[i].sessionId != sessionId) {
            continue;
        }
        profileId = m_panes[i].profileId;
        if (m_panes[i].frame) {
            m_panes[i].frame->deleteLater();
        }
        m_terminals.remove(sessionId);
        m_panes.removeAt(i);
        break;
    }

    if (removeFromTargets && !profileId.isEmpty()) {
        m_targetIds.removeAll(profileId);
    }

    if (closeSession && m_sessions && m_sessions->session(sessionId)) {
        // closeSession emits sessionClosed; maps already cleared for this id.
        m_sessions->closeSession(sessionId);
    }

    if (m_panes.isEmpty()) {
        stopBroadcast();
        return;
    }

    layoutPanes();
    updateSessionStatusLabel();
}

void MultiExecPage::updateSessionStatusLabel()
{
    if (!m_sessionStatus) {
        return;
    }
    int connected = 0;
    for (const Pane& pane : m_panes) {
        if (pane.everConnected) {
            ++connected;
        }
    }
    m_sessionStatus->setText(
        QStringLiteral("%1/%2 host%3 connected · type in the prompt to broadcast")
            .arg(connected)
            .arg(m_panes.size())
            .arg(m_panes.size() == 1 ? QString() : QStringLiteral("s")));
}

int MultiExecPage::bestGridColumns(int count) const
{
    if (count <= 1) {
        return 1;
    }

    const int availW = qMax(1, m_gridHost ? m_gridHost->width() : width());
    const int availH = qMax(1, m_gridHost ? m_gridHost->height() : height());

    int bestCols = 1;
    qreal bestScore = -1.0;
    for (int cols = 1; cols <= count; ++cols) {
        const int rows = (count + cols - 1) / cols;
        const qreal cellW = qreal(availW) / qreal(cols);
        const qreal cellH = qreal(availH) / qreal(rows);
        // Prefer the layout that maximizes the smaller cell side (biggest usable tiles).
        const qreal score = qMin(cellW, cellH);
        const int empty = cols * rows - count;
        const qreal penalty = empty * 0.05;
        if (score - penalty > bestScore) {
            bestScore = score - penalty;
            bestCols = cols;
        }
    }
    return bestCols;
}

void MultiExecPage::syncAllPtySizes()
{
    for (Pane& pane : m_panes) {
        if (!pane.term || !m_sessions) {
            continue;
        }
        pane.term->syncPtySize(true);
        int cols = 80;
        int rows = 24;
        pane.term->estimatePtySize(&cols, &rows);
        if (auto* live = m_sessions->session(pane.sessionId); live && live->connected) {
            m_sessions->resizePty(pane.sessionId, cols, rows);
        }
    }
}

void MultiExecPage::layoutPanes()
{
    while (QLayoutItem* item = m_grid->takeAt(0)) {
        delete item;
    }

    // Drop stale stretch from previous denser layouts.
    for (int c = 0; c < m_grid->columnCount(); ++c) {
        m_grid->setColumnStretch(c, 0);
        m_grid->setColumnMinimumWidth(c, 0);
    }
    for (int r = 0; r < m_grid->rowCount(); ++r) {
        m_grid->setRowStretch(r, 0);
        m_grid->setRowMinimumHeight(r, 0);
    }

    const int n = m_panes.size();
    if (n <= 0) {
        return;
    }

    const int cols = bestGridColumns(n);
    const int rows = (n + cols - 1) / cols;
    const int lastRowCount = n - (rows - 1) * cols;

    for (int i = 0; i < n; ++i) {
        QWidget* frame = m_panes[i].frame;
        if (!frame) {
            continue;
        }
        frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        if (m_panes[i].term) {
            m_panes[i].term->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
            m_panes[i].term->setMinimumSize(0, 0);
        }

        const int r = i / cols;
        const int c = i % cols;
        if (r == rows - 1 && lastRowCount < cols && lastRowCount > 0) {
            // Stretch incomplete last row across the full width.
            const int idxInRow = i - (rows - 1) * cols;
            const int spanBase = cols / lastRowCount;
            const int spanExtra = cols % lastRowCount;
            const int span = spanBase + (idxInRow < spanExtra ? 1 : 0);
            int col = 0;
            for (int j = 0; j < idxInRow; ++j) {
                col += spanBase + (j < spanExtra ? 1 : 0);
            }
            m_grid->addWidget(frame, r, col, 1, span);
        } else {
            m_grid->addWidget(frame, r, c);
        }
    }

    for (int c = 0; c < cols; ++c) {
        m_grid->setColumnStretch(c, 1);
    }
    for (int r = 0; r < rows; ++r) {
        m_grid->setRowStretch(r, 1);
    }

    // Relayout then push the new PTY geometry to every live host.
    if (m_gridHost) {
        m_gridHost->updateGeometry();
    }
    QTimer::singleShot(0, this, [this]() { syncAllPtySizes(); });
    QTimer::singleShot(50, this, [this]() { syncAllPtySizes(); });
}

void MultiExecPage::startBroadcast()
{
    if (!m_sessions || m_targetIds.isEmpty()) {
        return;
    }

    clearPanes();

    for (const QString& profileId : m_targetIds) {
        SessionProfile profile = profileById(profileId);
        if (profile.id.isEmpty() || !profile.isTerminal()) {
            continue;
        }

        auto* frame = new QFrame(m_gridHost);
        frame->setObjectName(QStringLiteral("broadcastPane"));
        frame->setFrameShape(QFrame::NoFrame);
        frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        auto* frameLay = new QVBoxLayout(frame);
        frameLay->setContentsMargins(0, 0, 0, 0);
        frameLay->setSpacing(2);

        auto* title = new QLabel(profile.displayTitle(), frame);
        title->setObjectName(QStringLiteral("broadcastPaneTitle"));

        auto* term = new TerminalWidget(frame);
        term->setInteractive(false);
        term->clearTerminal();
        term->applyAppearanceFromSettings();
        term->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        term->setMinimumSize(0, 0);

        frameLay->addWidget(title);
        frameLay->addWidget(term, 1);

        const QString sessionId = m_sessions->createSession(profile);
        m_sessions->setDetached(sessionId, true);

        // Local keystrokes in a pane go only to that host (useful for one-offs).
        connect(term, &TerminalWidget::inputReady, this, [this, sessionId](const QByteArray& data) {
            if (m_sessions) {
                m_sessions->sendData(sessionId, data);
            }
        });
        connect(term, &TerminalWidget::ptySizeChanged, this,
                [this, sessionId](int cols, int rows) {
                    if (m_sessions) {
                        m_sessions->resizePty(sessionId, cols, rows);
                    }
                });

        Pane pane;
        pane.sessionId = sessionId;
        pane.profileId = profileId;
        pane.frame = frame;
        pane.title = title;
        pane.term = term;
        m_panes.push_back(pane);
        m_terminals.insert(sessionId, term);

        term->show();
        term->appendOutput(QByteArray("connecting..."));
    }

    if (m_panes.isEmpty()) {
        return;
    }

    layoutPanes();
    m_stack->setCurrentWidget(m_sessionPage);
    m_sessionStatus->setText(QStringLiteral("Connecting %1 host%2…")
                                 .arg(m_panes.size())
                                 .arg(m_panes.size() == 1 ? QString() : QStringLiteral("s")));
    m_promptEdit->clear();
    m_promptEdit->setFocus(Qt::OtherFocusReason);

    // Layout passes so PTY size matches the tiles.
    QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

    // processEvents() can deliver a failure of an already started session, which
    // removes its pane - so walk a snapshot of the ids, not m_panes itself.
    QStringList sessionIds;
    for (const Pane& pane : std::as_const(m_panes)) {
        sessionIds.push_back(pane.sessionId);
    }
    for (const QString& sessionId : std::as_const(sessionIds)) {
        for (int i = 0; i < 3; ++i) {
            TerminalWidget* term = terminalForSession(sessionId);
            if (!term) {
                break;
            }
            term->syncPtySize(true);
            if (term->width() >= 80 && term->height() >= 40) {
                break;
            }
            QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        }
        TerminalWidget* term = terminalForSession(sessionId);
        if (!term) {
            continue;
        }
        int cols = 80;
        int rows = 24;
        term->estimatePtySize(&cols, &rows);
        term->syncPtySize(true);
        term->clearTerminal();
        term->appendOutput(QByteArray("connecting..."));
        m_sessions->connectSession(sessionId, cols, rows);
    }
    if (m_panes.isEmpty()) {
        return; // every session failed meanwhile; stopBroadcast() already ran
    }

    m_sessionStatus->setText(QStringLiteral("%1 host%2 · type in the prompt to broadcast")
                                 .arg(m_panes.size())
                                 .arg(m_panes.size() == 1 ? QString() : QStringLiteral("s")));
    emit broadcastStarted();
}

void MultiExecPage::stopBroadcast()
{
    const bool wasActive = m_stack->currentWidget() == m_sessionPage;
    clearPanes();
    m_promptEdit->clear();
    m_stack->setCurrentWidget(m_pickerPage);
    rebuildAvailableList();
    if (wasActive) {
        emit broadcastStopped();
    }
}

void MultiExecPage::broadcastBytes(const QByteArray& data)
{
    if (data.isEmpty() || !m_sessions) {
        return;
    }
    for (const Pane& pane : m_panes) {
        if (pane.sessionId.isEmpty()) {
            continue;
        }
        const auto* live = m_sessions->session(pane.sessionId);
        if (live && live->connected) {
            m_sessions->sendData(pane.sessionId, data);
        }
    }
}

QByteArray MultiExecPage::encodeBroadcastKey(QKeyEvent* event) const
{
    if (!event) {
        return {};
    }

    const int key = event->key();
    const Qt::KeyboardModifiers mods = event->modifiers();

    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        return QByteArray("\r");
    }
    if (key == Qt::Key_Backspace) {
        return QByteArray("\x7f");
    }
    if (key == Qt::Key_Tab) {
        return QByteArray("\t");
    }
    if (key == Qt::Key_Escape) {
        return QByteArray("\x1b");
    }
    if (key == Qt::Key_Delete) {
        return QByteArray("\x1b[3~");
    }
    if (key == Qt::Key_Up) {
        return QByteArray("\x1b[A");
    }
    if (key == Qt::Key_Down) {
        return QByteArray("\x1b[B");
    }
    if (key == Qt::Key_Right) {
        return QByteArray("\x1b[C");
    }
    if (key == Qt::Key_Left) {
        return QByteArray("\x1b[D");
    }
    if (key == Qt::Key_Home) {
        return QByteArray("\x1b[H");
    }
    if (key == Qt::Key_End) {
        return QByteArray("\x1b[F");
    }

#ifdef Q_OS_MACOS
    const bool ctrl = mods & Qt::MetaModifier; // the physical Control key
#else
    const bool ctrl = mods & Qt::ControlModifier;
#endif
    // Ctrl+Alt is AltGr (ą, ę, @ …): that is text, not a control code.
    if (ctrl && !(mods & Qt::AltModifier)) {
        if (key >= Qt::Key_A && key <= Qt::Key_Z) {
            const char ctrl = char(key - Qt::Key_A + 1);
            return QByteArray(1, ctrl);
        }
        if (key == Qt::Key_Space) {
            return QByteArray(1, '\0');
        }
    }

    const QString text = event->text();
    if (text.isEmpty()) {
        return {};
    }
    // Skip pure modifier presses.
    if (text.at(0).unicode() < 0x20 && (mods & Qt::AltModifier)) {
        return {};
    }
    if (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Meta) {
        return {};
    }
    return text.toUtf8();
}

void MultiExecPage::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (!isBroadcastActive() || m_panes.isEmpty()) {
        return;
    }
    // Re-pick grid only when a different column count would yield bigger tiles.
    int currentCols = 0;
    for (int c = 0; c < m_grid->columnCount(); ++c) {
        if (m_grid->columnStretch(c) > 0) {
            ++currentCols;
        }
    }
    const int idealCols = bestGridColumns(m_panes.size());
    if (idealCols != currentCols && idealCols > 0) {
        layoutPanes();
    } else {
        QTimer::singleShot(0, this, [this]() { syncAllPtySizes(); });
    }
}

bool MultiExecPage::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_promptEdit && event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        // Keep Ctrl+V / clipboard paste local to the line edit; paste text is
        // forwarded below via the inserted characters when possible.
        if (keyEvent->matches(QKeySequence::Paste)) {
            // Let QLineEdit paste, then fan the clipboard out once.
            const QString clip = QApplication::clipboard()->text();
            if (!clip.isEmpty()) {
                QByteArray payload = clip.toUtf8();
                payload.replace("\r\n", "\r");
                payload.replace('\n', '\r');
                broadcastBytes(payload);
            }
            return false;
        }
        // Ctrl+C / Ctrl+X only copy when something is selected; otherwise they
        // belong to the hosts (interrupting a command is what Ctrl+C is for).
        const bool clipboardKey = keyEvent->matches(QKeySequence::Copy)
            || keyEvent->matches(QKeySequence::Cut);
        if ((clipboardKey && m_promptEdit->hasSelectedText())
            || keyEvent->matches(QKeySequence::SelectAll)
            || keyEvent->matches(QKeySequence::Undo)
            || keyEvent->matches(QKeySequence::Redo)) {
            return false;
        }

        const QByteArray payload = encodeBroadcastKey(keyEvent);
        if (!payload.isEmpty()) {
            broadcastBytes(payload);
        }

        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            m_promptEdit->clear();
            return true; // swallow newline in the line edit
        }
        if (keyEvent->key() == Qt::Key_Tab || keyEvent->key() == Qt::Key_Backtab) {
            return true; // completion on the hosts must not move the focus here
        }
        // Let printable keys update the prompt for local feedback.
        return false;
    }
    return QWidget::eventFilter(watched, event);
}
