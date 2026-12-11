/*
    This class provides the interface to the libsmbclient library.

    SPDX-FileCopyrightText: 2018-2026 Alexander Reinholdt <alexander.reinholdt@kdemail.net>
    SPDX-License-Identifier: GPL-2.0-or-later
*/

// application specific includes
#include "smb4kclient.h"
#include "smb4kbasicnetworkitem.h"
#include "smb4kclient_p.h"
#include "smb4kcredentialsmanager.h"
#include "smb4kcustomsettings.h"
#include "smb4kcustomsettingsmanager.h"
#include "smb4khomesshareshandler.h"
#include "smb4knotification.h"
#include "smb4ksettings.h"
#include "smb4ksysteminterface.h"

// Qt includes
#include <QApplication>
#include <QApplicationStatic>
#include <QHostAddress>
#include <QPointer>
#include <QTimer>
#include <QUdpSocket>

using namespace Smb4KGlobal;

Q_APPLICATION_STATIC(Smb4KClientStatic, p);

Smb4KClient::Smb4KClient(QObject *parent)
    : KCompositeJob(parent)
    , d(new Smb4KClientPrivate)
{
    d->searchInProgress = false;

    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &Smb4KClient::slotAboutToQuit);
    connect(Smb4KCredentialsManager::self(), &Smb4KCredentialsManager::loginCredentialsUpdated, this, &Smb4KClient::slotLoginCredentialsUpdated);
    connect(this, &Smb4KClient::searchProgressAvailable, this, &Smb4KClient::slotProcessSearchResults);
}

Smb4KClient::~Smb4KClient()
{
}

Smb4KClient *Smb4KClient::self()
{
    return &p->instance;
}

void Smb4KClient::start()
{
    connect(Smb4KSystemInterface::self(), &Smb4KSystemInterface::onlineStateChanged, this, &Smb4KClient::slotOnlineStateChanged, Qt::UniqueConnection);

    if (Smb4KSystemInterface::self()->isOnline()) {
        QTimer::singleShot(50, this, SLOT(slotStartJobs()));
    }
}

bool Smb4KClient::isRunning()
{
    return hasSubjobs();
}

void Smb4KClient::abort()
{
    QListIterator<KJob *> it(subjobs());

    while (it.hasNext()) {
        it.next()->kill(KJob::EmitResult);
    }
}

void Smb4KClient::lookupDomains()
{
    if (Smb4KSettings::enableWakeOnLAN()) {
        NetworkItemPtr item = NetworkItemPtr::create();
        Q_EMIT finished(item, WakeUp);
        item.clear();
    }

    NetworkItemPtr networkItem = NetworkItemPtr::create(Network);
    networkItem->setUrl(QUrl(QStringLiteral("smb://")));

#ifdef WITH_WS_DISCOVERY
    Smb4KWsDiscoveryJob *wsDiscoveryJob = nullptr;

    if (Smb4KSettings::useWsDiscovery()) {
        wsDiscoveryJob = new Smb4KWsDiscoveryJob(this);
        wsDiscoveryJob->setNetworkItem(networkItem);
        wsDiscoveryJob->setProcess(LookupDomains);
    }
#endif

    Smb4KDnsDiscoveryJob *dnsDiscoveryJob = nullptr;

    if (Smb4KSettings::useDnsServiceDiscovery()) {
        dnsDiscoveryJob = new Smb4KDnsDiscoveryJob(this);
        dnsDiscoveryJob->setNetworkItem(networkItem);
        dnsDiscoveryJob->setProcess(LookupDomains);
    }

#ifdef WITH_WS_DISCOVERY
    if (wsDiscoveryJob) {
        addSubjob(wsDiscoveryJob);
    }
#endif

    if (dnsDiscoveryJob) {
        addSubjob(dnsDiscoveryJob);
    }

    Q_EMIT aboutToStart(networkItem, LookupDomains);

#ifdef WITH_WS_DISCOVERY
    if (wsDiscoveryJob) {
        wsDiscoveryJob->start();
    }
#endif

    if (dnsDiscoveryJob) {
        dnsDiscoveryJob->start();
    }

    networkItem.clear();
}

