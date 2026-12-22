#pragma once

#include "core/network/appRelease.h"

namespace WindowsUpdateInstaller
{
    enum class Result {
        Started,
        Cancelled,
        Untrusted,
        Failed
    };
    Result launch(const AppRelease &release, const QString &path);
}
