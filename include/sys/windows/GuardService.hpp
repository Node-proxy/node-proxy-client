#pragma once

#include <QByteArray>
#include <QString>

// Windows: the guard service (the core's --guard-service, a SYSTEM service) that holds the kill switch's WFP rules across
// crashes and reboots; Throne talks to it over a named pipe, one command line and one JSON reply line per call.
namespace Sys::GuardService {
    // Must match GuardServiceName in core/internal/guard/product_windows.go; the pipe is \\.\pipe\<name>.
    inline constexpr wchar_t kServiceName[] = L"NodeProxyGuard";

    struct Reply {
        // The service answered; json then holds its reply line (which may still say ok=false).
        bool answered = false;
        // Why the service could not be reached; empty when answered.
        QString error;
        QByteArray json;
    };

    // Any thread. The service is registered with the service manager (running or not).
    bool Installed();

    // This copy was put here by the installer (its InstallPath registry value points at our folder). A portable copy
    // never installs the service: its kill switch lives only while the app runs, so deleting the folder leaves nothing behind.
    bool IsInstalledCopy();

    // Worker threads only: blocks up to timeoutMs. Refuses a pipe that the running service's process does not serve.
    Reply Transact(const QByteArray &command, int timeoutMs);
} // namespace Sys::GuardService