void Smb4KClient::lookupDomainMembers(const WorkgroupPtr &workgroup)
{
    //
    // Create the client job
    //
    Smb4KClientJob *clientJob = new Smb4KClientJob(this);
    clientJob->setNetworkItem(workgroup);
    clientJob->setProcess(LookupDomainMembers);

#ifdef WITH_WS_DISCOVERY
    //
    // Create the WS Discovery job, if desired
    //
    Smb4KWsDiscoveryJob *wsDiscoveryJob = nullptr;

    if (Smb4KSettings::useWsDiscovery()) {
        wsDiscoveryJob = new Smb4KWsDiscoveryJob(this);
        wsDiscoveryJob->setNetworkItem(workgroup);
        wsDiscoveryJob->setProcess(LookupDomainMembers);
    }
#endif

    //
    // Create the DNS-SD job, if desired
    //
    Smb4KDnsDiscoveryJob *dnsDiscoveryJob = nullptr;

    if (Smb4KSettings::useDnsServiceDiscovery()) {
        dnsDiscoveryJob = new Smb4KDnsDiscoveryJob(this);
        dnsDiscoveryJob->setNetworkItem(workgroup);
        dnsDiscoveryJob->setProcess(LookupDomainMembers);
    }

    //
    // Add the jobs to the subjobs
    //
    addSubjob(clientJob);

#ifdef WITH_WS_DISCOVERY
    if (wsDiscoveryJob) {
        addSubjob(wsDiscoveryJob);
    }
#endif

    if (dnsDiscoveryJob) {
        addSubjob(dnsDiscoveryJob);
    }

    //
    // Emit the aboutToStart() signal
    //
    Q_EMIT aboutToStart(workgroup, LookupDomainMembers);

    //
    // Start the job
    //
    clientJob->start();

#ifdef WITH_WS_DISCOVERY
    if (wsDiscoveryJob) {
        wsDiscoveryJob->start();
    }
#endif

    if (dnsDiscoveryJob) {
        dnsDiscoveryJob->start();
    }
}

void Smb4KClient::lookupShares(const HostPtr &host)
{
    //
    // Create the job
    //
    Smb4KClientJob *job = new Smb4KClientJob(this);
    job->setNetworkItem(host);
    job->setProcess(LookupShares);

    //
    // Add the job to the subjobs
    //
    addSubjob(job);

    //
    // Emit the aboutToStart() signal
    //
    Q_EMIT aboutToStart(host, LookupShares);

    //
    // Start the job
    //
    job->start();
}

void Smb4KClient::lookupFiles(const NetworkItemPtr &item)
{
    if (item->type() == Share || (item->type() == FileOrDirectory && item.staticCast<Smb4KFile>()->isDirectory())) {
        Smb4KClientJob *job = new Smb4KClientJob(this);
        job->setNetworkItem(item);
        job->setProcess(LookupFiles);

        addSubjob(job);

        Q_EMIT aboutToStart(item, LookupFiles);

        job->start();
    }
}

void Smb4KClient::printFile(const SharePtr &share, const KFileItem &fileItem, int copies)
{
    if (fileItem.mimetype() != QStringLiteral("application/postscript") && fileItem.mimetype() != QStringLiteral("application/pdf")
        && fileItem.mimetype() != QStringLiteral("application/x-shellscript") && !fileItem.mimetype().startsWith(QStringLiteral("text"))
        && !fileItem.mimetype().startsWith(QStringLiteral("message")) && !fileItem.mimetype().startsWith(QStringLiteral("image"))) {
        Smb4KNotification::mimetypeNotSupported(fileItem.mimetype());
        return;
    }

    //
    // Create the job
    //
    Smb4KClientJob *job = new Smb4KClientJob(this);
    job->setNetworkItem(share);
    job->setPrintFileItem(fileItem);
    job->setPrintCopies(copies);
    job->setProcess(PrintFile);

    //
    // Add the job to the subjobs
    //
    addSubjob(job);

    //
    // Emit the aboutToStart() signal
    //
    Q_EMIT aboutToStart(share, PrintFile);

    //
    // Start the job
    //
    job->start();
}

