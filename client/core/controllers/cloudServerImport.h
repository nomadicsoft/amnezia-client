#ifndef CLOUDSERVERIMPORT_H
#define CLOUDSERVERIMPORT_H

#include <QJsonObject>
#include <QUrl>

class ImportController;
class SecureQSettings;
class SecureServersRepository;

namespace cloudServerImport
{
    enum class Result {
        Added,
        Existing,
        NoKey,
        Invalid
    };

    Result append(const QUrl &origin, const QString &deploymentId, const QString &name, const QJsonObject &profile,
                  ImportController &importer, SecureServersRepository &servers, SecureQSettings &settings,
                  QString &localId);
}
#endif
