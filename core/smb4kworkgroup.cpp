/*
    Smb4K's container class for information about a workgroup.

    SPDX-FileCopyrightText: 2008-2023 Alexander Reinholdt <alexander.reinholdt@kdemail.net>
    SPDX-License-Identifier: GPL-2.0-or-later
*/

// application specific includes
#include "smb4kworkgroup.h"
#include "smb4kglobal.h"

// Qt includes
#include <QAbstractSocket>
#include <QUrl>

// KDE includes
#include <KIconLoader>

using namespace Smb4KGlobal;

class Smb4KWorkgroupPrivate
{
public:
};

Smb4KWorkgroup::Smb4KWorkgroup(const QString &name)
    : Smb4KBasicNetworkItem(Workgroup)
    , d(new Smb4KWorkgroupPrivate)
{
    //
    // Set the URL of the workgroup
    //
    pUrl->setScheme(QStringLiteral("smb"));
    pUrl->setHost(name);

    //
    // Set the icon
    //
    *pIcon = KDE::icon(QStringLiteral("network-workgroup"));
}

Smb4KWorkgroup::Smb4KWorkgroup(const Smb4KWorkgroup &workgroup)
    : Smb4KBasicNetworkItem(workgroup)
    , d(new Smb4KWorkgroupPrivate)
{
    // Copy the private variables
    //
    *d = *workgroup.d;

    //
    // Set the icon if necessary
    //
    if (pIcon->isNull()) {
        *pIcon = KDE::icon(QStringLiteral("network-workgroup"));
    }
}

Smb4KWorkgroup::Smb4KWorkgroup()
    : Smb4KBasicNetworkItem(Workgroup)
    , d(new Smb4KWorkgroupPrivate)
{
    //
    // Set the URL
    //
    pUrl->setScheme(QStringLiteral("smb"));

    //
    // Set the icon
    //
    *pIcon = KDE::icon(QStringLiteral("network-workgroup"));
}

Smb4KWorkgroup::~Smb4KWorkgroup()
{
}

void Smb4KWorkgroup::setWorkgroupName(const QString &name)
{
    pUrl->setHost(name);
    pUrl->setScheme(QStringLiteral("smb"));
}

QString Smb4KWorkgroup::workgroupName() const
{
    return pUrl->host().toUpper();
}

void Smb4KWorkgroup::update(Smb4KWorkgroup *workgroup)
{
    Q_UNUSED(workgroup);
    qDebug() << "Smb4KWorkgroup::update(): Not used at the moment";
}

Smb4KWorkgroup &Smb4KWorkgroup::operator=(const Smb4KWorkgroup &other)
{
    *d = *other.d;
    return *this;
}