void Smb4KClient::search(const QString &item)
{
    Smb4KClientPrivate::QueueContainer *containerPtr = nullptr;

    for (int i = 0; i < d->queue.size(); i++) {
        if (d->queue.at(i).searchItem == item) {
            containerPtr = &d->queue[i];
            break;
        }
    }

    if (!containerPtr) {
        Smb4KClientPrivate::QueueContainer container;
        container.networkItem = NetworkItemPtr::create();
        container.process = NetworkSearch;
        container.searchItem = item;
        container.searchProgress = Smb4KClientPrivate::SearchLookupDomains;
        d->queue << container;
        containerPtr = &d->queue.last();
        d->searchInProgress = true;
        Q_EMIT aboutToStart(containerPtr->networkItem, NetworkSearch);
    }

    switch (containerPtr->searchProgress) {
    case Smb4KClientPrivate::SearchLookupDomains: {
        lookupDomains();
        break;
    }
    case Smb4KClientPrivate::SearchLookupDomainMembers: {
        for (const WorkgroupPtr &workgroup : workgroupsList()) {
            lookupDomainMembers(workgroup);
        }
        break;
    }
    case Smb4KClientPrivate::SearchLookupShares: {
        for (const HostPtr &host : hostsList()) {
            lookupShares(host);
        }
    }
    default: {
        break;
    }
    }
}

void Smb4KClient::processErrors(Smb4KClientBaseJob *job)
{
    switch (job->error()) {
    case Smb4KClientJob::AccessDeniedError: {
        switch (job->networkItem()->type()) {
        case Host: {
            Smb4KClientPrivate::QueueContainer container;
            container.process = job->process();
            container.networkItem = job->networkItem();
            d->queue.append(container);
            Q_EMIT requestLoginCredentials(job->networkItem());

            break;
        }
        case Share: {
            Smb4KClientPrivate::QueueContainer container;
            container.process = job->process();
            container.networkItem = job->networkItem();

            if (job->process() == Smb4KGlobal::PrintFile) {
                Smb4KClientJob *clientJob = qobject_cast<Smb4KClientJob *>(job);
                container.printFileItem = clientJob->printFileItem();
                container.printCopies = clientJob->printCopies();
            }

            d->queue.append(container);
            Q_EMIT requestLoginCredentials(job->networkItem());

            break;
        }
        case FileOrDirectory: {
            Smb4KClientPrivate::QueueContainer container;
            container.process = job->process();
            container.networkItem = job->networkItem();
            d->queue.append(container);

            FilePtr file = job->networkItem().staticCast<Smb4KFile>();
            SharePtr share = SharePtr::create();
            share->setWorkgroupName(file->workgroupName());
            share->setHostName(file->hostName());
            share->setShareName(file->shareName());
            share->setUserName(file->userName());
            share->setPassword(file->password());
            Q_EMIT requestLoginCredentials(share);

            break;
        }
        default: {
            qDebug() << "Authentication error. URL:" << job->networkItem()->url();
            break;
        }
        }

        break;
    }
    default: {
        Smb4KNotification::networkCommunicationFailed(job->errorText());
        break;
    }
    }
}

void Smb4KClient::processWorkgroups(Smb4KClientBaseJob *job)
{
    //
    // Collect the workgroups found while scanning
    //
    QList<WorkgroupPtr> discoveredWorkgroups = job->workgroups();

    for (const WorkgroupPtr &newWorkgroup : std::as_const(discoveredWorkgroups)) {
        bool foundWorkgroup = false;

        for (const WorkgroupPtr &workgroup : std::as_const(d->tempWorkgroupList)) {
            if (workgroup->workgroupName() == newWorkgroup->workgroupName()) {
                foundWorkgroup = true;
                break;
            }
        }

        if (!foundWorkgroup) {
            d->tempWorkgroupList << newWorkgroup;
        }
    }

    //
    // When scanning finished, process the workgroups
    //
    if (!isRunning()) {
        // Remove obsolete workgroups and their members
        QListIterator<WorkgroupPtr> it(workgroupsList());

        while (it.hasNext()) {
            WorkgroupPtr workgroup = it.next();

            bool foundWorkgroup = false;

            for (const WorkgroupPtr &w : std::as_const(d->tempWorkgroupList)) {
                if (w->workgroupName() == workgroup->workgroupName()) {
                    foundWorkgroup = true;
                    break;
                }
            }

            if (!foundWorkgroup) {
                QList<HostPtr> obsoleteHosts = workgroupMembers(workgroup);

                while (!obsoleteHosts.isEmpty()) {
                    removeHost(obsoleteHosts.takeFirst());
                }

                removeWorkgroup(workgroup);
            }
        }

        // Add new workgroups and update existing ones
        for (const WorkgroupPtr &workgroup : std::as_const(d->tempWorkgroupList)) {
            if (!findWorkgroup(workgroup->workgroupName())) {
                addWorkgroup(workgroup);

                // Since this is a new workgroup, no master browser is present.
                HostPtr masterBrowser = HostPtr::create();
                masterBrowser->setWorkgroupName(workgroup->workgroupName());
                masterBrowser->setHostName(workgroup->masterBrowserName());
                masterBrowser->setIpAddress(workgroup->masterBrowserIpAddress());
                masterBrowser->setIsMasterBrowser(true);

                addHost(masterBrowser);
            } else {
                updateWorkgroup(workgroup);

                // Check if the master browser changed
                QList<HostPtr> members = workgroupMembers(workgroup);

                for (const HostPtr &host : std::as_const(members)) {
                    if (workgroup->masterBrowserName() == host->hostName()) {
                        host->setIsMasterBrowser(true);

                        if (!host->hasIpAddress() && workgroup->hasMasterBrowserIpAddress()) {
                            host->setIpAddress(workgroup->masterBrowserIpAddress());
                        }
                    } else {
                        host->setIsMasterBrowser(false);
                    }
                }
            }
        }

        // Clear the temporary workgroup list
        while (!d->tempWorkgroupList.isEmpty()) {
            d->tempWorkgroupList.takeFirst().clear();
        }

        Q_EMIT workgroups();
    }
}

