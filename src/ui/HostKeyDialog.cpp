#include "HostKeyDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>

namespace {

QLabel* textLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText); // host names are not markup
    label->setText(text);
    label->setWordWrap(true);
    return label;
}

QLabel* fingerprintLabel(const HostKeyStore::Key& key, QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setText(QString::fromLatin1(key.type) + QLatin1Char('\n') + key.fingerprint());
    label->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

} // namespace

HostKeyDialog::HostKeyDialog(const HostKeyPrompt& prompt, QWidget* parent)
    : QDialog(parent)
{
    const bool changed = prompt.changed();
    setObjectName(QStringLiteral("hostKeyDialog"));
    setWindowTitle(changed ? QStringLiteral("Warning: host key changed")
                           : QStringLiteral("Unknown host key"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 18, 20, 16);
    root->setSpacing(14);

    auto* head = new QHBoxLayout;
    head->setSpacing(12);
    auto* icon = new QLabel(this);
    icon->setPixmap(style()
                        ->standardIcon(changed ? QStyle::SP_MessageBoxCritical
                                               : QStyle::SP_MessageBoxQuestion)
                        .pixmap(32, 32));
    head->addWidget(icon, 0, Qt::AlignTop);
    auto* title = textLabel(
        changed ? QStringLiteral("The host key of this server has changed!")
                : QStringLiteral("You have not accepted this server's key yet."),
        this);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    title->setFont(titleFont);
    if (changed) {
        title->setStyleSheet(QStringLiteral("color: #e05252;"));
    }
    head->addWidget(title, 1, Qt::AlignVCenter);
    root->addLayout(head);

    root->addWidget(textLabel(
        changed
            ? QStringLiteral("Someone may be intercepting the connection to steal your password. "
                             "It can also mean the server was reinstalled or its keys were "
                             "replaced. Continue only if you know why the key changed.")
            : QStringLiteral("Compare the fingerprint with the one from the server's administrator "
                             "or hosting panel. If it matches, the key is remembered and you will "
                             "be warned if it ever changes."),
        this));

    auto* form = new QFormLayout;
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(10);
    form->addRow(QStringLiteral("Server"),
                 textLabel(QStringLiteral("%1, port %2").arg(prompt.host).arg(prompt.port), this));
    if (changed) {
        form->addRow(QStringLiteral("Accepted before"), fingerprintLabel(prompt.stored, this));
    }
    form->addRow(changed ? QStringLiteral("Offered now") : QStringLiteral("Fingerprint"),
                 fingerprintLabel(prompt.offered, this));
    root->addLayout(form);

    auto* accept = new QPushButton(changed ? QStringLiteral("Replace key and connect")
                                           : QStringLiteral("Trust and connect"),
                                   this);
    accept->setObjectName(QStringLiteral("hostKeyAccept"));
    accept->setAutoDefault(false);
    connect(accept, &QPushButton::clicked, this, &QDialog::accept);

    if (changed) {
        auto* confirm = new QCheckBox(
            QStringLiteral("I have checked that the new key belongs to this server"), this);
        root->addWidget(confirm);
        accept->setEnabled(false);
        connect(confirm, &QCheckBox::toggled, accept, &QWidget::setEnabled);
    }

    // The dialog can pop up while the user is typing, so a stray Enter must refuse.
    auto* cancel = new QPushButton(QStringLiteral("Cancel"), this);
    cancel->setDefault(true);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);

    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    buttons->addWidget(accept);
    buttons->addWidget(cancel);
    root->addLayout(buttons);

    cancel->setFocus();
    setMinimumWidth(520);
}

HostKeyPrompter::HostKeyPrompter(QWidget* window)
    : QObject(window)
    , m_window(window)
{
    auto* verifier = HostKeyVerifier::instance();
    connect(verifier, &HostKeyVerifier::promptRequested, this,
            [this](const HostKeyPrompt& prompt) {
                m_queue.append(prompt);
                showNext();
            },
            Qt::QueuedConnection);
    connect(verifier, &HostKeyVerifier::promptWithdrawn, this,
            [this](quint64 id) {
                m_queue.erase(std::remove_if(m_queue.begin(), m_queue.end(),
                                             [id](const HostKeyPrompt& p) { return p.id == id; }),
                              m_queue.end());
                if (m_dialog && m_currentId == id) {
                    m_dialog->reject();
                }
            },
            Qt::QueuedConnection);
    verifier->setInteractive(true);
}

HostKeyPrompter::~HostKeyPrompter()
{
    // Release waiting connections; the GUI is about to wait for their threads.
    HostKeyVerifier::instance()->setInteractive(false);
    if (m_dialog) {
        m_dialog->disconnect(this);
        delete m_dialog;
    }
}

void HostKeyPrompter::showNext()
{
    if (m_dialog || m_queue.isEmpty()) {
        return;
    }
    const HostKeyPrompt prompt = m_queue.takeFirst();
    m_currentId = prompt.id;

    QWidget* parent = QApplication::activeWindow();
    m_dialog = new HostKeyDialog(prompt, parent ? parent : m_window);
    // The parent may be a detached SFTP window that goes away with its dialog.
    connect(m_dialog, &QObject::destroyed, this, [this, id = prompt.id]() {
        HostKeyVerifier::instance()->answer(id, false); // no-op once answered
        QMetaObject::invokeMethod(this, [this]() { showNext(); }, Qt::QueuedConnection);
    });
    connect(m_dialog, &QDialog::finished, this, [this, id = prompt.id](int result) {
        HostKeyVerifier::instance()->answer(id, result == QDialog::Accepted);
        m_dialog->deleteLater();
        m_dialog.clear();
        showNext();
    });
    m_dialog->setWindowModality(Qt::ApplicationModal);
    m_dialog->show();
    m_dialog->raise();
    m_dialog->activateWindow();
}
