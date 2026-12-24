#pragma once

#include "core/HostKeyVerifier.h"

#include <QDialog>
#include <QList>
#include <QObject>
#include <QPointer>

/** Shows a server's key fingerprint and asks whether to trust it. */
class HostKeyDialog : public QDialog
{
    Q_OBJECT

public:
    explicit HostKeyDialog(const HostKeyPrompt& prompt, QWidget* parent = nullptr);
};

/** Answers HostKeyVerifier's questions with dialogs, one at a time. */
class HostKeyPrompter : public QObject
{
    Q_OBJECT

public:
    explicit HostKeyPrompter(QWidget* window);
    ~HostKeyPrompter() override;

private:
    void showNext();

    QWidget* m_window;
    QList<HostKeyPrompt> m_queue;
    QPointer<HostKeyDialog> m_dialog;
    quint64 m_currentId = 0;
};
