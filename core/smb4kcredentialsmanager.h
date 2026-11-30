/*
    This class provides the credentials manager used by Smb4K

    SPDX-FileCopyrightText: 2024-2026 Alexander Reinholdt <alexander.reinholdt@kdemail.net>
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SMB4KCREDENTIALSMANAGER_H
#define SMB4KCREDENTIALSMANAGER_H

// application specific includes
#include "smb4kcore_export.h"
#include "smb4kglobal.h"

// Qt includes
#include <QObject>

// QtKeychain include
#include <qt6keychain/keychain.h>

// forward declarations
class Smb4KCredentialsManagerPrivate;

/**
 * This class manages the access to the credentials
 *
 * @author Alexander Reinholdt <alexander.reinholdt@kdemail.net>
 * @since 4.0.0
 */

class SMB4KCORE_EXPORT Smb4KCredentialsManager : public QObject
{
    Q_OBJECT

    friend class Smb4KCredentialsManagerPrivate;

    enum Task {
        ReadCredentials,
        ReadDefaultCredentials,
        WriteCredentials,
        WriteDefaultCredentials,
        DeleteCredentials,
        NoTask
    };

    class Item {
    public:
        QString key;
        NetworkItemPtr networkItem = NetworkItemPtr::create();
        int task = NoTask;
        int retries = 0;
        void clear() {
            key.clear();
            networkItem = NetworkItemPtr::create();
            task = NoTask;
            retries = 0;
        }
    };

public:
    /**
     * Constructor
     */
    explicit Smb4KCredentialsManager(QObject *parent = nullptr);

    /**
     * Destructor
     */
    ~Smb4KCredentialsManager();

    /**
     * This is a static pointer to this class.
     */
    static Smb4KCredentialsManager *self();

    /**
     * Start reading the login credentials for the given @p networkItem
     * from the secure storage. You have to connect to the
     * @see credentialsRead() signal to retrieve the credentials.
     *
     * @param networkItem   The network item for which the login
     *                      credentials should be read.
     */
    void readLoginCredentials(const NetworkItemPtr &networkItem);

    /**
     * Write the login credentials for the given @p networkItem to the
     * secure storage.
     *
     * @param networkItem   The network item for which the login
     *                      credentials should be saved.
     */
    void writeLoginCredentials(const NetworkItemPtr &networkItem);

    /**
     * Read the default login credentials for the currently active
     * profile from the secure storage.
     */
    void readDefaultLoginCredentials();

    /**
     * Write the default login credentials for the currently active
     * profile to the secure storage.
     *
     * @param userName      The default user name
     *
     * @param password      The default password
     */
    void writeDefaultLoginCredentials(const QString &userName, const QString &password);

Q_SIGNALS:
    /**
     * This signal is emitted when the credentials for @param url were updated.
     *
     * @param QUrl          The URL for which the credentials were updated/added
     */
    void loginCredentialsUpdated(const QUrl &url);

    /**
     * This signal is emitted when the credentials for @p url were read.
     *
     * @param url           The URL for which the credentials were read
     */
    void loginCredentialsRead(const QUrl &url);

    /**
     * This signal is emitted when the function readDefaultLoginCredentials()
     * was called.
     *
     * @param userName      The default user name
     *
     * @param password      The default password
     */
    void defaultLoginCredentialsRead(const QString &userName, const QString &password);

protected Q_SLOTS:
    /**
     * This slot is called when credentials have been read.
     *
     * @param job           The read job
     */
    void slotLoginCredentialsRead(QKeychain::Job *job);

    /**
     * This slot is called when the credentials have been written.
     *
     * @param job           The write job
     */
    void slotLoginCredentialsWritten(QKeychain::Job *job);

    /**
     * This slot is called when the credentials have been deleted.
     *
     * @param job           The delete job
     */
    void slotLoginCredentialsDeleted(QKeychain::Job *job);

private:
    /**
     * Read login credentials from the secure storage.
     *
     * @param item          The item
     */
    void read(const Item &item) const;

    /**
     * Write the login credentials to the secure storage.
     *
     * @param item          The item
     */
    void write(const Item &item) const;

    /**
     * Delete the login credentials from the secure storage.
     *
     * @param item          The item
     */
    void remove(const Item &item);

    /**
     * Pointer to the Smb4KWalletManagerPrivate class
     */
    const QScopedPointer<Smb4KCredentialsManagerPrivate> d;
};

#endif