void Smb4KClient::processHosts(Smb4KClientBaseJob *job)
{
    // Collect the hosts that were found
    QList<HostPtr> discoveredHosts = job->hosts();

    for (const HostPtr &newHost : std::as_const(discoveredHosts)) {
        QMutableListIterator<HostPtr> it(d->tempHostList);
        bool foundHost = false;

        while (it.hasNext()) {
            HostPtr storedHost = static_cast<HostPtr>(it.next());

            QUrl urlStoredHost = storedHost->url();
            QUrl urlNewHost = newHost->url();

            if (storedHost->dnsDiscovered()) {
                urlStoredHost.setHost(storedHost->hostName().section(QStringLiteral("."), 0, -2));
            }

            if (newHost->dnsDiscovered()) {
                urlNewHost.setHost(newHost->hostName().section(QStringLiteral("."), 0, -2));
            }

            // Always prefer hosts discovered by Samba & WSD over the ones
            // discovered by DNS-SD.
            if (urlNewHost.matches(urlStoredHost, QUrl::RemoveUserInfo | QUrl::RemovePort)) {
                if (storedHost->dnsDiscovered() == newHost->dnsDiscovered()) {
                    foundHost = true;
                } else if (storedHost->dnsDiscovered() && !newHost->dnsDiscovered()) {
                    it.remove();
                }

                break;
            }
        }

        if (!foundHost) {
            d->tempHostList << newHost;
        }
    }

    // Process the hosts after scanning finished
    if (!isRunning()) {
        // Get the list of workgroups/domains from which hosts were
        // discovered.
        QList<WorkgroupPtr> workgroups;
        QStringList workgroupNames;

        // Remove obsolete members and add or update hosts.
        WorkgroupPtr workgroup = job->networkItem().staticCast<Smb4KWorkgroup>();

        if (workgroup) {
            // Remove obsolete workgroup/domain members
            QList<HostPtr> members = workgroupMembers(workgroup);
            QListIterator<HostPtr> it(members);

            while (it.hasNext()) {
                HostPtr host = it.next();
                bool foundHost = false;

                for (const HostPtr &h : std::as_const(d->tempHostList)) {
                    if (h->url().matches(host->url(), QUrl::RemoveUserInfo | QUrl::RemovePort)) {
                        foundHost = true;
                        break;
                    }
                }

                if (!foundHost) {
                    QList<SharePtr> obsoleteShares = sharedResources(host);

                    while (!obsoleteShares.isEmpty()) {
                        removeShare(obsoleteShares.takeFirst());
                    }

                    removeHost(host);
                }
            }

            // Add new hosts and update existing ones
            for (const HostPtr &host : std::as_const(d->tempHostList)) {
                if (host->workgroupName() != workgroup->workgroupName()) {
                    continue;
                }

                if (host->hostName() == workgroup->masterBrowserName()) {
                    host->setIsMasterBrowser(true);
                } else {
                    host->setIsMasterBrowser(false);
                }

                if (!findHost(host->hostName(), host->workgroupName())) {
                    addHost(host);
                } else {
                    updateHost(host);
                }
            }

            Q_EMIT hosts(workgroup);
        }

        // Clear the temporary host list
        while (!d->tempHostList.isEmpty()) {
            d->tempHostList.takeFirst().clear();
        }
    }
}

