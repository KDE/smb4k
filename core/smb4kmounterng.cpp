/*
 *  The core class that mounts the shares (next generation).
 *
 *  SPDX-FileCopyrightText: 2026 Alexander Reinholdt <alexander.reinholdt@kdemail.net>
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

// application specific includes
#include "smb4kmounterng.h"
#include "smb4kcredentialsmanager.h"
#include "smb4kcustomsettingsmanager.h"
#include "smb4knotification.h"
#include "smb4kprofilemanager.h"
#include "smb4ksettings.h"
#include "smb4ksysteminterface.h"

#if defined(Q_OS_LINUX)
#include "smb4kmountsettings_linux.h"
#elif defined(Q_OS_FREEBSD) || defined(Q_OS_NETBSD)
#include "smb4kmountsettings_bsd.h"
#endif

// system includes
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

// Qt includes
#include <QApplicationStatic>
#include <QDBusUnixFileDescriptor>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

// KDE includes
#include <KAuth/Action>
#include <KAuth/ExecuteJob>
#include <KJob>
#include <KMountPoint>
#include <KShell>

class Smb4KMounterNGPrivate
{
public:
    QUdpSocket udpSocket;
    QTcpSocket tcpSocket;
    QList<std::tuple<int, SharePtr, bool>> queue;
    QList<SharePtr> remounts;
    QList<SharePtr> retries;
    int fileDescriptor;
    int timerId;
    int remountTimeout;
    int checkTimeout;
    int remountAttempts;
    bool isRunning;
    int sharesToMount;
    int sharesToUnmount;
    int sharesMounted;
    int sharesUnmounted;
};

class Smb4KMounterNGStatic
{
public:
    Smb4KMounterNG instance;
};

Q_APPLICATION_STATIC(Smb4KMounterNGStatic, p);

const static int timeoutIncrement = 50;
static const QString userMountPrefix = (QDir(QStringLiteral("/run")).exists() ? QStringLiteral("/run/smb4k/") + KUser(KUser::UseRealUserID).loginName()
                                                                              : QStringLiteral("/var/run/smb4k/") + KUser(KUser::UseRealUserID).loginName());

Smb4KMounterNG::Smb4KMounterNG(QObject *parent)
    : KCompositeJob(parent)
    , d(new Smb4KMounterNGPrivate)
{
    d->fileDescriptor = -1;
    d->timerId = -1;
    d->remountTimeout = 0;
    d->checkTimeout = 0;
    d->remountAttempts = 0;
    d->isRunning = false;
    d->sharesToMount = 0;
    d->sharesMounted = 0;
    d->sharesToUnmount = 0;
    d->sharesUnmounted = 0;

    connect(Smb4KCredentialsManager::self(), &Smb4KCredentialsManager::loginCredentialsRead, this, &Smb4KMounterNG::slotLoginCredentialsRead);
    connect(Smb4KCredentialsManager::self(), &Smb4KCredentialsManager::loginCredentialsUpdated, this, &Smb4KMounterNG::slotLoginCredentialsUpdated);

    connect(Smb4KSystemInterface::self(), &Smb4KSystemInterface::networkShareAdded, this, &Smb4KMounterNG::slotShareMounted);
    connect(Smb4KSystemInterface::self(), &Smb4KSystemInterface::networkShareRemoved, this, &Smb4KMounterNG::slotShareUnmounted);
    connect(Smb4KSystemInterface::self(), &Smb4KSystemInterface::onlineStateChanged, this, &Smb4KMounterNG::slotOnlineStateChanged);

    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &Smb4KMounterNG::slotAboutToQuit);

    connect(Smb4KProfileManager::self(), &Smb4KProfileManager::aboutToChangeProfile, this, &Smb4KMounterNG::slotAboutToChangeProfile);
    connect(Smb4KProfileManager::self(), &Smb4KProfileManager::activeProfileChanged, this, &Smb4KMounterNG::slotActiveProfileChanged);

    connect(Smb4KMountSettings::self(), &Smb4KMountSettings::configChanged, this, &Smb4KMounterNG::slotConfigChanged);
}

Smb4KMounterNG::~Smb4KMounterNG() noexcept
{
}

Smb4KMounterNG *Smb4KMounterNG::self()
{
    return &p->instance;
}

void Smb4KMounterNG::start()
{
    if (Smb4KSystemInterface::self()->isOnline()) {
        QTimer::singleShot(50, this, SLOT(slotStartJobs()));
    }
}

void Smb4KMounterNG::abort()
{
    QList<KJob *>::const_iterator it = subjobs().begin();

    while (it != subjobs().end()) {
        (*it)->kill(KJob::EmitResult);
        it++;
    }
}

bool Smb4KMounterNG::isRunning()
{
    return (d->isRunning || !d->queue.isEmpty() || hasSubjobs());
}

void Smb4KMounterNG::mount(const QList<SharePtr> &shares)
{
    for (const SharePtr &share : std::as_const(shares)) {
        if (!share->url().isValid() || share->url().host().isEmpty() || share->url().path().isEmpty() || share->url().path().length() == 1) {
            Smb4KNotification::invalidURLPassed();
            continue;
        }

        // Check if the share has already been mounted. If it is, return. Since
        // mounts are only allowed under the user mount prefix, we can directly
        // check if the share is mounted under the possible mount point.
        QUrl shareUrl = share->isHomesShare() ? share->homeUrl() : share->url();
        QDir dir(generateMountPoint(shareUrl));

        if (!dir.absolutePath().isEmpty() && findShareByMountPoint(dir.absolutePath())) {
            continue;
        }

        d->queue << std::make_tuple(MountShare, share, false);
    }
}

void Smb4KMounterNG::unmount(const QList<SharePtr> &shares, bool silent)
{
    for (const SharePtr &share : std::as_const(shares)) {
        if (!share->url().isValid()) {
            Smb4KNotification::invalidURLPassed();
            continue;
        }

        if (share && !share->isForeign()) {
            d->queue << std::make_tuple(UnmountShare, share, silent);
        }
    }
}

void Smb4KMounterNG::unmountAllShares(bool silent)
{
    QList<SharePtr> allShares = Smb4KGlobal::mountedSharesList();
    unmount(allShares, silent);
}

void Smb4KMounterNG::timerEvent(QTimerEvent *event)
{
    if (event->timerId() != d->timerId) {
        return;
    }

    d->remountTimeout += timeoutIncrement;
    d->checkTimeout += timeoutIncrement;

    if (!d->queue.isEmpty() && !d->isRunning) {
        int type = std::get<0>(d->queue.first());
        SharePtr share = std::get<1>(d->queue.first());
        d->isRunning = true;

        switch (type) {
        case MountShare: {
            d->sharesToMount++;
            if (Smb4KSettings::enableWakeOnLAN()) {
                sendMagicPacket(share);
            } else {
                if (share->url().userInfo().isEmpty()) {
                    Smb4KCredentialsManager::self()->readLoginCredentials(share);
                } else {
                    doMount(share);
                }
            }
            break;
        }
        case UnmountShare: {
            d->sharesToUnmount++;
            bool silent = std::get<2>(d->queue.first());
            doUnmount(share, silent);
            break;
        }
        default: {
            break;
        }
        }
    }

    if (d->isRunning || !Smb4KSystemInterface::self()->isOnline()) {
        return;
    }

    // Try to remount shares
    if (d->remountAttempts < Smb4KMountSettings::remountAttempts() && Smb4KSystemInterface::self()->initialImportDone()) {
        if (d->remountAttempts == 0) {
            triggerRemounts(true);
        }

        if ((60000 * Smb4KMountSettings::remountInterval()) < d->remountTimeout) {
            triggerRemounts(false);
            d->remountTimeout = 0;
        }
    }

    // Check the size, accessibility, etc. of the shares
    if (d->checkTimeout >= 2500) {
        for (const SharePtr &share : mountedSharesList()) {
            checkMountedShare(share);
            Q_EMIT updated(share);
        }

        d->checkTimeout = 0;
    }
}

void Smb4KMounterNG::doMount(const SharePtr &share)
{
    QVariantMap mountArguments;

    if (!getMountActionArguments(share, &d->fileDescriptor, mountArguments)) {
        if (d->fileDescriptor >= 0) {
            close(d->fileDescriptor);
        }
        return;
    }

    KAuth::Action mountAction(QStringLiteral("org.kde.smb4k.mounthelper.mount"));
    mountAction.setHelperId(QStringLiteral("org.kde.smb4k.mounthelper"));
    mountAction.setArguments(mountArguments);

    KAuth::ExecuteJob *job = mountAction.execute();
    addSubjob(job);

    connect(job, &KAuth::ExecuteJob::result, this, &Smb4KMounterNG::slotMountJobFinished);
    connect(job, &KAuth::ExecuteJob::statusChanged, this, &Smb4KMounterNG::slotActionStatusChanged);

    Q_EMIT aboutToStart(MountShare);

    job->start();
}

#if defined(Q_OS_LINUX)
bool Smb4KMounterNG::getMountActionArguments(const SharePtr &share, int *fd, QVariantMap &mountArgs) const
{
    // Check the availability of the mount command.
    //
    // NOTE: We do not need to pass the command to the helper, though, since it
    // will be invoke by it directly.
    const QString mount = findMountExecutable();

    if (mount.isEmpty()) {
        Smb4KNotification::commandNotFound(QStringLiteral("mount.cifs"));
        return false;
    }

    // Global and custom settings
    CustomSettingsPtr customSettings = Smb4KCustomSettingsManager::self()->findCustomSettings(share);

    // List of arguments passed via "-o ..." to the mount command
    QStringList argumentsList;

    // Workgroup or domain
    //
    // Do not use this, if the domain is a DNS domain.
    WorkgroupPtr workgroup = findWorkgroup(share->workgroupName());

    if ((workgroup && !workgroup->dnsDiscovered()) || (!workgroup && !share->workgroupName().trimmed().isEmpty())) {
        argumentsList << QStringLiteral("domain=") + KShell::quoteArg(share->workgroupName());
    }

    // Host IP address
    if (share->hasHostIpAddress()) {
        argumentsList << QStringLiteral("ip=") + share->hostIpAddress();
    }

    // User name (login)
    if (!share->userName().isEmpty()) {
        argumentsList << QStringLiteral("username=") + share->userName();
    } else {
        argumentsList << QStringLiteral("guest");
    }

    // CIFS Unix extensions support
    //
    // This sets the uid, gid, file_mode and dir_mode arguments, if necessary.
    bool useCifsUnixExtensionsSupport, useIds = false;
    QString fileModeString, directoryModeString;

    if (customSettings) {
        useCifsUnixExtensionsSupport = customSettings->cifsUnixExtensionsSupport();
        useIds = customSettings->useIds();
        fileModeString = customSettings->useFileMode() ? customSettings->fileMode() : QString();
        directoryModeString = customSettings->useDirectoryMode() ? customSettings->directoryMode() : QString();
    } else {
        useCifsUnixExtensionsSupport = Smb4KMountSettings::cifsUnixExtensionsSupport();
        useIds = Smb4KMountSettings::useIds();
        fileModeString = Smb4KMountSettings::useFileMode() ? Smb4KMountSettings::fileMode() : QString();
        directoryModeString = Smb4KMountSettings::useDirectoryMode() ? Smb4KMountSettings::directoryMode() : QString();
    }

    if (!useCifsUnixExtensionsSupport) {
        // Use user and group ID
        mountArgs.insert(QStringLiteral("mh_use_ids"), useIds);

        // File mode
        if (!fileModeString.isEmpty()) {
            argumentsList << QStringLiteral("file_mode=") + fileModeString;
        }

        // Directory mode
        if (!directoryModeString.isEmpty()) {
            argumentsList << QStringLiteral("dir_mode=") + directoryModeString;
        }
    }

    // Force user id
    //
    // FIXME: The manual page is not clear about this: Is this option only useful when the uid=...
    // argument is given? If so, this should be moved into the 'User id' code block above.
    if (Smb4KMountSettings::forceUID()) {
        argumentsList << QStringLiteral("forceuid");
    }

    // Force group id
    //
    // FIXME: The manual page is not clear about this: Is this option only useful when the gid=...
    // argument is given? If so, this should be moved into the 'Group id' code block above.
    if (Smb4KMountSettings::forceGID()) {
        argumentsList << QStringLiteral("forcegid");
    }

    // Client character set
    if (Smb4KMountSettings::useClientCharset()) {
        switch (Smb4KMountSettings::clientCharset()) {
        case Smb4KMountSettings::EnumClientCharset::default_charset: {
            break;
        }
        default: {
            argumentsList << QStringLiteral("iocharset=")
                    + Smb4KMountSettings::self()->clientCharsetItem()->choices().value(Smb4KMountSettings::clientCharset()).label;
            break;
        }
        }
    }

    // Write access
    bool useWriteAccess = false;
    int writeAccess = -1;

    if (customSettings) {
        useWriteAccess = customSettings->useWriteAccess();
        writeAccess = customSettings->writeAccess();
    } else {
        useWriteAccess = Smb4KMountSettings::useWriteAccess();
        writeAccess = Smb4KMountSettings::writeAccess();
    }

    if (useWriteAccess) {
        switch (writeAccess) {
        case Smb4KMountSettings::EnumWriteAccess::ReadWrite: {
            argumentsList << QStringLiteral("rw");
            break;
        }
        case Smb4KMountSettings::EnumWriteAccess::ReadOnly: {
            argumentsList << QStringLiteral("ro");
            break;
        }
        default: {
            break;
        }
        }
    }

    // Permission checks
    if (Smb4KMountSettings::permissionChecks()) {
        argumentsList << QStringLiteral("perm");
    } else {
        argumentsList << QStringLiteral("noperm");
    }

    // Client controls ids
    if (Smb4KMountSettings::clientControlsIDs()) {
        argumentsList << QStringLiteral("setuids");
    } else {
        argumentsList << QStringLiteral("nosetuids");
    }

    // Server inode numbers
    if (Smb4KMountSettings::serverInodeNumbers()) {
        argumentsList << QStringLiteral("serverino");
    } else {
        argumentsList << QStringLiteral("noserverino");
    }

    // Cache mode
    if (Smb4KMountSettings::useCacheMode()) {
        switch (Smb4KMountSettings::cacheMode()) {
        case Smb4KMountSettings::EnumCacheMode::None: {
            argumentsList << QStringLiteral("cache=none");
            break;
        }
        case Smb4KMountSettings::EnumCacheMode::Strict: {
            argumentsList << QStringLiteral("cache=strict");
            break;
        }
        case Smb4KMountSettings::EnumCacheMode::Loose: {
            argumentsList << QStringLiteral("cache=loose");
            break;
        }
        default: {
            break;
        }
        }
    }

    // Translate reserved characters
    if (Smb4KMountSettings::translateReservedChars()) {
        argumentsList << QStringLiteral("mapchars");
    } else {
        argumentsList << QStringLiteral("nomapchars");
    }

    // Locking
    if (Smb4KMountSettings::noLocking()) {
        argumentsList << QStringLiteral("nobrl");
    }

    // Security mode
    bool useSecurityMode = false;
    int securityMode = -1;

    if (customSettings) {
        useSecurityMode = customSettings->useSecurityMode();
        securityMode = customSettings->securityMode();
    } else {
        useSecurityMode = Smb4KMountSettings::useSecurityMode();
        securityMode = Smb4KMountSettings::securityMode();
    }

    if (useSecurityMode) {
        switch (securityMode) {
        case Smb4KMountSettings::EnumSecurityMode::None: {
            argumentsList << QStringLiteral("sec=none");
            break;
        }
        case Smb4KMountSettings::EnumSecurityMode::Krb5: {
            argumentsList << QStringLiteral("sec=krb5");
            argumentsList << QStringLiteral("cruid=") + KUser(KUser::UseRealUserID).userId().toString();
            break;
        }
        case Smb4KMountSettings::EnumSecurityMode::Krb5i: {
            argumentsList << QStringLiteral("sec=krb5i");
            argumentsList << QStringLiteral("cruid=") + KUser(KUser::UseRealUserID).userId().toString();
            break;
        }
        case Smb4KMountSettings::EnumSecurityMode::Ntlm: {
            argumentsList << QStringLiteral("sec=ntlm");
            break;
        }
        case Smb4KMountSettings::EnumSecurityMode::Ntlmi: {
            argumentsList << QStringLiteral("sec=ntlmi");
            break;
        }
        case Smb4KMountSettings::EnumSecurityMode::Ntlmv2: {
            argumentsList << QStringLiteral("sec=ntlmv2");
            break;
        }
        case Smb4KMountSettings::EnumSecurityMode::Ntlmv2i: {
            argumentsList << QStringLiteral("sec=ntlmv2i");
            break;
        }
        case Smb4KMountSettings::EnumSecurityMode::Ntlmssp: {
            argumentsList << QStringLiteral("sec=ntlmssp");
            break;
        }
        case Smb4KMountSettings::EnumSecurityMode::Ntlmsspi: {
            argumentsList << QStringLiteral("sec=ntlmsspi");
            break;
        }
        default: {
            // Smb4KSettings::EnumSecurityMode::Default,
            break;
        }
        }
    }

    // Insert the mount options into the map
    mountArgs.insert(QStringLiteral("mh_options"), argumentsList);

    // Insert information about the share and its URL into the map
    if (!share->isHomesShare()) {
        mountArgs.insert(QStringLiteral("mh_url"), share->url());
    } else {
        mountArgs.insert(QStringLiteral("mh_url"), share->homeUrl());
        mountArgs.insert(QStringLiteral("mh_homes_url"), share->url());
    }

    // Kerberos ticket
    //
    // The path to the Kerberos ticket is stored - if it exists - in the
    // KRB5CCNAME environment variable. By default, the ticket is located
    // at /tmp/krb5cc_[uid]. So, if the environment variable does not exist,
    // but the cache file is there, try to use it.
    if (QProcessEnvironment::systemEnvironment().contains(QStringLiteral("KRB5CCNAME"))) {
        QString krb5ccFile = QProcessEnvironment::systemEnvironment().value(QStringLiteral("KRB5CCNAME")).section(QStringLiteral(":"), 1, -1);
        *fd = open(krb5ccFile.toLocal8Bit().data(), O_RDONLY);
        if (*fd >= 0) {
            mountArgs.insert(QStringLiteral("mh_krb5ticket"), QVariant::fromValue(QDBusUnixFileDescriptor(*fd)));
        }
    } else {
        QString krb5ccFile = QStringLiteral("/tmp/krb5cc_") + KUser(KUser::UseRealUserID).userId().toString();

        if (QFile::exists(krb5ccFile)) {
            *fd = open(krb5ccFile.toLocal8Bit().data(), O_RDONLY);
            if (*fd >= 0) {
                mountArgs.insert(QStringLiteral("mh_krb5ticket"), QVariant::fromValue(QDBusUnixFileDescriptor(*fd)));
            }
        }
    }

    return true;
}
#elif defined(Q_OS_FREEBSD) || defined(Q_OS_NETBSD)
bool Smb4KMounterNG::getMountActionArguments(const SharePtr &share, int *fd, QVariantMap &mountArgs) const
{
    Q_UNUSED(fd);

    // Check the availability of the mount command.
    //
    // NOTE: We do not need to pass the command to the helper, though, since it
    // will be invoke by it directly.
    const QString mount = findMountExecutable();

    if (mount.isEmpty()) {
        Smb4KNotification::commandNotFound(QStringLiteral("mount_smbfs"));
        return false;
    }

    // Global and custom settings
    CustomSettingsPtr customSettings = Smb4KCustomSettingsManager::self()->findCustomSettings(share);

    // List of arguments
    QStringList argumentsList;

    // Workgroup or domain
    //
    // Do not use this, if the domain is a DNS domain.
    WorkgroupPtr workgroup = findWorkgroup(share->workgroupName());

    if ((workgroup && !workgroup->dnsDiscovered()) || (!workgroup && !share->workgroupName().trimmed().isEmpty())) {
        argumentsList << QStringLiteral("-W");
        argumentsList << KShell::quoteArg(share->workgroupName());
    }

    // IP address
    if (!share->hostIpAddress().isEmpty()) {
        argumentsList << QStringLiteral("-I");
        argumentsList << share->hostIpAddress();
    }

    // User and group ID
    bool useIds = false;

    if (customSettings) {
        useIds = customSettings->useIds();
    } else {
        useIds = Smb4KMountSettings::useIds();
    }

    mountArgs.insert(QStringLiteral("mh_use_ids"), useIds);

    // Character sets
    if (Smb4KMountSettings::useCharacterSets()) {
        // Client character set
        QString clientCharset, serverCharset;

        switch (Smb4KMountSettings::clientCharset()) {
        case Smb4KMountSettings::EnumClientCharset::default_charset: {
            break;
        }
        default: {
            clientCharset = Smb4KMountSettings::self()->clientCharsetItem()->choices().value(Smb4KMountSettings::clientCharset()).label;
            break;
        }
        }

        // Server character set
        switch (Smb4KMountSettings::serverCodepage()) {
        case Smb4KMountSettings::EnumServerCodepage::default_codepage: {
            break;
        }
        default: {
            serverCharset = Smb4KMountSettings::self()->serverCodepageItem()->choices().value(Smb4KMountSettings::serverCodepage()).label;
            break;
        }
        }

        if (!clientCharset.isEmpty() && !serverCharset.isEmpty()) {
            argumentsList << QStringLiteral("-E");
            argumentsList << clientCharset + QStringLiteral(":") + serverCharset;
        }
    }

    // File mode
    if (customSettings) {
        if (customSettings->useFileMode()) {
            argumentsList << QStringLiteral("-f");
            argumentsList << customSettings->fileMode();
        }
    } else {
        if (Smb4KMountSettings::useFileMode()) {
            argumentsList << QStringLiteral("-f");
            argumentsList << Smb4KMountSettings::fileMode();
        }
    }

    // Directory mode
    if (customSettings) {
        if (customSettings->useDirectoryMode()) {
            argumentsList << QStringLiteral("-d");
            argumentsList << customSettings->directoryMode();
        }
    } else {
        if (Smb4KMountSettings::useDirectoryMode()) {
            argumentsList << QStringLiteral("-d");
            argumentsList << Smb4KMountSettings::directoryMode();
        }
    }

    // User name (login)
    if (!share->userName().isEmpty()) {
        argumentsList << QStringLiteral("-U");
        argumentsList << share->userName();
    } else {
        argumentsList << QStringLiteral("-N");
    }

    // Insert the mount options into the map
    mountArgs.insert(QStringLiteral("mh_options"), argumentsList);

    // Insert information about the share and its URL into the map
    if (!share->isHomesShare()) {
        mountArgs.insert(QStringLiteral("mh_url"), share->url());
    } else {
        mountArgs.insert(QStringLiteral("mh_url"), share->homeUrl());
        mountArgs.insert(QStringLiteral("mh_homes_url"), share->url());
    }

    return true;
}
#else
bool Smb4KMounterNG::getMountActionArguments(const SharePtr &share, int *fd, QVariantMap &mountArgs) const
{
    Q_UNUSED(share);
    Q_UNUSED(fd);
    Q_UNUSED(mountArgs);
    return false;
}
#endif

void Smb4KMounterNG::doUnmount(const SharePtr &share, bool silent)
{
    if (!isRunning()) {
        Smb4KSystemInterface::self()->inhibit();
    }

    QVariantMap unmountArguments;

    if (!getUnmountActionArguments(share, silent, unmountArguments)) {
        return;
    }

    KAuth::Action unmountAction(QStringLiteral("org.kde.smb4k.mounthelper.unmount"));
    unmountAction.setHelperId(QStringLiteral("org.kde.smb4k.mounthelper"));
    unmountAction.setArguments(unmountArguments);

    KAuth::ExecuteJob *job = unmountAction.execute();
    addSubjob(job);

    connect(job, &KAuth::ExecuteJob::result, this, &Smb4KMounterNG::slotUnmountJobFinished);
    connect(job, &KAuth::ExecuteJob::statusChanged, this, &Smb4KMounterNG::slotActionStatusChanged);

    Q_EMIT aboutToStart(UnmountShare);

    job->start();
}

#if defined(Q_OS_LINUX)
bool Smb4KMounterNG::getUnmountActionArguments(const SharePtr &share, bool silent, QVariantMap &unmountArgs) const
{
    // Check the availability of the umount command.
    //
    // NOTE: We do not need to pass the command to the helper, though, since it
    // will be invoke by it directly.
    const QString umount = findUmountExecutable();

    if (umount.isEmpty() && !silent) {
        Smb4KNotification::commandNotFound(QStringLiteral("umount"));
        return false;
    }

    // The options
    QStringList options;

    // Force the unmounting of the share either if the system went offline
    // or if the user chose to forcibly unmount inaccessible shares.
    bool force = false;

    if (!Smb4KSystemInterface::self()->isOnline()) {
        force = true;
    } else if (share->isInaccessible()) {
        force = Smb4KMountSettings::forceUnmountInaccessible();
    }

    if (force) {
        options << QStringLiteral("-l"); // lazy unmount
    }

    // Insert data into the map
    unmountArgs.insert(QStringLiteral("mh_url"), share->url());
    unmountArgs.insert(QStringLiteral("mh_mountpoint"), share->mountPoint());
    unmountArgs.insert(QStringLiteral("mh_options"), options);

    return true;
}
#elif defined(Q_OS_FREEBSD) || defined(Q_OS_NETBSD)
bool Smb4KMounterNG::getUnmountActionArguments(const SharePtr &share, bool silent, QVariantMap &unmountArgs) const
{
    // Check the availability of the umount command.
    //
    // NOTE: We do not need to pass the command to the helper, though, since it
    // will be invoke by it directly.
    const QString umount = findUmountExecutable();

    if (umount.isEmpty() && !silent) {
        Smb4KNotification::commandNotFound(QStringLiteral("umount"));
        return false;
    }

    // The options
    QStringList options;

    if (!Smb4KSystemInterface::self()->isOnline()) {
        options << QStringLiteral("-f");
    }

    // Insert data into the map
    unmountArgs.insert(QStringLiteral("mh_url"), share->url());
    unmountArgs.insert(QStringLiteral("mh_mountpoint"), share->mountPoint());
    unmountArgs.insert(QStringLiteral("mh_options"), options);

    return true;
}
#else
bool Smb4KMounterNG::getUnmountActionArguments(const SharePtr &share, bool silent, QVariantMap &unmountArgs) const
{
    Q_UNUSED(share);
    Q_UNUSED(silent);
    Q_UNUSED(unmountArgs);
}
#endif

void Smb4KMounterNG::sendMagicPacket(const SharePtr &share)
{
    QUrl serverUrl = share->url().adjusted(QUrl::RemoveUserInfo | QUrl::RemovePath | QUrl::RemovePort | QUrl::StripTrailingSlash);
    CustomSettingsPtr customSettings = Smb4KCustomSettingsManager::self()->findCustomSettings(serverUrl);

    if (!customSettings || !customSettings->wakeOnLanSendBeforeMount()) {
        return;
    }

    Q_EMIT aboutToStart(WakeUp);

    QHostAddress address;

    // Use the host's IP address directly from the share object.
    if (share->hasHostIpAddress()) {
        address.setAddress(share->hostIpAddress());
    } else {
        address.setAddress(QStringLiteral("255.255.255.255"));
    }

    // Magic Wake-On-LAN sequence
    QByteArray sequence = wakeOnLanMagicSequence(customSettings->macAddress());

    d->udpSocket.writeDatagram(sequence, address, 9);

    QTimer::singleShot(1000 * Smb4KSettings::wakeOnLANWaitingTime(), this, [this, share]() {
        slotMagicPacketSent(share);
    });
}

SharePtr Smb4KMounterNG::createMountedShare(const QString &mountPoint) const
{
    KMountPoint::List mountPoints = KMountPoint::currentMountPoints(KMountPoint::BasicInfoNeeded | KMountPoint::NeedMountOptions);
    KMountPoint::Ptr mp = mountPoints.findByPath(mountPoint);

    SharePtr share = SharePtr::create();
    share->setUrl(QUrl(mp->mountedFrom()));
    share->setMountPoint(mp->mountPoint());
    share->setMounted(true);

    QStringList mountOptions = mp->mountOptions();

    for (const QString &option : std::as_const(mountOptions)) {
        if (option.startsWith(QStringLiteral("domain=")) || option.startsWith(QStringLiteral("workgroup="))) {
            share->setWorkgroupName(option.section(QStringLiteral("="), 1, 1).trimmed());
        } else if (option.startsWith(QStringLiteral("addr="))) {
            share->setHostIpAddress(option.section(QStringLiteral("="), 1, 1).trimmed());
        } else if (option.startsWith(QStringLiteral("username=")) || option.startsWith(QStringLiteral("user="))) {
            share->setUserName(option.section(QStringLiteral("="), 1, 1).trimmed());
        }
    }

    // Work around empty usernames
    if (share->userName().isEmpty()) {
        share->setUserName(QStringLiteral("guest"));
    }

    QDir dir(userMountPrefix);

    if (!dir.absolutePath().isEmpty() && share->mountPoint().startsWith(dir.absolutePath())) {
        share->setForeign(false);
    } else {
        share->setForeign(true);
    }

    return share;
}

void Smb4KMounterNG::checkMountedShare(const SharePtr &share) const
{
    struct statvfs fsBuffer;
    struct stat fileBuffer;

    if (statvfs(share->mountPoint().toUtf8().constData(), &fsBuffer) == 0 && stat(share->mountPoint().toUtf8().constData(), &fileBuffer) == 0) {
        // Mount point is accessible
        share->setInaccessible(false);

        // Size information
        const auto blockSize = fsBuffer.f_frsize ? fsBuffer.f_frsize : fsBuffer.f_bsize;
        const auto available = static_cast<quint64>(fsBuffer.f_bavail) * blockSize;
        const auto total = static_cast<quint64>(fsBuffer.f_blocks) * blockSize;

        share->setFreeDiskSpace(available);
        share->setTotalDiskSpace(total);

        // User and group information
        share->setUser(KUser(static_cast<K_UID>(fileBuffer.st_uid)));
        share->setGroup(KUserGroup(static_cast<K_GID>(fileBuffer.st_gid)));
    } else {
        share->setInaccessible(true);
        share->setFreeDiskSpace(0);
        share->setTotalDiskSpace(0);
        share->setUser(KUser(KUser::UseRealUserID));
        share->setGroup(KUserGroup(KUser::UseRealUserID));
    }
}

const QString Smb4KMounterNG::generateMountPoint(const QUrl &url) const
{
    QString mountPoint = userMountPrefix;
    mountPoint += QDir::separator();
    // Host name must not be capitalized.
    mountPoint += url.host();
    mountPoint += QDir::separator();
    mountPoint += url.path();

    return QDir::cleanPath(mountPoint);
}

void Smb4KMounterNG::triggerRemounts(bool fillList)
{
    if (d->remounts.isEmpty() && !fillList) {
        return;
    }

    if (fillList) {
        QList<CustomSettingsPtr> customSettingsList = Smb4KCustomSettingsManager::self()->sharesToRemount();

        for (const CustomSettingsPtr &customSettings : std::as_const(customSettingsList)) {
            if (customSettings->remount() == Smb4KCustomSettings::RemountOnce && !Smb4KMountSettings::remountShares()) {
                continue;
            }

            SharePtr share;
            QDir dir(generateMountPoint(customSettings->url()));

            if (!dir.absolutePath().isEmpty()) {
                share = findShareByMountPoint(dir.absolutePath());
            }

            if (share) {
                continue;
            }

            bool createAndAddShare = true;

            if (Smb4KMountSettings::checkServerOnlineState()) {
                // Check if the server is online. We try to connect on default
                // port 445. Prefer the IP address over the host name.
                QString hostName = !customSettings->hasIpAddress() ? customSettings->ipAddress() : customSettings->hostName();
                d->tcpSocket.connectToHost(hostName, 445);
                createAndAddShare = d->tcpSocket.waitForConnected(3000);
                d->tcpSocket.abort();
            }

            if (!createAndAddShare) {
                continue;
            }

            share = SharePtr::create();
            share->setUrl(customSettings->url());
            share->setWorkgroupName(customSettings->workgroupName());
            share->setHostIpAddress(customSettings->ipAddress());

            if (share->url().isValid() && !share->url().isEmpty()) {
                d->remounts << share;
            }
        }
    }

    mount(d->remounts);
    d->remountAttempts++;
}

void Smb4KMounterNG::saveSharesForRemount() const
{
    for (const SharePtr &share : mountedSharesList()) {
        if (!share->isForeign()) {
            Smb4KCustomSettingsManager::self()->addRemount(share, false);
        } else {
            Smb4KCustomSettingsManager::self()->removeRemount(share, false);
        }
    }

    while (!d->remounts.isEmpty()) {
        SharePtr share = d->remounts.takeFirst();
        Smb4KCustomSettingsManager::self()->addRemount(share, false);
        share.clear();
    }
}

void Smb4KMounterNG::slotStartJobs()
{
    // Start timers and the like.
    if (d->timerId == -1) {
        d->timerId = startTimer(timeoutIncrement);
    }
}

void Smb4KMounterNG::slotAboutToQuit()
{
    abort();

    if (Smb4KMountSettings::remountShares()) {
        saveSharesForRemount();
    }

    if (Smb4KMountSettings::unmountSharesOnExit()) {
        unmountAllShares(true);
    }
}

void Smb4KMounterNG::slotMagicPacketSent(const SharePtr &share)
{
    if (!share) {
        return;
    }

    Q_EMIT finished(WakeUp);

    if (share->url().userInfo().isEmpty()) {
        Smb4KCredentialsManager::self()->readLoginCredentials(share);
    } else {
        doMount(share);
    }
}

void Smb4KMounterNG::slotLoginCredentialsRead(const QUrl &url)
{
    for (const auto &entry : std::as_const(d->queue)) {
        if (std::get<0>(entry) == MountShare && std::get<1>(entry)->url().matches(url, QUrl::RemoveUserInfo | QUrl::RemovePort)) {
            QUrl tempUrl = std::get<1>(entry)->url();
            tempUrl.setUserInfo(url.userInfo());
            std::get<1>(entry)->setUrl(tempUrl);
            doMount(std::get<1>(entry));
            break;
        }
    }
}

void Smb4KMounterNG::slotActionStatusChanged(KAuth::Action::AuthStatus status)
{
    qDebug() << "Smb4KMounterNG::slotActionStatusChanged(): Status code" << status;
}

void Smb4KMounterNG::slotMountJobFinished(KJob *job)
{
    if (d->fileDescriptor >= 0) {
        close(d->fileDescriptor);
        d->fileDescriptor = -1;
    }

    KAuth::ExecuteJob *execJob = qobject_cast<KAuth::ExecuteJob *>(job);

    if (!execJob) {
        return;
    }

    SharePtr share;

    if (execJob->error() == 0) {
        QUrl url = execJob->data().value(QStringLiteral("mh_url")).toUrl();

        for (int i = 0; i < d->queue.size(); i++) {
            if (std::get<0>(d->queue.at(i)) == MountShare && std::get<1>(d->queue.at(i))->url().matches(url, QUrl::None)) {
                auto entry = d->queue.takeAt(i);
                share = std::get<1>(entry);
                break;
            }
        }

        if (share) {
            QString errorMessage = execJob->data().value(QStringLiteral("mh_error_message")).toString();

            if (!errorMessage.isEmpty()) {
#if defined(Q_OS_LINUX)
                if (errorMessage.contains(QStringLiteral("mount error 13"))
                    || errorMessage.contains(QStringLiteral("mount error(13)")) /* authentication error */) {
                    d->retries << share;
                    Q_EMIT requestLoginCredentials(share);
                } else if (errorMessage.contains(QStringLiteral("Unable to find suitable address."))) {
                    // Swallow this
                } else {
                    Smb4KNotification::mountingFailed(share, errorMessage);
                }
