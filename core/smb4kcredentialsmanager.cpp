/*
    This class provides the credentials manager used by Smb4K

    SPDX-FileCopyrightText: 2024-2026 Alexander Reinholdt <alexander.reinholdt@kdemail.net>
    SPDX-License-Identifier: GPL-2.0-or-later
*/

// application specific includes
#include "smb4kcredentialsmanager.h"
#include "smb4knotification.h"
#include "smb4kprofilemanager.h"
#include "smb4ksettings.h"

// Qt includes
#include <QApplicationStatic>
#include <QDebug>
#include <QTimer>

class Smb4KCredentialsManagerStatic
{
public:
    Smb4KCredentialsManager instance;
};

class Smb4KCredentialsManagerPrivate
{
public:
    QList<Smb4KCredentialsManager::Item> queue;
    Smb4KCredentialsManager::Item currentReadItem;
};

Q_APPLICATION_STATIC(Smb4KCredentialsManagerStatic, p);

Smb4KCredentialsManager::Smb4KCredentialsManager(QObject *parent)
    : QObject(parent)
    , d(new Smb4KCredentialsManagerPrivate)
{
}

Smb4KCredentialsManager::~Smb4KCredentialsManager() noexcept
{
}

Smb4KCredentialsManager *Smb4KCredentialsManager::self()
{
    return &p->instance;
}

void Smb4KCredentialsManager::readLoginCredentials(const NetworkItemPtr &networkItem)
{
    Q_ASSERT(networkItem);

    if (!networkItem) {
        return;
    }

    Item item;
    item.networkItem = networkItem;
    item.task = ReadCredentials;

    switch (networkItem->type()) {
    case Host: {
        item.key = networkItem->url().toString(QUrl::RemoveUserInfo | QUrl::RemovePort);
        break;
    }
    case Share: {
        SharePtr share = networkItem.staticCast<Smb4KShare>();

        if (!share->isHomesShare()) {
            item.key = share->url().toString(QUrl::RemoveUserInfo | QUrl::RemovePort);
        } else {
            item.key = share->homeUrl().toString(QUrl::RemoveUserInfo | QUrl::RemovePort);
        }

        break;
    }
    default: {
        item.key = QStringLiteral("DEFAULT::") + Smb4KProfileManager::self()->activeProfile();
        break;
    }
    }

    read(item);
}

void Smb4KCredentialsManager::writeLoginCredentials(const NetworkItemPtr &networkItem)
{
    Q_ASSERT(networkItem);

    if (!networkItem) {
        return;
    }

    Item item;
    item.networkItem = networkItem;
    item.task = WriteCredentials;

    switch (networkItem->type()) {
    case Host: {
        item.key = networkItem->url().toString(QUrl::RemoveUserInfo | QUrl::RemovePort);
        break;
    }
    case Share: {
        SharePtr share = networkItem.staticCast<Smb4KShare>();

        if (!share->isHomesShare()) {
            item.key = share->url().toString(QUrl::RemoveUserInfo | QUrl::RemovePort);
        } else {
            item.key = share->homeUrl().toString(QUrl::RemoveUserInfo | QUrl::RemovePort);
        }

        break;
    }
    default: {
        break;
    }
    }

    write(item);
}

void Smb4KCredentialsManager::readDefaultLoginCredentials()
{
    Item item;
    item.task = ReadDefaultCredentials;
    item.key = QStringLiteral("DEFAULT::") + Smb4KProfileManager::self()->activeProfile();
    read(item);
}

void Smb4KCredentialsManager::writeDefaultLoginCredentials(const QString &userName, const QString &password)
{
    Item item;

    if (!userName.isEmpty() /* allow empty passwords */) {
        item.task = WriteDefaultCredentials;
        item.key = QStringLiteral("DEFAULT::") + Smb4KProfileManager::self()->activeProfile();
        QUrl fakeUrl;
        fakeUrl.setScheme(QStringLiteral("smb"));
        fakeUrl.setUserInfo(userName + QStringLiteral(":") + password);
        item.networkItem->setUrl(fakeUrl);
        write(item);
    } else {
        item.task = DeleteCredentials;
        item.key = QStringLiteral("DEFAULT::") + Smb4KProfileManager::self()->activeProfile();
        remove(item);
    }
}

