/*
 *  The core class that mounts the shares (next generation).
 *
 *  SPDX-FileCopyrightText: 2026 Alexander Reinholdt <alexander.reinholdt@kdemail.net>
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SMB4KMOUNTERNG_H
#define SMB4KMOUNTERNG_H

// application specific includes
#include "smb4kcore_export.h"
#include "smb4kglobal.h"

// KDE includes
#include <KAuth/Action>
#include <KCompositeJob>

class Smb4KMounterNGPrivate;

class SMB4KCORE_EXPORT Smb4KMounterNG : public KCompositeJob
{
    Q_OBJECT

public:
    /**
     * The constructor
     *
     * @param parent        The parent object
     */
    explicit Smb4KMounterNG(QObject *parent = nullptr);

    /**
     * The destructor
     */
    ~Smb4KMounterNG();

    /**
     * Returns a static pointer to this class.
     *
     * @returns a pointer to this class.
     */
    static Smb4KMounterNG *self();

    /**
     * Starts the composite job.
     */
    void start() override;

    /**
     * Aborts the processing of all jobs.
     */
    void abort();

    /**
     * Returns TRUE if jobs are currently processed and FALSE otherwise.
     *
     * @returns TRUE if jobs are currently processed
     */
    bool isRunning();

    /**
     * Start the mounting of a list of shares.
     *
     * @param shares        The list of shares to be mounted
     */
    void mount(const QList<SharePtr> &shares);

    /**
     * Start the unmounting of a list of shares.
     *
     * @param shares        The list of shares to be unmounted
     *
     * @param silent        Determines whether errors should be reported or not
     */
    void unmount(const QList<SharePtr> &shares, bool silent);

    /**
     * Unmounts all shares owned by the user at once. This is a convenience
     * function.
     *
     * @param silent        Determines whether errors should be reported or not
     */
    void unmountAllShares(bool silent);

protected:
    /**
     * Reimplemented from QObject.
     *
     * @param event         The QTimerEvent event
     */
    void timerEvent(QTimerEvent *event) override;

Q_SIGNALS:
    /**
     * This signal is emitted when a process is about to start.
     *
     * @param process       The kind of process
     */
    void aboutToStart(int process);

    /**
     * This signal is emitted when a process finished.
     *
     * @param process       The kind of process
     */
    void finished(int process);

    /**
     * This signal is emitted when a share has successfully been mounted.
     *
     * @param share         The share that was mounted
     */
    void mounted(const SharePtr &share);

    /**
     * This signal is emitted after a share has successfully been unmounted.
     *
     * @param share         The share that was unmounted
     */
    void unmounted(const SharePtr &share);

    /**
     * This signal is emitted every time a share was added to or removed
     * from the list of shares. In contrast to the mounted() and unmounted()
     * signals, this signal is garanteed to be emitted at the end of the
     * modification of the list.
     *
     * If you need to know if the contents of a specific share has been changed,
     * you need to connect to the updated() signal.
     */
    void mountedSharesListChanged();

    /**
     * This signal is emitted whenever a share item was updated after the
     * checkMountedShare() function was executed.
     *
     * @param share         The share item that was updated
     */
    void updated(const SharePtr &share);

    /**
     * Emitted when credentials are requested from elsewhere
     *
     * @param share         The share for which the credentials
     *                      are requested
     */
    void requestLoginCredentials(const SharePtr &share);