#elif defined(Q_OS_FREEBSD) || defined(Q_OS_NETBSD)
                if (errorMessage.contains(QStringLiteral("Authentication error")) || errorMessage.contains(QStringLiteral("Permission denied"))) {
                    d->retries << share;
                    Q_EMIT requestLoginCredentials(share);
                } else {
                    Smb4KNotification::mountingFailed(share, errorMessage);
                }
#else
                qWarning() << "Smb4KMounter::slotMountJobFinished(): Error handling not implemented!";
                Smb4KNotification::mountingFailed(d->shareToBeMounted, errorMsg);
#endif
            }
        } else {
            qDebug() << "Smb4KMounterNG::slotMountJobFinished(): Share not found";
        }
    } else {
        Smb4KNotification::actionFailed(job->error(), job->errorString());
    }

    removeSubjob(job);
    d->isRunning = false;
    Q_EMIT finished(MountShare);

    if (!isRunning()) {
        if (Smb4KSystemInterface::self()->initialImportDone()) {
            if (d->sharesMounted == 1 && share) {
                Smb4KNotification::shareMounted(share);
            } else if (d->sharesMounted > 1) {
                Smb4KNotification::sharesMounted(d->sharesMounted);
            }
        }

        d->sharesToMount = 0;
        d->sharesMounted = 0;
    }
}