void Smb4KCredentialsManager::read(const Item &item) const
{
    if (item.task == NoTask) {
        return;
    }

    d->queue << item;
    d->currentReadItem.clear();

    QKeychain::ReadPasswordJob *readPasswordJob = new QKeychain::ReadPasswordJob(QStringLiteral("Smb4K"));
    connect(readPasswordJob, &QKeychain::ReadPasswordJob::finished, this, &Smb4KCredentialsManager::slotLoginCredentialsRead);

    readPasswordJob->setAutoDelete(true);
    readPasswordJob->setKey(item.key);
    readPasswordJob->start();
}

void Smb4KCredentialsManager::write(const Item &item) const
{
    if (item.task == NoTask) {
        return;
    }

    d->queue << item;

    QKeychain::WritePasswordJob *writePasswordJob = new QKeychain::WritePasswordJob(QStringLiteral("Smb4K"));
    connect(writePasswordJob, &QKeychain::WritePasswordJob::finished, this, &Smb4KCredentialsManager::slotLoginCredentialsWritten);

    writePasswordJob->setAutoDelete(true);
    writePasswordJob->setKey(item.key);
    writePasswordJob->setTextData(item.networkItem->url().userInfo());
    writePasswordJob->start();
}

void Smb4KCredentialsManager::remove(const Item &item)
{
    if (item.task == NoTask) {
        return;
    }

    d->queue << item;

    QKeychain::DeletePasswordJob *deletePasswordJob = new QKeychain::DeletePasswordJob(QStringLiteral("Smb4K"));
    connect(deletePasswordJob, &QKeychain::DeletePasswordJob::finished, this, &Smb4KCredentialsManager::slotLoginCredentialsDeleted);

    deletePasswordJob->setAutoDelete(true);
    deletePasswordJob->setKey(item.key);
    deletePasswordJob->start();
}

void Smb4KCredentialsManager::slotLoginCredentialsRead(QKeychain::Job *job)
{
    QKeychain::ReadPasswordJob *readPasswordJob = qobject_cast<QKeychain::ReadPasswordJob *>(job);

    if (!readPasswordJob) {
        // FIXME: Report an error, just in case!?
        return;
    }

    for (int i = 0; i < d->queue.size(); i++) {
        if (d->queue.at(i).key == job->key() && (d->queue.at(i).task == ReadCredentials || d->queue.at(i).task == ReadDefaultCredentials)) {
            d->currentReadItem = d->queue.takeAt(i);
            break;
        }
    }

    if (d->currentReadItem.task == NoTask) {
        return;
    }

    int returnValue = readPasswordJob->error();

    if (returnValue == QKeychain::NoError) {
        if (d->currentReadItem.task == ReadCredentials) {
            QUrl url = d->currentReadItem.networkItem->url();

            if (url.isValid()) {
                url.setUserInfo(readPasswordJob->textData());
                Q_EMIT loginCredentialsRead(url);
            }
        } else if (d->currentReadItem.task == ReadDefaultCredentials) {
            QString credentials = readPasswordJob->textData();
            QString userName = credentials.section(QStringLiteral(":"), 0, 0);
            QString password = credentials.section(QStringLiteral(":"), 1, -1);
            Q_EMIT defaultLoginCredentialsRead(userName, password);
        } else {
            qDebug() << "Smb4KCredentialsManager::slotLoginCredentialsRead(): Feature not implemented?";
        }
    } else if (returnValue == QKeychain::EntryNotFound) {
        switch (d->currentReadItem.networkItem->type()) {
        case Host: {
            if (d->currentReadItem.retries == 0) {
                d->currentReadItem.key = QStringLiteral("DEFAULT::") + Smb4KProfileManager::self()->activeProfile();
                d->currentReadItem.retries += 1;
                QTimer::singleShot(50, [&]() {
                    Item newItem = d->currentReadItem;
                    read(newItem);
                });
            } else {
                // No credentials found. Emit a URL without credentials
                Q_EMIT loginCredentialsRead(d->currentReadItem.networkItem->url());
            }
            break;
        }
        case Share: {
            if (d->currentReadItem.retries <= 1) {
                if (d->currentReadItem.retries == 0) {
                    SharePtr share = d->currentReadItem.networkItem.staticCast<Smb4KShare>();
                    d->currentReadItem.key =
                        share->url().adjusted(QUrl::RemovePath | QUrl::StripTrailingSlash).toString(QUrl::RemoveUserInfo | QUrl::RemovePort);
                } else if (d->currentReadItem.retries == 1) {
                    d->currentReadItem.key = QStringLiteral("DEFAULT::") + Smb4KProfileManager::self()->activeProfile();
                }
                d->currentReadItem.retries += 1;
                QTimer::singleShot(50, [&]() {
                    Item newItem = d->currentReadItem;
                    read(newItem);
                });
            } else {
                // No credentials found. Emit a URL without credentials
                Q_EMIT loginCredentialsRead(d->currentReadItem.networkItem->url());
            }
            break;
        }
        default: {
            break;
        }
        }
    } else {
        switch (returnValue) {
        case QKeychain::CouldNotDeleteEntry:
        case QKeychain::AccessDenied:
        case QKeychain::NoBackendAvailable:
        case QKeychain::NotImplemented:
        case QKeychain::OtherError: {
            Smb4KNotification::keychainError(readPasswordJob->errorString());
            break;
        }
        default: {
            break;
        }
        }
    }
}