protected Q_SLOTS:
    /**
     * Starts the composite job
     */
    void slotStartJobs();

    /**
     * This slot is called by the QApplication::aboutToQuit() signal.
     * Is does everything that has to be done before the program
     * really exits.
     */
    void slotAboutToQuit();

    /**
     * Is called when the magic packet has been sent to wake up a
     * certain host.
     *
     * @param share         The share that's being processed
     */
    void slotMagicPacketSent(const SharePtr &share);

    /**
     * Is called when login credentials were read from the secure
     * storage.
     *
     * @param url           The URL of the share that's being processed
     */
    void slotLoginCredentialsRead(const QUrl &url);

    /**
     * Is called when the authentication status changes. At the moment, it
     * is not used.
     *
     * @param status        The auth status
     */
    void slotActionStatusChanged(KAuth::Action::AuthStatus status);

    /**
     * Is called when a mount job finished
     *
     * @param job           The mount job
     */
    void slotMountJobFinished(KJob *job);

    /**
     * Is called when an unmount job finished
     *
     * @param job           The unmount job
     */
    void slotUnmountJobFinished(KJob *job);

    /**
     * This slot is called when a share was mounted. It takes the
     * @p mountPoint as an argument.
     *
     * @param mountPoint    The mountpoint of the share
     */
    void slotShareMounted(const QString &mountPoint);

    /**
     * This slot is called when a share was mounted. It takes the
     * @p mountPoint as an argument.
     *
     * @param mountPoint    The mountpoint of the share
     */
    void slotShareUnmounted(const QString &mountPoint);

    /**
     * This slot is called when the online status changed. It is used
     * to initialize network actions when the network becomes available.
     *
     * @param online        TRUE if the computer is online and FALSE
     *                      otherwise
     */
    void slotOnlineStateChanged(bool online);

    /**
     * This slot is invoked when the active profile is about to be changed
     */
    void slotAboutToChangeProfile();

    /**
     * This slot is called when the active profile changed.
     *
     * @param newProfile    The name of the new profile
     */
    void slotActiveProfileChanged(const QString &newProfile);

    /**
     * This slot is called whenever the configuration changed. It is used
     * to trigger the importing of shares when certain settings changed.
     */
    void slotConfigChanged();

    /**
     * Called when the credentials were updated
     *
     * @param url           The URL of the network item whose credentials were
     *                      updated
     */
    void slotLoginCredentialsUpdated(const QUrl &url);

private:
    /**
     * Do the actual mounting of a share.
     *
     * @param share         The share to be mounted
     */
    void doMount(const SharePtr &share);

    /**
     * Get the arguments for the mount action.
     *
     * @param share         The share to be mounted
     *
     * @param fd            The file descriptor of the Kerberos ticket
     *
     * @param mountArgs     The map of mount arguments
     *
     * @returns TRUE if no error occurred, FLASE otherwise.
     */
    bool getMountActionArguments(const SharePtr &share, int *fd, QVariantMap &mountArgs) const;

    /**
     * Do the actual unmounting of a share.
     *
     * @param share         The share to be unmounted
     *
     * @param silent        Determines whether errors should be reported or not
     */
    void doUnmount(const SharePtr &share, bool silent);

    /**
     * Get the arguments for the unmount action.
     *
     * @param share         The share to be unmounted
     *
     * @param silent        Determines whether errors should be reported or not
     *
     * @param unmountArgs   The map of unmount arguments
     */
    bool getUnmountActionArguments(const SharePtr &share, bool silent, QVariantMap &unmountArgs) const;

    /**
     * Send a magic packet to the host that is to be waken up.
     *
     * @param share         The share that is to be mounted
     */
    void sendMagicPacket(const SharePtr &share);

    /**
     * Create a share using the mount point as search item.
     *
     * @param mountPoint    The mount point of the mounted share
     */
    SharePtr createMountedShare(const QString &mountPoint) const;

    /**
     * Check the size, accessibility, ids, etc. of the mounted share.
     *
     * @param share         The mounted share to be checked
     */
    void checkMountedShare(const SharePtr &share) const;

    /**
     * Create mount point.
     *
     * @param url           The URL of the mounted share
     */
    const QString generateMountPoint(const QUrl &url) const;

    /**
     * Trigger the remounting of shares. If the parameter @p fillList is
     * set to true, the internal list should be populated with the shares
     * that are scheduled for a remount.
     *
     * @param fillList      Fill the internal list with shares that are
     *                      to be remounted.
     */
    void triggerRemounts(bool fillList);

    /**
     * Save all shares so that they can be remounted next time the
     * application starts.
     */
    void saveSharesForRemount() const;

    /**
     * Pointer to the Smb4KMounterPrivate class.
     */
    const QScopedPointer<Smb4KMounterNGPrivate> d;
};

#endif