void Smb4KMounterNG::slotUnmountJobFinished(KJob *job)
{
    KAuth::ExecuteJob *execJob = qobject_cast<KAuth::ExecuteJob *>(job);

    if (!execJob) {
        return;
    }

    SharePtr share;

    if (execJob->error() == 0) {
        QUrl url = execJob->data().value(QStringLiteral("mh_url")).toUrl();

        for (int i = 0; i < d->queue.size(); i++) {
            if (std::get<0>(d->queue.at(i)) == UnmountShare && std::get<1>(d->queue.at(i))->url().matches(url, QUrl::None)) {
                auto entry = d->queue.takeAt(i);
                share = std::get<1>(entry);
                break;
            }
        }

        if (share) {
            QString errorMessage = execJob->data().value(QStringLiteral("mh_error_message")).toString();

            if (!errorMessage.isEmpty()) {
                Smb4KNotification::unmountingFailed(share, errorMessage);
            }
        } else {
            qDebug() << "Smb4KMounterNG::slotUnmountJobFinished(): Share not found";
        }
    } else {
        Smb4KNotification::actionFailed(job->error(), job->errorString());
    }

    removeSubjob(job);
    d->isRunning = false;
    Q_EMIT finished(UnmountShare);

    if (!isRunning()) {
        Smb4KSystemInterface::self()->uninhibit();

        if (d->sharesUnmounted == 1 && share) {
            Smb4KNotification::shareUnmounted(share);
        } else if (d->sharesUnmounted > 1) {
            Smb4KNotification::sharesUnmounted(d->sharesUnmounted);
        }

        d->sharesToUnmount = 0;
        d->sharesUnmounted = 0;
    }
}

