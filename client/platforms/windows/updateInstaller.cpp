#include "updateInstaller.h"

#include <windows.h>

#include <shellapi.h>
#include <softpub.h>
#include <wintrust.h>

#include <QDir>
#include <QScopeGuard>

WindowsUpdateInstaller::Result WindowsUpdateInstaller::launch(const AppRelease &release, const QString &path)
{
    const auto nativePath = QDir::toNativeSeparators(path).toStdWString();
    const auto file = CreateFileW(nativePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return Result::Failed;
    const auto closeFile = qScopeGuard([&] { CloseHandle(file); });
    if (!release.matchesFile(path))
        return Result::Untrusted;

    WINTRUST_FILE_INFO info {};
    info.cbStruct = sizeof(info);
    info.pcwszFilePath = nativePath.c_str();
    info.hFile = file;
    WINTRUST_DATA trust {};
    trust.cbStruct = sizeof(trust);
    trust.dwUIChoice = WTD_UI_NONE;
    trust.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
    trust.dwUnionChoice = WTD_CHOICE_FILE;
    trust.pFile = &info;
    trust.dwStateAction = WTD_STATEACTION_VERIFY;
    trust.dwProvFlags = WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const auto closeTrust = qScopeGuard([&] {
        trust.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(reinterpret_cast<HWND>(INVALID_HANDLE_VALUE), &action, &trust);
    });
    if (WinVerifyTrust(reinterpret_cast<HWND>(INVALID_HANDLE_VALUE), &action, &trust) != ERROR_SUCCESS)
        return Result::Untrusted;

    SHELLEXECUTEINFOW execute {};
    execute.cbSize = sizeof(execute);
    execute.fMask = SEE_MASK_NOCLOSEPROCESS;
    execute.lpVerb = L"runas";
    execute.lpFile = nativePath.c_str();
    execute.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&execute))
        return GetLastError() == ERROR_CANCELLED ? Result::Cancelled : Result::Failed;
    if (execute.hProcess)
        CloseHandle(execute.hProcess);
    return Result::Started;
}
