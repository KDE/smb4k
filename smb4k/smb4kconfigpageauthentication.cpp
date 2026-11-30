/*
    The configuration page for the authentication settings of Smb4K

    SPDX-FileCopyrightText: 2003-2026 Alexander Reinholdt <alexander.reinholdt@kdemail.net>
    SPDX-License-Identifier: GPL-2.0-or-later
*/

// application specific includes
#include "smb4kconfigpageauthentication.h"
#include "core/smb4kcredentialsmanager.h"
#include "core/smb4kprofilemanager.h"
#include "core/smb4ksettings.h"

// Qt includes
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QVBoxLayout>

// KDE includes
#include <KLocalizedString>
#include <KPasswordLineEdit>

Smb4KConfigPageAuthentication::Smb4KConfigPageAuthentication(QWidget *parent)
    : QWidget(parent)
{
    m_defaultCredentialsModified = false;
    m_userNameMaybeModified = false;
    m_passwordMaybeModified = false;
    m_initialLoadingDone = false;

    QVBoxLayout *layout = new QVBoxLayout(this);

    QGroupBox *defaultLoginCredentialsBox = new QGroupBox(i18n("Default Login"), this);
    QGridLayout *defaultLoginCredentialsBoxLayout = new QGridLayout(defaultLoginCredentialsBox);

    QLabel *defaultUserNameLabel = new QLabel(i18n("Username:"), defaultLoginCredentialsBox);
    m_defaultUserName = new KLineEdit(defaultLoginCredentialsBox);
    m_defaultUserName->setClearButtonEnabled(true);
    // FIXME: Add completion items?

    defaultLoginCredentialsBoxLayout->addWidget(defaultUserNameLabel, 0, 0);
    defaultLoginCredentialsBoxLayout->addWidget(m_defaultUserName, 0, 1);

    QLabel *defaultPasswordLabel = new QLabel(i18n("Password:"), defaultLoginCredentialsBox);
    m_defaultPassword = new KPasswordLineEdit(defaultLoginCredentialsBox);
    m_defaultPassword->setClearButtonEnabled(true);

    defaultLoginCredentialsBoxLayout->addWidget(defaultPasswordLabel, 1, 0);
    defaultLoginCredentialsBoxLayout->addWidget(m_defaultPassword, 1, 1);

    layout->addWidget(defaultLoginCredentialsBox);

    layout->addStretch(100);

    loadDefaultLoginCredentials();

    connect(m_defaultUserName, &KLineEdit::textChanged, this, &Smb4KConfigPageAuthentication::slotDefaultUserNameEdited);
    connect(m_defaultPassword, &KPasswordLineEdit::passwordChanged, this, &Smb4KConfigPageAuthentication::slotDefaultPasswordEdited);
    connect(Smb4KProfileManager::self(), &Smb4KProfileManager::activeProfileChanged, this, &Smb4KConfigPageAuthentication::loadDefaultLoginCredentials);
    connect(Smb4KCredentialsManager::self(),
            &Smb4KCredentialsManager::defaultLoginCredentialsRead,
            this,
            &Smb4KConfigPageAuthentication::slotDefaultLoginCredentialsRead);
}

Smb4KConfigPageAuthentication::~Smb4KConfigPageAuthentication()
{
}

void Smb4KConfigPageAuthentication::saveDefaultLoginCredentials()
{
    (void)Smb4KCredentialsManager::self()->writeDefaultLoginCredentials(m_defaultUserName->text(), m_defaultPassword->password());
}

void Smb4KConfigPageAuthentication::loadDefaultLoginCredentials()
{
    Smb4KCredentialsManager::self()->readDefaultLoginCredentials();
}

bool Smb4KConfigPageAuthentication::defaultLoginCredentialsChanged()
{
    return m_defaultCredentialsModified;
}

void Smb4KConfigPageAuthentication::slotDefaultUserNameEdited(const QString &userName)
{
    Q_UNUSED(userName);

    if (!m_initialLoadingDone) {
        return;
    }

    m_userNameMaybeModified = true;

    (void)Smb4KCredentialsManager::self()->readDefaultLoginCredentials();
}

void Smb4KConfigPageAuthentication::slotDefaultPasswordEdited(const QString &password)
{
    Q_UNUSED(password);

    if (!m_initialLoadingDone) {
        return;
    }

    m_passwordMaybeModified = true;

    (void)Smb4KCredentialsManager::self()->readDefaultLoginCredentials();
}

void Smb4KConfigPageAuthentication::slotDefaultLoginCredentialsRead(const QString &userName, const QString &password)
{
    if (!m_userNameMaybeModified && !m_passwordMaybeModified) {
        m_defaultUserName->setText(userName);
        m_defaultPassword->setPassword(password);

        if (!m_initialLoadingDone) {
            m_initialLoadingDone = true;
        }

        return;
    }

    if (m_userNameMaybeModified && userName != m_defaultUserName->text()) {
        m_defaultCredentialsModified = true;
        Q_EMIT defaultLoginCredentialsModified();
        m_userNameMaybeModified = false;
    }

    if (m_passwordMaybeModified && password != m_defaultPassword->password()) {
        m_defaultCredentialsModified = true;
        Q_EMIT defaultLoginCredentialsModified();
        m_passwordMaybeModified = false;
    }
}
