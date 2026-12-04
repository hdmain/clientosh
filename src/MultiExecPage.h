#pragma once

#include "core/SessionProfile.h"

#include <QHash>
#include <QStringList>
#include <QWidget>
#include <QVector>

class SessionManager;
class TerminalWidget;
class QListWidget;
class QLineEdit;
class QLabel;
class QPushButton;
class QStackedWidget;
class QGridLayout;
class QKeyEvent;
class QResizeEvent;

/**
 * Broadcast: pick hosts, connect them in a tiled grid, type once into a shared
 * prompt that fans keystrokes out to every live terminal.
 */
class MultiExecPage : public QWidget
{
    Q_OBJECT

public:
    explicit MultiExecPage(SessionManager* sessions, QWidget* parent = nullptr);

    void setProfiles(const QVector<SessionProfile>& profiles);
    void reloadProfiles();
    bool isBroadcastActive() const;
    TerminalWidget* terminalForSession(const QString& id) const;
    void applyAppearanceToTerminals();

signals:
    void broadcastStarted();
    void broadcastStopped();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Pane {
        QString sessionId;
        QString profileId;
        QWidget* frame = nullptr;
        QLabel* title = nullptr;
        TerminalWidget* term = nullptr;
        bool everConnected = false;
    };

    void buildUi();
    void rebuildAvailableList();
    void updateTransferButtons();
    void updateConnectEnabled();
    void moveSelectedToTarget();
    void moveSelectedToAvailable();
    void startBroadcast();
    void stopBroadcast();
    void clearPanes();
    void layoutPanes();
    void syncAllPtySizes();
    int bestGridColumns(int count) const;
    void dropPane(const QString& sessionId, bool closeSession, bool removeFromTargets);
    void updateSessionStatusLabel();
    void broadcastBytes(const QByteArray& data);
    QByteArray encodeBroadcastKey(QKeyEvent* event) const;
    SessionProfile profileById(const QString& id) const;

    SessionManager* m_sessions = nullptr;
    QVector<SessionProfile> m_profiles;
    QStringList m_targetIds;

    QStackedWidget* m_stack = nullptr;

    QWidget* m_pickerPage = nullptr;
    QListWidget* m_availableList = nullptr;
    QListWidget* m_targetList = nullptr;
    QPushButton* m_toTargetBtn = nullptr;
    QPushButton* m_toAvailableBtn = nullptr;
    QPushButton* m_connectBtn = nullptr;
    QLabel* m_pickerHint = nullptr;

    QWidget* m_sessionPage = nullptr;
    QLabel* m_sessionStatus = nullptr;
    QPushButton* m_disconnectBtn = nullptr;
    QLineEdit* m_promptEdit = nullptr;
    QWidget* m_gridHost = nullptr;
    QGridLayout* m_grid = nullptr;

    QVector<Pane> m_panes;
    QHash<QString, TerminalWidget*> m_terminals;
};