void Smb4KMounterNG::slotShareMounted(const QString &mountPoint)
{
    if (mountPoint.isEmpty()) {
        return;
    }

    SharePtr share = createMountedShare(mountPoint);
    checkMountedShare(share);

    if (share->isForeign() && !Smb4KMountSettings::detectAllShares()) {
        return;
    }

    if (addMountedShare(share)) {
        if (Smb4KSystemInterface::self()->initialImportDone()) {
            d->sharesMounted++;
        }

        // Remove share from the remounts
        QList<SharePtr>::iterator it = d->remounts.begin();

        while (it != d->remounts.end()) {
            if (!share->isForeign()
                && QString::compare((*it)->url().toString(QUrl::RemoveUserInfo | QUrl::RemovePort),
                                    share->url().toString(QUrl::RemoveUserInfo | QUrl::RemovePort),
                                    Qt::CaseInsensitive)
                    == 0) {
                Smb4KCustomSettingsManager::self()->removeRemount(*it);
                it = d->remounts.erase(it);
                break;
            }

            it++;
        }

        Q_EMIT mounted(share);

        // Only report mounts that were made from outside here. All others are
        // reported in Smb4KMounterNG::slotMountJobFinished().
        if (Smb4KSystemInterface::self()->initialImportDone() && d->sharesMounted == 1 && d->sharesToMount == 0) {
            Smb4KNotification::shareMounted(share);
            d->sharesMounted = 0;
        }
    }

    Q_EMIT mountedSharesListChanged();
}