void Smb4KClient::processShares(Smb4KClientBaseJob *job)
{
    //
    // To look up the shared resources of a host, we only use
    // Samba's client library, so we do not have to wait until
    // several jobs finished.
    //
    // Get the host pointer
    //
    HostPtr host = job->networkItem().staticCast<Smb4KHost>();

    //
    // Copy the list of discovered shares
    //
    QList<SharePtr> discoveredShares = job->shares();

    //
    // Remove obsolete shares
    //
    QList<SharePtr> sharedRes = sharedResources(host);
    QListIterator<SharePtr> it(sharedRes);

    while (it.hasNext()) {
        SharePtr share = it.next();

        bool foundShare = false;

        for (const SharePtr &s : std::as_const(discoveredShares)) {
            if (s->workgroupName() == share->workgroupName() && s->url().matches(share->url(), QUrl::RemoveUserInfo | QUrl::RemovePort)) {
                foundShare = true;
                break;
            }
        }

        if (!foundShare || (share->isHidden() && !Smb4KSettings::detectHiddenShares()) || (share->isPrinter() && !Smb4KSettings::detectPrinterShares())) {
            removeShare(share);
        }
    }

    //
    // Add new shares and update existing ones
    //
    for (const SharePtr &share : std::as_const(discoveredShares)) {
        // Process only those shares that the user wants to see
        if (share->isHidden() && !Smb4KSettings::detectHiddenShares()) {
            continue;
        }

        if (share->isPrinter() && !Smb4KSettings::detectPrinterShares()) {
            continue;
        }

        // Add or update the shares
        if (!findShare(share->url(), share->workgroupName())) {
            addShare(share);
        } else {
            updateShare(share);
        }
    }

    Q_EMIT shares(host);
}

void Smb4KClient::processFiles(Smb4KClientBaseJob *job)
{
    QList<FilePtr> discoveredFiles = job->files();
    QList<FilePtr> list;

    for (const FilePtr &file : std::as_const(discoveredFiles)) {
        if (file->isHidden() && !Smb4KSettings::previewHiddenItems()) {
            continue;
        }

        list << file;
    }

    Q_EMIT files(list);
}

void Smb4KClient::slotStartJobs()
{
    if (Smb4KSettings::enableWakeOnLAN()) {
        QList<CustomSettingsPtr> wakeOnLanEntries = Smb4KCustomSettingsManager::self()->wakeOnLanEntries();
        QList<CustomSettingsPtr> wakeOnLanServerList;

        for (auto entry : std::as_const(wakeOnLanEntries)) {
            if (!entry->wakeOnLanSendBeforeNetworkScan()) {
                continue;
            }

            wakeOnLanServerList << entry;
        }

        if (wakeOnLanServerList.isEmpty()) {
            lookupDomains();
            return;
        }

        NetworkItemPtr item = NetworkItemPtr::create();
        Q_EMIT aboutToStart(item, WakeUp);

        for (auto server : std::as_const(wakeOnLanServerList)) {
            QHostAddress addr;

            if (server->hasIpAddress()) {
                addr.setAddress(server->ipAddress());
            } else {
                addr.setAddress(QStringLiteral("255.255.255.255"));
            }

            // Magic Wake-On-LAN sequence
            QByteArray sequence = wakeOnLanMagicSequence(server->macAddress());

            d->udpSocket.writeDatagram(sequence, addr, 9);
        }

        QTimer::singleShot(1000 * Smb4KSettings::wakeOnLANWaitingTime(), [&]() {
            lookupDomains();
        });
    } else {
        lookupDomains();
    }
}

void Smb4KClient::slotOnlineStateChanged(bool online)
{
    if (online) {
        slotStartJobs();
    } else {
        abort();
    }
}

