#pragma once

#include <QAbstractSocket>
#include <QByteArray>
#include <QHostAddress>
#include <QStringList>

namespace TunnelNetwork
{
    struct Interface
    {
        quint32 index = 0;
        quint64 luid = 0;
        QHostAddress source;
        QList<QHostAddress> resolvers;

        bool routes(const QHostAddress &destination) const;
        bool bind(QAbstractSocket &socket) const;
        bool isBound(const QAbstractSocket &socket) const;
    };

    Interface find(const QString &adapterName, const QString &localAddress, const QStringList &configuredDns);
    quint32 physicalInterface(const QHostAddress &endpoint);
    QByteArray physicalNetwork();
    bool stockTunnelActive();
}