void Smb4KMounterNG::slotShareUnmounted(const QString &mountPoint)
{
    if (mountPoint.isEmpty()) {
        return;
    }

    SharePtr share = findShareByMountPoint(mountPoint);
    share->setMounted(false);

    if (removeMountedShare(share, true)) {
        d->sharesUnmounted++;
        Q_EMIT unmounted(share);

        // Only report unmounts that were made from outside here. All others are
        // reported in Smb4KMounterNG::slotUnmountJobFinished().
        if (d->sharesUnmounted == 1 && d->sharesToUnmount == 0) {
            Smb4KNotification::shareUnmounted(share);
            d->sharesUnmounted = 0;
        }
    }

    Q_EMIT mountedSharesListChanged();
}

void Smb4KMounterNG::slotOnlineStateChanged(bool online)
{
    if (online) {
        slotStartJobs();
    } else {
        abort();
        saveSharesForRemount();
        unmountAllShares(true);
        d->remountAttempts = 0;
        d->remountTimeout = 0;
    }
}

void Smb4KMounterNG::slotAboutToChangeProfile()
{
    if (Smb4KMountSettings::remountShares()) {
        saveSharesForRemount();
    }
}

void Smb4KMounterNG::slotActiveProfileChanged(const QString &newProfile)
{
    Q_UNUSED(newProfile);

    killTimer(d->timerId);

    abort();
    unmountAllShares(true);

    while (!d->remounts.isEmpty()) {
        d->remounts.removeFirst();
    }

    while (!d->queue.isEmpty()) {
        d->queue.removeFirst();
    }

    d->remountTimeout = 0;
    d->remountAttempts = 0;
    d->timerId = startTimer(timeoutIncrement);
}