void Smb4KClient::slotResult(KJob *job)
{
    removeSubjob(job);

    Smb4KClientBaseJob *clientBaseJob = qobject_cast<Smb4KClientBaseJob *>(job);

    NetworkItemPtr networkItem = clientBaseJob->networkItem();
    Smb4KGlobal::Process process = clientBaseJob->process();

    if (clientBaseJob->error() == 0) {
        switch (networkItem->type()) {
        case Network: {
            processWorkgroups(clientBaseJob);

            if (d->searchInProgress) {
                Q_EMIT searchProgressAvailable();
            }

            break;
        }
        case Workgroup: {
            processHosts(clientBaseJob);

            if (d->searchInProgress) {
                Q_EMIT searchProgressAvailable();
            }

            break;
        }
        case Host: {
            processShares(clientBaseJob);

            if (d->searchInProgress) {
                Q_EMIT searchProgressAvailable();
            }

            break;
        }
        case Share: {
            processFiles(clientBaseJob);
            break;
        }
        case FileOrDirectory: {
            if (networkItem.staticCast<Smb4KFile>()->isDirectory()) {
                processFiles(clientBaseJob);
            }
            break;
        }
        default: {
            break;
        }
        }
    } else {
        processErrors(clientBaseJob);
    }

    if (!hasSubjobs()) {
        Q_EMIT finished(networkItem, process);
    }

    networkItem.clear();
}

void Smb4KClient::slotAboutToQuit()
{
    abort();
}

void Smb4KClient::slotAbort()
{
    abort();
}

void Smb4KClient::slotLoginCredentialsUpdated(const QUrl &url)
{
    if (!url.isEmpty() && !d->queue.isEmpty()) {
        QMutableListIterator<Smb4KClientPrivate::QueueContainer> it(d->queue);

        while (it.hasNext()) {
            Smb4KClientPrivate::QueueContainer container = it.next();

            QUrl networkItemUrl = container.networkItem->url();
            QUrl parentNetworkItemUrl = container.networkItem->url().resolved(QUrl(QStringLiteral(".."))).adjusted(QUrl::StripTrailingSlash);

            if (networkItemUrl.matches(url, QUrl::RemoveUserInfo | QUrl::RemovePort)
                || parentNetworkItemUrl.matches(url, QUrl::RemoveUserInfo | QUrl::RemovePort)) {
                switch (container.networkItem->type()) {
                case Host: {
                    HostPtr host = container.networkItem.staticCast<Smb4KHost>();
                    host->setUserName(url.userName());
                    host->setPassword(url.password());
                    lookupShares(host);
                    break;
                }
                case Share: {
                    SharePtr share = container.networkItem.staticCast<Smb4KShare>();
                    share->setUserName(url.userName());
                    share->setPassword(url.password());
                    if (container.process == Smb4KGlobal::PrintFile) {
                        printFile(share, container.printFileItem, container.printCopies);
                    } else {
                        lookupFiles(share);
                    }
                    break;
                }
                case FileOrDirectory: {
                    FilePtr file = container.networkItem.staticCast<Smb4KFile>();
                    file->setUserName(url.userName());
                    file->setPassword(url.password());
                    lookupFiles(file);
                    break;
                }
                default: {
                    break;
                }
                }

                it.remove();
            }
        }
    }
}

void Smb4KClient::slotProcessSearchResults()
{
    Smb4KClientPrivate::QueueContainer *containerPtr = nullptr;
    int index = 0;

    for (index = 0; index < d->queue.size(); index++) {
        if (d->queue.at(index).process == NetworkSearch) {
            containerPtr = &d->queue[index];
            break;
        }
    }

    if (!containerPtr) {
        return;
    }

    switch (containerPtr->searchProgress) {
    case Smb4KClientPrivate::SearchLookupDomains: {
        containerPtr->searchProgress = Smb4KClientPrivate::SearchLookupDomainMembers;
        search(containerPtr->searchItem);
        break;
    }
    case Smb4KClientPrivate::SearchLookupDomainMembers: {
        containerPtr->searchProgress = Smb4KClientPrivate::SearchLookupShares;
        search(containerPtr->searchItem);
        break;
    }
    case Smb4KClientPrivate::SearchLookupShares: {
        QList<SharePtr> results;

        for (const SharePtr &share : sharesList()) {
            if (share->shareName().contains(containerPtr->searchItem, Qt::CaseInsensitive)) {
                results << share;
            }
        }

        d->searchInProgress = false;
        Q_EMIT searchResults(results);
        Q_EMIT finished(containerPtr->networkItem, NetworkSearch);

        d->queue.removeAt(index);
    }
    default: {
        break;
    }
    }
}