void Smb4KCredentialsManager::slotLoginCredentialsWritten(QKeychain::Job *job)
{
    QKeychain::WritePasswordJob *writePasswordJob = qobject_cast<QKeychain::WritePasswordJob *>(job);

    if (!writePasswordJob) {
        // FIXME: Report an error, just in case!?
        return;
    }

    Item item;

    for (int i = 0; i < d->queue.size(); i++) {
        if (d->queue.at(i).key == job->key() && (d->queue.at(i).task == WriteCredentials || d->queue.at(i).task == WriteDefaultCredentials)) {
            item = d->queue.takeAt(i);
            break;
        }
    }

    if (item.task == NoTask) {
        return;
    }

    int returnValue = writePasswordJob->error();

    if (returnValue == QKeychain::NoError) {
        Q_EMIT loginCredentialsUpdated(item.networkItem->url());
    } else {
        switch (returnValue) {
        case QKeychain::CouldNotDeleteEntry:
        case QKeychain::AccessDenied:
        case QKeychain::NoBackendAvailable:
        case QKeychain::NotImplemented:
        case QKeychain::OtherError: {
            Smb4KNotification::keychainError(writePasswordJob->errorString());
            break;
        }
        default: {
            break;
        }
        }
    }
}

void Smb4KCredentialsManager::slotLoginCredentialsDeleted(QKeychain::Job *job)
{
    QKeychain::DeletePasswordJob *deletePasswordJob = qobject_cast<QKeychain::DeletePasswordJob *>(job);

    if (!deletePasswordJob) {
        // FIXME: Report an error, just in case!?
        return;
    }

    Item item;

    for (int i = 0; i < d->queue.size(); i++) {
        if (d->queue.at(i).key == job->key() && d->queue.at(i).task == DeleteCredentials) {
            item = d->queue.takeAt(i);
            break;
        }
    }

    if (item.task == NoTask) {
        return;
    }

    int returnValue = deletePasswordJob->error();

    if (returnValue != QKeychain::NoError) {
        switch (returnValue) {
        case QKeychain::CouldNotDeleteEntry:
        case QKeychain::AccessDenied:
        case QKeychain::NoBackendAvailable:
        case QKeychain::NotImplemented:
        case QKeychain::OtherError: {
            Smb4KNotification::keychainError(deletePasswordJob->errorString());
            break;
        }
        default: {
            break;
        }
        }
    }
}