void Smb4KMounterNG::slotConfigChanged()
{
    QList<SharePtr>::const_iterator it = mountedSharesList().constBegin();

    while (it != mountedSharesList().constEnd()) {
        SharePtr share = (*it);

        if (share->isForeign() && !Smb4KMountSettings::detectAllShares()) {
            if (removeMountedShare(share, true)) {
                Q_EMIT unmounted(share);
                share.clear();
            }
        }

        it++;
    }

    // Add all shares that need to be added
    QStringList mountPoints = Smb4KSystemInterface::self()->allMountPoints();

    for (const QString &mountPoint : std::as_const(mountPoints)) {
        if (!findShareByMountPoint(mountPoint)) {
            SharePtr share = createMountedShare(mountPoint);
            checkMountedShare(share);

            if (!share->isForeign() || Smb4KMountSettings::detectAllShares()) {
                if (addMountedShare(share)) {
                    Q_EMIT mounted(share);
                }
            }
        }
    }

    Q_EMIT mountedSharesListChanged();
}

void Smb4KMounterNG::slotLoginCredentialsUpdated(const QUrl &url)
{
    if (!url.isValid() || url.isEmpty() || d->retries.isEmpty()) {
        return;
    }

    SharePtr share;

    for (int i = 0; i < d->retries.size(); i++) {
        if (url.matches(d->retries.at(i)->url(), QUrl::RemoveUserInfo | QUrl::RemovePort)) {
            share = d->retries.takeAt(i);

            QUrl tempUrl = share->url();
            tempUrl.setUserInfo(url.userInfo());

            share->setUrl(tempUrl);
            break;
        }
    }

    if (!share) {
        return;
    }

    mount(QList<SharePtr>{share});
}
